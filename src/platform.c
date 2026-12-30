/*
 * platform.c - PS4 glue: validated memory reads, import redirection, GPU driver lookup, files.
 * Import and overlay approach taken from the Vanta.prx project of the same author.
 * The game's import slots are redirected; no library code is patched.
 */
#include <stdio.h>
#include <string.h>
#include <orbis/libkernel.h>
#include <orbis/Pad.h>
#include <orbis/Sysmodule.h>
#include <orbis/VideoOut.h>
#include <Common.h> /* GoldHEN_Plugins_SDK */
#include "overlay.h"

/* Same layout in every SDK release, only the field names differ. */
typedef struct {
    void    *start_addr, *end_addr;
    off_t    offset;
    int      prot, memory_type;
    unsigned flags;
    char     name[32];
} kquery_t;
_Static_assert(sizeof(kquery_t) == sizeof(OrbisKernelVirtualQueryInfo), "query layout");
#define KQUERY(a, f, q, n) sceKernelVirtualQuery((const void *)(a), f, (OrbisKernelVirtualQueryInfo *)(q), n)

static plat_state_t g_plat;

void plat_notify(const char *text) {
    static OrbisNotificationRequest req; /* 3 KiB: keep it off small stacks */
    memset(&req, 0, sizeof(req));
    req.type = NotificationRequest;
    req.useIconImageUri = 1;
    req.targetId = -1;
    snprintf(req.message, sizeof(req.message), "%s", text);
    snprintf(req.iconUri, sizeof(req.iconUri), "cxml://psnotification/tex_icon_system");
    sceKernelSendNotificationRequest(0, &req, sizeof(req), 0);
}

static int make_writable(uint64_t addr, uint64_t size) {
    uint64_t lo = addr & ~0x3FFFull;
    uint64_t hi = (addr + size + 0x3FFF) & ~0x3FFFull;
    return sceKernelMprotect((void *)lo, hi - lo, VM_PROT_RW) == 0;
}

/* 1 when [addr, addr+size) is mapped with all protection bits in `prot`. */
static int region_has(uint64_t addr, uint64_t size, int prot) {
    uint64_t end = addr + size;
    if (!addr || end < addr)
        return 0;
    for (int i = 0; i < 4096 && addr < end; i++) {
        kquery_t q;
        memset(&q, 0, sizeof(q));
        if (KQUERY(addr, 0, &q, sizeof(q)) != 0 ||
            (uint64_t)q.start_addr > addr || (uint64_t)q.end_addr <= addr || (q.prot & prot) != prot)
            return 0;
        addr = (uint64_t)q.end_addr;
    }
    return addr >= end;
}

int is_cpu_readable(uint64_t addr, uint64_t size) { return region_has(addr, size, 1); }

uint64_t make_cpu_accessible(uint64_t addr, uint64_t size) {
    uint64_t end = addr + size, a = addr;
    for (int i = 0; i < 4096 && a < end; i++) {
        kquery_t q;
        memset(&q, 0, sizeof(q));
        if (KQUERY(a, 0, &q, sizeof(q)) != 0 ||
            (uint64_t)q.start_addr > a || (uint64_t)q.end_addr <= a)
            break;
        uint64_t stop = (uint64_t)q.end_addr < end ? (uint64_t)q.end_addr : end;
        if ((q.prot & 3) != 3) {
            uint64_t lo = a & ~0x3FFFull, hi = (stop + 0x3FFF) & ~0x3FFFull;
            /* Query again afterwards: a call that returns 0 is no proof. */
            if (sceKernelMprotect((void *)lo, hi - lo, q.prot | 3) != 0 ||
                !region_has(a, stop - a, 3))
                break;
        }
        a = stop;
    }
    return a - addr;
}

/* ---- Main module -------------------------------------------------- */

/* sceKernelGetModuleList leaves out the system libraries, so every handle is
 * asked instead. The range is the one PS4-Ambilight scans in real games. */
#define MAX_HANDLES 512

static int module_info(int handle, OrbisKernelModuleInfo *info) {
    memset(info, 0, sizeof(*info));
    info->size = sizeof(*info);
    return sceKernelGetModuleInfo((OrbisKernelModule)handle, info) == 0;
}

static OrbisKernelModuleSegmentInfo g_segments[4];
static int g_segment_count;

static int resolve_module(plat_state_t *st, int allow_fallback) {
    /* Look for a module called eboot*. The optional second round takes the
     * first valid handle, assumed to be the main executable. */
    for (int n = 0; n < MAX_HANDLES * (allow_fallback ? 2 : 1); n++) {
        OrbisKernelModuleInfo info;
        if (!module_info(n % MAX_HANDLES, &info))
            continue;
        if (n < MAX_HANDLES && strncmp(info.name, "eboot", 5) != 0)
            continue;

        uint64_t lo = UINT64_MAX, hi = 0;
        uint32_t segs = info.segmentCount > 4 ? 4 : info.segmentCount;
        for (uint32_t s = 0; s < segs; s++) {
            uint64_t a = (uint64_t)info.segmentInfo[s].address;
            if (!a || !info.segmentInfo[s].size)
                continue;
            if (a < lo) lo = a;
            if (a + info.segmentInfo[s].size > hi) hi = a + info.segmentInfo[s].size;
        }
        if (hi <= lo)
            return 0;
        klog("[KyasRDR] main module: %s\n", info.name);
        g_segment_count = 0;
        for (uint32_t s = 0; s < segs; s++)
            if (info.segmentInfo[s].address && info.segmentInfo[s].size)
                g_segments[g_segment_count++] = info.segmentInfo[s];
        st->module.base = lo;
        st->module.size = hi - lo;
        return 1;
    }
    return 0;
}

/* ---- Import redirection ------------------------------------------- */

#define MAX_SLOTS 16

typedef struct {
    const char *name;
    uint64_t    original;   /* 0 while unresolved */
    uint64_t    hook;
    uint64_t   *slots[MAX_SLOTS];
    int         count;
} import_t;

enum {
    IMP_REGISTER, IMP_PAD_READ, IMP_PAD_STATE, IMP_PAD_READ_EXT, IMP_PAD_STATE_EXT,
    IMP_FLIP, IMP_FLIP_WL, IMP_REQ_FLIP, IMP_REQ_FLIP_WL, IMP_SUBMIT, IMP_SUBMIT_WL, IMP_VO_FLIP,
    IMP_COUNT
};
static import_t g_imports[IMP_COUNT];

static atomic_int  g_pad_handle = -1;
static atomic_int  g_in_hook;
static atomic_flag g_filter_lock = ATOMIC_FLAG_INIT;

typedef int32_t (*pad_read_fn)(int32_t, OrbisPadData *, int32_t);
typedef int32_t (*pad_state_fn)(int32_t, OrbisPadData *);

static void pad_filter(int32_t handle, OrbisPadData *data, int32_t n) {
    if (n <= 0 || !data || handle != atomic_load(&g_pad_handle) || !atomic_load(&g_plat.running))
        return;
    while (atomic_flag_test_and_set(&g_filter_lock))
        __builtin_ia32_pause();
    atomic_store(&g_plat.pad_hooked, 1);
    kyas_pad_filter(data, n);
    atomic_flag_clear(&g_filter_lock);
}

/* Every hook counts itself so unloading can wait for it. */
#define HOOKED(ret_t, expr) do { ret_t ret_ = (expr); atomic_fetch_sub(&g_in_hook, 1); return ret_; } while (0)
#define ENTER() atomic_fetch_add(&g_in_hook, 1)
#define ORIGINAL(id, type) ((type)g_imports[id].original)

static int32_t pad_read_common(int id, int32_t handle, OrbisPadData *data, int32_t num) {
    ENTER();
    int32_t ret = ORIGINAL(id, pad_read_fn)(handle, data, num);
    pad_filter(handle, data, ret);
    HOOKED(int32_t, ret);
}

static int32_t pad_state_common(int id, int32_t handle, OrbisPadData *data) {
    ENTER();
    int32_t ret = ORIGINAL(id, pad_state_fn)(handle, data);
    if (ret == 0)
        pad_filter(handle, data, 1);
    HOOKED(int32_t, ret);
}

static int32_t pad_read_hook(int32_t h, OrbisPadData *d, int32_t n) { return pad_read_common(IMP_PAD_READ, h, d, n); }
static int32_t pad_read_ext_hook(int32_t h, OrbisPadData *d, int32_t n) { return pad_read_common(IMP_PAD_READ_EXT, h, d, n); }
static int32_t pad_state_hook(int32_t h, OrbisPadData *d) { return pad_state_common(IMP_PAD_STATE, h, d); }
static int32_t pad_state_ext_hook(int32_t h, OrbisPadData *d) { return pad_state_common(IMP_PAD_STATE_EXT, h, d); }

typedef int32_t (*register_fn)(int32_t, int32_t, void *const *, int32_t, const OrbisVideoOutBufferAttribute *);

static int32_t register_hook(int32_t handle, int32_t start, void *const *addrs, int32_t num,
                             const OrbisVideoOutBufferAttribute *attr) {
    ENTER();
    int32_t ret = ORIGINAL(IMP_REGISTER, register_fn)(handle, start, addrs, num, attr);
    if (ret >= 0 && attr) {
        display_attr_t a = { (uint32_t)attr->format, (uint32_t)attr->tmode, attr->width,
                             attr->height, attr->pixelPitch };
        overlay_register(start, addrs, num, &a);
    }
    HOOKED(int32_t, ret);
}

typedef int32_t (*req_flip_fn)(uint32_t *, uint32_t, uint32_t, uint32_t, uint32_t, int64_t);
typedef int32_t (*req_flip_wl_fn)(uint64_t, uint32_t *, uint32_t, uint32_t, uint32_t, uint32_t, int64_t);

/* These submit nothing but the flip itself: draw first, then forward. */
static int32_t req_flip_hook(uint32_t *cmd, uint32_t size, uint32_t vo, uint32_t index,
                             uint32_t mode, int64_t arg) {
    ENTER();
    overlay_present(&g_plat, index);
    HOOKED(int32_t, ORIGINAL(IMP_REQ_FLIP, req_flip_fn)(cmd, size, vo, index, mode, arg));
}

static int32_t req_flip_wl_hook(uint64_t wl, uint32_t *cmd, uint32_t size, uint32_t vo,
                                uint32_t index, uint32_t mode, int64_t arg) {
    ENTER();
    overlay_present(&g_plat, index);
    HOOKED(int32_t, ORIGINAL(IMP_REQ_FLIP_WL, req_flip_wl_fn)(wl, cmd, size, vo, index, mode, arg));
}

static int32_t flip_hook(uint32_t count, void **dcb, uint32_t *ds, void **ccb, uint32_t *cs,
                         uint32_t vo, uint32_t index, uint32_t mode, int64_t arg) {
    atomic_fetch_add(&g_in_hook, 1);
    int32_t ret = overlay_flip(&g_plat, 0, 0, count, dcb, ds, ccb, cs, vo, index, mode, arg);
    atomic_fetch_sub(&g_in_hook, 1);
    return ret;
}

static int32_t flip_wl_hook(uint32_t wl, uint32_t count, void **dcb, uint32_t *ds, void **ccb,
                            uint32_t *cs, uint32_t vo, uint32_t index, uint32_t mode, int64_t arg) {
    atomic_fetch_add(&g_in_hook, 1);
    int32_t ret = overlay_flip(&g_plat, 1, wl, count, dcb, ds, ccb, cs, vo, index, mode, arg);
    atomic_fetch_sub(&g_in_hook, 1);
    return ret;
}

typedef int32_t (*submit_wl_fn)(uint32_t, uint32_t, void **, uint32_t *, void **, uint32_t *);
typedef int32_t (*vo_flip_fn)(int32_t, int32_t, uint32_t, int64_t);

static int32_t submit_hook(uint32_t count, void **dcb, uint32_t *ds, void **ccb, uint32_t *cs) {
    atomic_fetch_add(&g_in_hook, 1);
    overlay_note_submit(&g_plat, count, dcb, ds);
    int32_t ret = ((gnm_submit_fn)g_imports[IMP_SUBMIT].original)(count, dcb, ds, ccb, cs);
    atomic_fetch_sub(&g_in_hook, 1);
    return ret;
}

static int32_t submit_wl_hook(uint32_t wl, uint32_t count, void **dcb, uint32_t *ds,
                              void **ccb, uint32_t *cs) {
    atomic_fetch_add(&g_in_hook, 1);
    overlay_note_submit(&g_plat, count, dcb, ds);
    int32_t ret = ((submit_wl_fn)g_imports[IMP_SUBMIT_WL].original)(wl, count, dcb, ds, ccb, cs);
    atomic_fetch_sub(&g_in_hook, 1);
    return ret;
}

static int32_t vo_flip_hook(int32_t handle, int32_t index, uint32_t mode, int64_t arg) {
    ENTER();
    if (index >= 0) /* -1 shows a blank screen */
        overlay_present(&g_plat, (uint32_t)index);
    HOOKED(int32_t, ORIGINAL(IMP_VO_FLIP, vo_flip_fn)(handle, index, mode, arg));
}

/* The import table can sit between the segments the kernel reports, so the
 * whole main module is searched, mapping by mapping. */
#define MAX_REGIONS 64
static OrbisKernelModuleSegmentInfo g_regions[MAX_REGIONS];
static int g_region_count;

static void regions_refresh(void) {
    uint64_t a = g_plat.module.base, end = a + g_plat.module.size;
    int n = 0;
    for (int i = 0; a && a < end && i < 4096 && n < MAX_REGIONS; i++) {
        kquery_t q;
        memset(&q, 0, sizeof(q));
        if (KQUERY(a, 0, &q, sizeof(q)) != 0 ||
            (uint64_t)q.start_addr > a || (uint64_t)q.end_addr <= a) {
            a = (a & ~0x3FFFull) + 0x4000; /* hole */
            continue;
        }
        uint64_t stop = (uint64_t)q.end_addr < end ? (uint64_t)q.end_addr : end;
        if ((q.prot & 1) && !(q.prot & VM_PROT_EXECUTE)) {
            OrbisKernelModuleSegmentInfo *last = n ? &g_regions[n - 1] : NULL;
            if (last && (uint64_t)last->address + last->size == a &&
                last->size + (stop - a) <= UINT32_MAX) {
                last->size += (uint32_t)(stop - a);
            } else {
                g_regions[n].address = (void *)a;
                g_regions[n].size = (uint32_t)(stop - a);
                g_regions[n++].prot = q.prot;
            }
        }
        a = stop;
    }
    if (!n) { /* cannot query: use what the module info said */
        memcpy(g_regions, g_segments, sizeof(g_segments));
        n = g_segment_count;
    }
    g_region_count = n;
}

/* Record every aligned slot in [base, base+size) that holds `target`. */
static int import_find(uint64_t base, uint64_t size, uint64_t target, uint64_t **slots, int count, int max) {
    uint64_t end = base + size;
    for (uint64_t a = (base + 7) & ~7ull; a + 8 <= end && count < max; a += 8)
        if (*(uint64_t *)a == target)
            slots[count++] = (uint64_t *)a;
    return count;
}

/* Collect the slots holding `target` in a list of segments. */
static int find_in(const OrbisKernelModuleSegmentInfo *seg, int segs, uint64_t target,
                   uint64_t **slots) {
    int found = 0;
    for (int i = 0; i < segs; i++)
        if (seg[i].address && seg[i].size && !(seg[i].prot & VM_PROT_EXECUTE) &&
            is_cpu_readable((uint64_t)seg[i].address, seg[i].size))
            found = import_find((uint64_t)seg[i].address, seg[i].size, target, slots, found, MAX_SLOTS);
    return found;
}

/* The game may keep its engine in a PRX instead of the eboot. */
static int is_game_module(const OrbisKernelModuleInfo *m) {
    static const char *const system[] = { "libSce", "libkernel", "libc", "libGoldHEN", "eboot" };
    for (size_t i = 0; i < sizeof(system) / sizeof(system[0]); i++)
        if (!strncmp(m->name, system[i], strlen(system[i])))
            return 0;
    uint64_t self = (uint64_t)&g_plat;
    for (int s = 0; s < 4; s++) {
        uint64_t a = (uint64_t)m->segmentInfo[s].address;
        if (self >= a && self < a + m->segmentInfo[s].size)
            return 0;
    }
    return 1;
}

static int find_slots(uint64_t target, uint64_t **slots, int other_modules) {
    int found = find_in(g_regions, g_region_count, target, slots);
    if (found || !other_modules)
        return found;
    for (int h = 0; h < MAX_HANDLES && !found; h++) {
        OrbisKernelModuleInfo info;
        if (module_info(h, &info) && is_game_module(&info))
            found = find_in(info.segmentInfo, 4, target, slots);
    }
    return found;
}

/* Redirect every import that is resolved but not redirected yet, in one pass
 * per segment: the game's data can be large. */
static void redirect_segments(const OrbisKernelModuleSegmentInfo *seg, int segs, int only) {
    import_t *todo[IMP_COUNT];
    uint64_t lo = UINT64_MAX, hi = 0;
    int n = 0;
    for (int k = 0; k < IMP_COUNT; k++) {
        import_t *im = &g_imports[k];
        if (!im->original || im->count || (only >= 0 && k != only))
            continue;
        todo[n++] = im;
        if (im->original < lo) lo = im->original;
        if (im->original > hi) hi = im->original;
    }
    for (int i = 0; n && i < segs; i++) {
        uint64_t a = (uint64_t)seg[i].address, end = a + seg[i].size;
        if (!a || !seg[i].size || (seg[i].prot & VM_PROT_EXECUTE) || !is_cpu_readable(a, seg[i].size))
            continue;
        for (a = (a + 7) & ~7ull; a + 8 <= end; a += 8) {
            uint64_t v = *(uint64_t *)a;
            if (v < lo || v > hi)
                continue;
            for (int k = 0; k < n; k++) {
                if (v != todo[k]->original || todo[k]->count >= MAX_SLOTS || !make_writable(a, 8))
                    continue;
                todo[k]->slots[todo[k]->count++] = (uint64_t *)a;
                __atomic_store_n((uint64_t *)a, todo[k]->hook, __ATOMIC_SEQ_CST);
                break;
            }
        }
    }
}

static void redirect_all(void) {
    redirect_segments(g_regions, g_region_count, -1);
    for (int h = 0; h < MAX_HANDLES; h++) {
        OrbisKernelModuleInfo info;
        if (module_info(h, &info) && is_game_module(&info))
            redirect_segments(info.segmentInfo, 4, -1);
    }
}

static void imports_remove(void) {
    for (int k = 0; k < IMP_COUNT; k++) {
        for (int i = 0; i < g_imports[k].count; i++)
            __atomic_store_n(g_imports[k].slots[i], g_imports[k].original, __ATOMIC_SEQ_CST);
        g_imports[k].count = 0;
    }
    sceKernelUsleep(50000); /* callers that already loaded the old pointer */
    while (atomic_load(&g_in_hook))
        sceKernelUsleep(1000);
}

/* ---- GPU side ------------------------------------------------------ */

static void sleep_us(uint32_t us) { sceKernelUsleep(us); }
static uint64_t now_us(void) { return sceKernelGetProcessTime(); }

/* Memory both the CPU and the GPU can use. Never freed: the GPU may still read
 * it. Games often reserve nearly everything, hence three attempts. */
static void *gpu_alloc(void) {
    const int prot = 0x33; /* CPU RW + GPU RW */
    static uint8_t own[OVERLAY_MEM] __attribute__((aligned(0x4000)));
    void *p = NULL;
    off_t phys = 0;
    if (sceKernelMapNamedFlexibleMemory(&p, OVERLAY_MEM, prot, 0, "kyasrdr") == 0 && p)
        return p;
    if (sceKernelAllocateDirectMemory(0, (off_t)sceKernelGetDirectMemorySize(), 0x10000, 0x10000,
                                      0 /* write-back onion */, &phys) == 0) {
        p = NULL;
        if (sceKernelMapDirectMemory(&p, 0x10000, prot, 0, phys, 0x10000) == 0 && p)
            return p;
        sceKernelReleaseDirectMemory(phys, 0x10000);
    }
    if (sceKernelMprotect(own, sizeof(own), prot) == 0 && region_has((uint64_t)own, sizeof(own), prot))
        return own;
    return NULL;
}

static char g_gnm_name[64] = "not found";

static uint64_t export_of(int handle, const char *symbol) {
    void *p = NULL;
    return sceKernelDlsym(handle, symbol, &p) == 0 ? (uint64_t)p : 0;
}

/* Handle of a system library, by asking the kernel to load it. For a library
 * the game already uses this only returns the existing handle. */
static int handle_by_name(const char *name) {
    int h = (int)sceKernelLoadStartModule(name, 0, NULL, 0, NULL, NULL);
    return h > 0 ? h : -1;
}

/* Use this driver if the game imports its functions. */
static int gnm_try(plat_state_t *st, int h, const char *name) {
    static void *mem;
    uint64_t *slots[MAX_SLOTS];
    uint64_t submit = export_of(h, "sceGnmSubmitCommandBuffers");
    uint64_t f[4] = { export_of(h, "sceGnmSubmitAndFlipCommandBuffers"),
                      export_of(h, "sceGnmSubmitAndFlipCommandBuffersForWorkload"),
                      export_of(h, "sceGnmRequestFlipAndSubmitDone"),
                      export_of(h, "sceGnmRequestFlipAndSubmitDoneForWorkload") };
    if (!submit)
        return 0;
    int used = find_slots(submit, slots, 1);
    for (int k = 0; k < 4 && !used; k++)
        used = f[k] && find_slots(f[k], slots, 1);
    if (!used)
        return 0;
    if (!mem && !(mem = gpu_alloc())) {
        atomic_store(&st->overlay_status, OVL_NO_MEMORY);
        return -1;
    }
    memset(mem, 0, OVERLAY_MEM);
    snprintf(g_gnm_name, sizeof(g_gnm_name), "%s", name);
    overlay_env_t env = { (gnm_submit_fn)submit, (gnm_flip_fn)f[0], (gnm_flip_wl_fn)f[1],
                          sleep_us, now_us, mem };
    overlay_init(&env);
    g_imports[IMP_FLIP].original = f[0];
    g_imports[IMP_FLIP_WL].original = f[1];
    g_imports[IMP_REQ_FLIP].original = f[2];
    g_imports[IMP_REQ_FLIP_WL].original = f[3];
    g_imports[IMP_SUBMIT].original = submit;
    g_imports[IMP_SUBMIT_WL].original = export_of(h, "sceGnmSubmitCommandBuffersForWorkload");
    atomic_store(&st->overlay_status, OVL_NO_HOOK);
    return 1;
}

/* PS4 Pro titles use another GPU driver module, and both can be loaded at once.
 * Take the one whose functions the game really imports. */
static int gnm_resolve(plat_state_t *st) {
    int seen = 0, modules = 0;
    for (int h = 0; h < MAX_HANDLES; h++) {
        OrbisKernelModuleInfo info;
        if (!module_info(h, &info))
            continue;
        modules++;
        if (strncmp(info.name, "libSceGnmDriver", 15) != 0)
            continue;
        seen = 1;
        int r = gnm_try(st, h, info.name);
        if (r) {
            atomic_store(&st->modules_seen, modules);
            return r > 0;
        }
    }
    atomic_store(&st->modules_seen, modules);
    if (!seen) {
        /* Only when the scan saw no driver: loading one the game does not use
         * would create a second copy. */
        const char *names[2] = { "libSceGnmDriver.sprx", "libSceGnmDriverForNeoMode.sprx" };
        int neo = sceKernelIsNeoMode() == 1;
        for (int i = 0; i < 2; i++) {
            const char *name = names[i ^ neo];
            int h = handle_by_name(name);
            if (h < 0)
                continue;
            seen = 1;
            int r = gnm_try(st, h, name);
            if (r)
                return r > 0;
        }
    }
    atomic_store(&st->overlay_status, seen ? OVL_NO_HOOK : OVL_NO_DRIVER);
    return 0;
}

static uint64_t find_export(const char *module, const char *symbol) {
    for (int h = 0; h < MAX_HANDLES; h++) {
        OrbisKernelModuleInfo info;
        if (module_info(h, &info) && strcmp(info.name, module) == 0)
            return export_of(h, symbol);
    }
    return 0;
}

static void imports_setup(void) {
    pad_read_fn  rd = scePadRead, rdx = (pad_read_fn)scePadReadExt;
    pad_state_fn rs = (pad_state_fn)scePadReadState, rsx = (pad_state_fn)scePadReadStateExt;
#define IMP(id, label, fn, orig) g_imports[id] = (import_t){ .name = label, .hook = (uint64_t)fn, .original = (uint64_t)(orig) }
    IMP(IMP_REGISTER, "RegisterBuffers", register_hook, 0);
    IMP(IMP_PAD_READ, "PadRead", pad_read_hook, rd);
    IMP(IMP_PAD_STATE, "PadReadState", pad_state_hook, rs);
    IMP(IMP_PAD_READ_EXT, "PadReadExt", pad_read_ext_hook, rdx);
    IMP(IMP_PAD_STATE_EXT, "PadReadStateExt", pad_state_ext_hook, rsx);
    IMP(IMP_FLIP, "SubmitAndFlip", flip_hook, 0);
    IMP(IMP_FLIP_WL, "SubmitAndFlipForWorkload", flip_wl_hook, 0);
    IMP(IMP_REQ_FLIP, "RequestFlip", req_flip_hook, 0);
    IMP(IMP_REQ_FLIP_WL, "RequestFlipForWorkload", req_flip_wl_hook, 0);
    IMP(IMP_SUBMIT, "Submit", submit_hook, 0);
    IMP(IMP_SUBMIT_WL, "SubmitForWorkload", submit_wl_hook, 0);
    IMP(IMP_VO_FLIP, "VideoOutSubmitFlip", vo_flip_hook, 0);
#undef IMP
}

static int flip_hooked(void) {
    return g_imports[IMP_FLIP].count + g_imports[IMP_FLIP_WL].count + g_imports[IMP_REQ_FLIP].count +
           g_imports[IMP_REQ_FLIP_WL].count + g_imports[IMP_VO_FLIP].count;
}

/* Called about once a second until everything the game uses is redirected. */
static void imports_install(plat_state_t *st) {
    static int driver;
    regions_refresh();
    if (!driver)
        driver = gnm_resolve(st);
    if (driver && !g_imports[IMP_VO_FLIP].original)
        g_imports[IMP_VO_FLIP].original = find_export("libSceVideoOut.sprx", "sceVideoOutSubmitFlip");
    if (driver && !g_imports[IMP_VO_FLIP].original) {
        int h = handle_by_name("libSceVideoOut.sprx");
        if (h > 0)
            g_imports[IMP_VO_FLIP].original = export_of(h, "sceVideoOutSubmitFlip");
    }
    redirect_all();
    if (driver && flip_hooked() && atomic_load(&st->overlay_status) == OVL_NO_HOOK)
        atomic_store(&st->overlay_status, OVL_SEARCHING);
}

/* ---- Validated reads (worker thread only) --------------------------- */

#define PAGE_SHIFT 14
#define PAGE_SLOTS 8192
static struct { uint64_t page; uint32_t gen; uint8_t ok; } g_pages[PAGE_SLOTS];
static uint32_t g_gen = 1;

void mem_cache_reset(void) { g_gen++; }

static int page_ok(uint64_t page) {
    uint32_t i = (uint32_t)(page ^ (page >> 13)) % PAGE_SLOTS;
    if (g_pages[i].page != page || g_pages[i].gen != g_gen) {
        g_pages[i].page = page;
        g_pages[i].gen = g_gen;
        g_pages[i].ok = (uint8_t)region_has(page << PAGE_SHIFT, 1u << PAGE_SHIFT, 1);
    }
    return g_pages[i].ok;
}

int mem_read(uint64_t addr, void *out, size_t size) {
    if (addr < 0x10000 || addr > 0x7FFFFFFFFFFFull - size || !size)
        return 0;
    for (uint64_t p = addr >> PAGE_SHIFT; p <= (addr + size - 1) >> PAGE_SHIFT; p++)
        if (!page_ok(p))
            return 0;
    memcpy(out, (const void *)addr, size);
    return 1;
}

int mem_regions(mem_region_t *out, int max) {
    int n = 0;
    regions_refresh();
    for (int i = 0; i < g_region_count && n < max; i++)
        out[n++] = (mem_region_t){ (uint64_t)g_regions[i].address, g_regions[i].size };
    return n;
}

/* ---- API ----------------------------------------------------------- */

int plat_resolve_module(int allow_fallback) { return resolve_module(&g_plat, allow_fallback); }

static struct proc_info *process(void) {
    static struct proc_info proc;
    static int have;
    if (!have) {
        memset(&proc, 0, sizeof(proc));
        have = sys_sdk_proc_info(&proc) == 0 ? 1 : -1;
    }
    return have > 0 ? &proc : NULL;
}

/* Title ID and version of the running game; empty when GoldHEN does not answer. */
void plat_title(char id[17], char version[7]) {
    const struct proc_info *p = process();
    id[0] = version[0] = 0;
    if (p) {
        snprintf(id, 17, "%.16s", p->titleid);
        snprintf(version, 7, "%.6s", p->version);
    }
}

void mem_module(uint64_t *base, uint64_t *size) {
    *base = g_plat.module.base;
    *size = g_plat.module.size;
}

/* Next mapping at or after `from` that the game can write and the CPU reads quickly.
 * Write-combined GPU memory (type 3) holds textures and is very slow to read. */
int mem_next_heap(uint64_t from, mem_region_t *out) {
    for (int i = 0; i < 65536; i++) {
        kquery_t q;
        memset(&q, 0, sizeof(q));
        if (KQUERY(from, 1 /* find next */, &q, sizeof(q)) != 0 || (uint64_t)q.end_addr <= from)
            return 0;
        uint64_t lo = (uint64_t)q.start_addr > from ? (uint64_t)q.start_addr : from;
        if ((q.prot & 3) == 3 && q.memory_type != 3) {
            *out = (mem_region_t){ lo, (uint64_t)q.end_addr - lo };
            return 1;
        }
        from = (uint64_t)q.end_addr;
    }
    return 0;
}

/* Range of this plugin itself: it holds copies of the values being searched. */
void mem_self(uint64_t *lo, uint64_t *hi) {
    const uint64_t self = (uint64_t)&g_plat;
    *lo = *hi = 0;
    for (int h = 0; h < MAX_HANDLES; h++) {
        OrbisKernelModuleInfo m;
        if (!module_info(h, &m))
            continue;
        uint64_t a = UINT64_MAX, b = 0;
        int mine = 0;
        for (int s = 0; s < 4; s++) {
            uint64_t x = (uint64_t)m.segmentInfo[s].address, n = m.segmentInfo[s].size;
            if (!x || !n)
                continue;
            if (x < a) a = x;
            if (x + n > b) b = x + n;
            mine |= self >= x && self < x + n;
        }
        if (mine) {
            *lo = a;
            *hi = b;
            return;
        }
    }
}

int mem_write32(uint64_t addr, uint32_t value) {
    if ((addr & 3) || !region_has(addr, 4, 3))
        return 0;
    __atomic_store_n((uint32_t *)addr, value, __ATOMIC_SEQ_CST);
    return 1;
}

int mem_swap64(uint64_t addr, uint64_t expect, uint64_t value) {
    if ((addr & 7) || !region_has(addr, 8, 3))
        return 0;
    return __atomic_compare_exchange_n((uint64_t *)addr, &expect, value, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
}

int mem_read_live(uint64_t addr, void *out, size_t size) {
    if (!region_has(addr, size, 1))
        return 0;
    memcpy(out, (const void *)addr, size);
    return 1;
}

/* Load address of the game program, as GoldHEN reports it. */
uint64_t plat_game_base(void) {
    const struct proc_info *p = process();
    return p && p->base_address ? p->base_address : g_plat.module.base;
}

int mem_segments(mem_region_t *out, int max) {
    int n = 0;
    for (; n < g_segment_count && n < max; n++)
        out[n] = (mem_region_t){ (uint64_t)g_segments[n].address, g_segments[n].size };
    return n;
}

/* Directly where possible; code pages can be execute-only, those go through GoldHEN. */
int mem_read_code(uint64_t addr, void *out, size_t size) {
    if (is_cpu_readable(addr, size)) {
        memcpy(out, (const void *)addr, size);
        return 1;
    }
    memset(out, 0xA5, size);
    struct proc_rw rw = { addr, out, size, 0 };
    if (sys_sdk_proc_rw(&rw) != 0)
        return 0;
    for (size_t i = 0; i < size; i++) /* a call that returns 0 is no proof */
        if (((const uint8_t *)out)[i] != 0xA5)
            return 1;
    return 0;
}

/* PSN sign-in of this user. Looked up at run time. Anything unclear counts as signed in. */
int plat_psn_signed_in(int user, int *raw) {
    static uint64_t fn;
    int32_t state = -1;
    *raw = -1;
    if (!fn)
        fn = find_export("libSceNpManager.sprx", "sceNpGetState");
    if (!fn) {
        int h = handle_by_name("libSceNpManager.sprx");
        if (h > 0)
            fn = export_of(h, "sceNpGetState");
    }
    if (!fn || user < 0)
        return 1;
    int32_t ret = ((int32_t (*)(int32_t, int32_t *))fn)(user, &state);
    *raw = ret ? ret : state;
    if (ret) /* signed out | account has no PSN */
        return !(ret == (int32_t)0x80550006 || ret == (int32_t)0x8055000A);
    return !(state == 0 || state == 1); /* not signed up | signed out */
}

int plat_hook_registration(void) {
    import_t *reg = &g_imports[IMP_REGISTER];
    if (!g_imports[IMP_REGISTER].name)
        imports_setup();
    if (!reg->original)
        reg->original = find_export("libSceVideoOut.sprx", "sceVideoOutRegisterBuffers");
    if (!reg->count) {
        regions_refresh();
        redirect_segments(g_regions, g_region_count, IMP_REGISTER);
    }
    return reg->count;
}

void plat_install(void) {
    if (!g_imports[IMP_REGISTER].name)
        imports_setup();
    imports_install(&g_plat);
}

void plat_remove(void) { imports_remove(); }
void plat_set_running(int on) { atomic_store(&g_plat.running, on); }
void plat_set_pad(int handle) { atomic_store(&g_pad_handle, handle); }
int  plat_pad_hooked(void) { return atomic_load(&g_plat.pad_hooked); }
uint64_t plat_last_draw_us(void) { return atomic_load(&g_plat.last_draw_us); }
uint64_t plat_now_us(void) { return sceKernelGetProcessTime(); }
const char *plat_overlay_status(void) { return overlay_status_text(atomic_load(&g_plat.overlay_status)); }

size_t plat_report(char *out, size_t size) {
    const struct proc_info *proc = process();
    size_t n = 0;
#define ADD(...) do { if (n < size) { int k = snprintf(out + n, size - n, __VA_ARGS__); if (k > 0) n += (size_t)k; } } while (0)
    if (proc)
        ADD("title=%.16s version=%.6s\n", proc->titleid, proc->version);
    ADD("eboot base=0x%lx size=0x%lx segments=%d regions=%d\n", (unsigned long)g_plat.module.base,
        (unsigned long)g_plat.module.size, g_segment_count, g_region_count);
    ADD("neo=%d modules=%d gpu_driver=%s pad_hook=%d\n", sceKernelIsNeoMode(),
        atomic_load(&g_plat.modules_seen), g_gnm_name, plat_pad_hooked());
    for (int i = 0; i < IMP_COUNT; i++)
        if (g_imports[i].name)
            ADD("import %s: resolved=%d slots=%d\n", g_imports[i].name, g_imports[i].original != 0, g_imports[i].count);
    ADD("overlay: %s\n", plat_overlay_status());
    ADD("other plugins and game modules:"); /* a second bot plugin would fight over the controller */
    for (int h = 0; h < MAX_HANDLES; h++) {
        OrbisKernelModuleInfo info;
        if (module_info(h, &info) && is_game_module(&info))
            ADD(" %.40s", info.name);
    }
    ADD("\n");
    if (n < size)
        n += overlay_report(out + n, size - n);
#undef ADD
    return n < size ? n : size - 1;
}

/* Kernel calls only: fopen from a plugin thread is known to crash games. */
int plat_write_file(const char *path, const void *data, size_t size, int append) {
    int fd = sceKernelOpen(path, 0x0001 | 0x0200 | (append ? 0x0008 : 0x0400), 0777);
    if (fd < 0)
        return 0;
    int64_t w = (int64_t)sceKernelWrite(fd, data, size);
    sceKernelClose(fd);
    return w == (int64_t)size;
}

long plat_read_file(const char *path, void *data, size_t size) {
    int fd = sceKernelOpen(path, 0, 0);
    if (fd < 0)
        return -1;
    int64_t n = (int64_t)sceKernelRead(fd, data, size);
    sceKernelClose(fd);
    return (long)n;
}

