/*
 * main.c - Vanta.prx GoldHEN plugin entry point and PS4 glue.
 *
 * The game's own import slots for the pad and GPU submit functions are
 * redirected to this plugin; no library code is patched. The worker thread
 * installs that, reads game data and shows notifications whenever the drawn
 * menu is not available.
 */
#include <stdio.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <orbis/libkernel.h>
#include <orbis/Pad.h>
#include <orbis/UserService.h>
#include <orbis/VideoOut.h>

#include <Common.h> /* GoldHEN_Plugins_SDK */

#include "vanta.h"

#define attr_public        __attribute__((visibility("default")))
#define attr_module_hidden __attribute__((weak, visibility("hidden")))

#define ICON_SYSTEM      "cxml://psnotification/tex_icon_system"
#define START_DELAY_US   10000000 /* let the game open the pad first */
#define POLL_US          16000
#define NOTIFY_SETTLE    15       /* polls without change before notifying */

attr_public const char *g_pluginName    = "Vanta";
attr_public const char *g_pluginDesc    = "Minecraft Bedrock menu";
attr_public const char *g_pluginAuth    = "Black090947474";
attr_public uint32_t    g_pluginVersion = 0x00000260; /* 2.60 */

vanta_state_t g_vanta;

static OrbisPthread g_thread;
static int          g_thread_started;

static void vanta_notify(const char *text) {
    OrbisNotificationRequest req;
    memset(&req, 0, sizeof(req));
    req.type = NotificationRequest;
    req.useIconImageUri = 1;
    req.targetId = -1;
    snprintf(req.message, sizeof(req.message), "%s", text);
    snprintf(req.iconUri, sizeof(req.iconUri), "%s", ICON_SYSTEM);
    sceKernelSendNotificationRequest(0, &req, sizeof(req), 0);
}

int make_writable(uint64_t addr, uint64_t size) {
    uint64_t lo = addr & ~0x3FFFull;
    uint64_t hi = (addr + size + 0x3FFF) & ~0x3FFFull;
    return sceKernelMprotect((void *)lo, hi - lo, VM_PROT_RW) == 0;
}

int make_code_writable(uint64_t addr, uint64_t size) {
    uint64_t lo = addr & ~0x3FFFull;
    uint64_t hi = (addr + size + 0x3FFF) & ~0x3FFFull;
    return sceKernelMprotect((void *)lo, hi - lo, VM_PROT_ALL) == 0;
}

/* 1 when [addr, addr+size) is mapped with all protection bits in `prot`. */
static int region_has(uint64_t addr, uint64_t size, int prot) {
    uint64_t end = addr + size;
    if (!addr || end < addr)
        return 0;
    for (int i = 0; i < 4096 && addr < end; i++) {
        OrbisKernelVirtualQueryInfo q;
        memset(&q, 0, sizeof(q));
        if (sceKernelVirtualQuery((void *)addr, 0, &q, sizeof(q)) != 0 ||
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
        OrbisKernelVirtualQueryInfo q;
        memset(&q, 0, sizeof(q));
        if (sceKernelVirtualQuery((void *)a, 0, &q, sizeof(q)) != 0 ||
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

static int resolve_module(vanta_state_t *st, int allow_fallback) {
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
        klog("[Vanta] main module: %s\n", info.name);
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

static pad_input_t pad_input(const OrbisPadData *d) {
    return (pad_input_t){ d->buttons, d->leftStick.x, d->leftStick.y,
                          d->rightStick.x, d->rightStick.y };
}

static void pad_filter(int32_t handle, OrbisPadData *data, int32_t n) {
    if (n <= 0 || !data || handle != atomic_load(&g_pad_handle) ||
        !atomic_load(&g_vanta.running))
        return;
    int newest = 0;
    for (int i = 1; i < n; i++)
        if (data[i].timestamp > data[newest].timestamp)
            newest = i;
    if (!data[newest].connected)
        return;

    pad_input_t in = pad_input(&data[newest]);
    while (atomic_flag_test_and_set(&g_filter_lock))
        ;
    atomic_store(&g_vanta.pad_hooked, 1);
    pad_verdict_t v = pad_evaluate(&g_vanta, &in, sceKernelGetProcessTime());
    atomic_flag_clear(&g_filter_lock);

    for (int i = 0; i < n; i++) {
        data[i].buttons = (data[i].buttons & ~v.clear) | v.set;
        if (v.full_r2) data[i].analogButtons.r2 = 255;
        if (v.zero_r2) data[i].analogButtons.r2 = 0;
        if (v.zero_l2) data[i].analogButtons.l2 = 0;
        if (v.center_sticks)
            data[i].leftStick.x = data[i].leftStick.y =
                data[i].rightStick.x = data[i].rightStick.y = 128;
    }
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
    overlay_present(&g_vanta, index);
    HOOKED(int32_t, ORIGINAL(IMP_REQ_FLIP, req_flip_fn)(cmd, size, vo, index, mode, arg));
}

static int32_t req_flip_wl_hook(uint64_t wl, uint32_t *cmd, uint32_t size, uint32_t vo,
                                uint32_t index, uint32_t mode, int64_t arg) {
    ENTER();
    overlay_present(&g_vanta, index);
    HOOKED(int32_t, ORIGINAL(IMP_REQ_FLIP_WL, req_flip_wl_fn)(wl, cmd, size, vo, index, mode, arg));
}

static int32_t flip_hook(uint32_t count, void **dcb, uint32_t *ds, void **ccb, uint32_t *cs,
                         uint32_t vo, uint32_t index, uint32_t mode, int64_t arg) {
    atomic_fetch_add(&g_in_hook, 1);
    int32_t ret = overlay_flip(&g_vanta, 0, 0, count, dcb, ds, ccb, cs, vo, index, mode, arg);
    atomic_fetch_sub(&g_in_hook, 1);
    return ret;
}

static int32_t flip_wl_hook(uint32_t wl, uint32_t count, void **dcb, uint32_t *ds, void **ccb,
                            uint32_t *cs, uint32_t vo, uint32_t index, uint32_t mode, int64_t arg) {
    atomic_fetch_add(&g_in_hook, 1);
    int32_t ret = overlay_flip(&g_vanta, 1, wl, count, dcb, ds, ccb, cs, vo, index, mode, arg);
    atomic_fetch_sub(&g_in_hook, 1);
    return ret;
}

typedef int32_t (*submit_wl_fn)(uint32_t, uint32_t, void **, uint32_t *, void **, uint32_t *);
typedef int32_t (*vo_flip_fn)(int32_t, int32_t, uint32_t, int64_t);

static int32_t submit_hook(uint32_t count, void **dcb, uint32_t *ds, void **ccb, uint32_t *cs) {
    atomic_fetch_add(&g_in_hook, 1);
    overlay_note_submit(&g_vanta, count, dcb, ds);
    int32_t ret = ((gnm_submit_fn)g_imports[IMP_SUBMIT].original)(count, dcb, ds, ccb, cs);
    atomic_fetch_sub(&g_in_hook, 1);
    return ret;
}

static int32_t submit_wl_hook(uint32_t wl, uint32_t count, void **dcb, uint32_t *ds,
                              void **ccb, uint32_t *cs) {
    atomic_fetch_add(&g_in_hook, 1);
    overlay_note_submit(&g_vanta, count, dcb, ds);
    int32_t ret = ((submit_wl_fn)g_imports[IMP_SUBMIT_WL].original)(wl, count, dcb, ds, ccb, cs);
    atomic_fetch_sub(&g_in_hook, 1);
    return ret;
}

static int32_t vo_flip_hook(int32_t handle, int32_t index, uint32_t mode, int64_t arg) {
    ENTER();
    if (index >= 0) /* -1 shows a blank screen */
        overlay_present(&g_vanta, (uint32_t)index);
    HOOKED(int32_t, ORIGINAL(IMP_VO_FLIP, vo_flip_fn)(handle, index, mode, arg));
}

/* The import table can sit between the segments the kernel reports, so the
 * whole main module is searched, mapping by mapping. */
#define MAX_REGIONS 64
static OrbisKernelModuleSegmentInfo g_regions[MAX_REGIONS];
static int g_region_count;

static void regions_refresh(void) {
    uint64_t a = g_vanta.module.base, end = a + g_vanta.module.size;
    int n = 0;
    for (int i = 0; a && a < end && i < 4096 && n < MAX_REGIONS; i++) {
        OrbisKernelVirtualQueryInfo q;
        memset(&q, 0, sizeof(q));
        if (sceKernelVirtualQuery((void *)a, 0, &q, sizeof(q)) != 0 ||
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
    uint64_t self = (uint64_t)&g_vanta;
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
    if (sceKernelMapNamedFlexibleMemory(&p, OVERLAY_MEM, prot, 0, "vanta") == 0 && p)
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
static int gnm_try(vanta_state_t *st, int h, const char *name) {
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
static int gnm_resolve(vanta_state_t *st) {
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
    pad_read_fn  rd = scePadRead, rdx = scePadReadExt;
    pad_state_fn rs = scePadReadState, rsx = scePadReadStateExt;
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
static void imports_install(vanta_state_t *st) {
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

/* ---- vanta.ini ----------------------------------------------------- */

/* fopen from a plugin worker thread is known to crash games, use the kernel. */
static int ini_load(vanta_state_t *st) {
    static char text[16384];
    int fd = sceKernelOpen("/data/GoldHEN/vanta.ini", 0, 0);
    if (fd < 0)
        return 2;
    size_t len = 0;
    for (;;) {
        int64_t n = (int64_t)sceKernelRead(fd, text + len, sizeof(text) - 1 - len);
        if (n <= 0 || (len += (size_t)n) >= sizeof(text) - 1)
            break;
    }
    sceKernelClose(fd);
    text[len] = 0;
    return ini_parse(st, text);
}

/* ---- Worker thread ------------------------------------------------ */

static int g_early; /* registration was hooked before the game started drawing */

/* /data/GoldHEN/vanta.log: everything needed to see why drawing fails. */
static void log_write(vanta_state_t *st) {
    static char text[8192];
    static struct proc_info proc;
    static int have_proc;
    size_t n = 0;
    if (!have_proc) {
        memset(&proc, 0, sizeof(proc));
        have_proc = sys_sdk_proc_info(&proc) == 0 ? 1 : -1;
    }
#define ADD(...) do { if (n < sizeof(text)) { int k = snprintf(text + n, sizeof(text) - n, __VA_ARGS__); \
                      if (k > 0) n += (size_t)k; } } while (0)
    ADD(VANTA_VERSION_TEXT "\n");
    if (have_proc > 0)
        ADD("title=%.16s version=%.6s\n", proc.titleid, proc.version);
    ADD("eboot size=0x%lx segments=%d\n", (unsigned long)st->module.size, g_segment_count);
    for (int i = 0; i < g_segment_count; i++)
        ADD("segment %d: offset=0x%lx size=0x%x prot=%d\n", i,
            (unsigned long)((uint64_t)g_segments[i].address - st->module.base),
            g_segments[i].size, g_segments[i].prot);
    ADD("neo_mode=%d modules=%d gpu_driver=%s regions=%d\n", sceKernelIsNeoMode(),
        atomic_load(&st->modules_seen),
        g_gnm_name, g_region_count);
    for (int i = 0; i < IMP_COUNT; i++)
        ADD("import %s: resolved=%d slots=%d\n", g_imports[i].name,
            g_imports[i].original != 0, g_imports[i].count);
    ADD("controller_hook=%d early_register=%d\n", atomic_load(&st->pad_hooked), g_early);
    ADD("overlay: %s\n", overlay_status_text(atomic_load(&st->overlay_status)));
    if (n < sizeof(text))
        n += overlay_report(text + n, sizeof(text) - n);
#undef ADD
    if (n > sizeof(text) - 1)
        n = sizeof(text) - 1;
    int fd = sceKernelOpen("/data/GoldHEN/vanta.log", 0x0001 | 0x0200 | 0x0400, 0777);
    if (fd < 0)
        return;
    sceKernelWrite(fd, text, n);
    sceKernelClose(fd);
}

static void game_tick(vanta_state_t *st) {
    if (offset_valid(st->offsets.local_player_ptr)) {
        snap_lock(st);
        game_read_local_player(st);
        game_read_view_matrix(st);
        game_read_entities(st);
        if (module_active(st, M_ESP_CHEST))
            game_read_block_entities(st);
        if (!module_active(st, M_BREADCRUMB)) {
            st->crumb_count = st->crumb_next = 0;
        } else if (st->local_valid &&
                   (!st->crumb_count ||
                    vec3_dist(st->local_pos, st->crumbs[(st->crumb_next + MAX_CRUMBS - 1) % MAX_CRUMBS]) > 1.0f)) {
            st->crumbs[st->crumb_next] = st->local_pos;
            st->crumb_next = (st->crumb_next + 1) % MAX_CRUMBS;
            if (st->crumb_count < MAX_CRUMBS) st->crumb_count++;
        }
        aim_tick(st);
        snap_unlock(st);
    }
    game_patch_reach(st, module_active(st, M_REACH));
    if (module_active(st, M_NOFALL))
        game_patch_fall_damage(st);
    if (module_active(st, M_FORCEDAY))
        game_patch_daytime(st);
    patches_sync(st, 0);
}

/* Recognise the game by its own strings, so any title ID works and the plugin
 * can sit under [default] without touching other games. */
static int is_minecraft(void) {
    int readable = 0;
    static const char *const marks[] = { "minecraft:", "com.mojang", "Mojang" };
    for (int i = 0; i < g_segment_count; i++) {
        uint64_t a = (uint64_t)g_segments[i].address;
        if (!is_cpu_readable(a, g_segments[i].size))
            continue;
        readable = 1;
        for (size_t m = 0; m < sizeof(marks) / sizeof(marks[0]); m++)
            if (mem_contains((const void *)a, g_segments[i].size, marks[m]))
                return 1;
    }
    return !readable; /* cannot tell: better stay active */
}

static void *vanta_thread(void *unused) {
    (void)unused;
    vanta_state_t *st = &g_vanta;
    imports_setup();

    /* While the game boots: catch the display buffer registration, which
     * happens once. Everything else waits until the game is running. */
    int known = 0;
    uint64_t begin = now_us();
    while (atomic_load(&st->running) && now_us() - begin < START_DELAY_US) {
        import_t *reg = &g_imports[IMP_REGISTER];
        if (!known && resolve_module(st, 0)) {
            if (!is_minecraft())
                return NULL; /* another game: nothing hooked, nothing shown */
            known = 1;
        }
        if (known && !reg->original)
            reg->original = find_export("libSceVideoOut.sprx", "sceVideoOutRegisterBuffers");
        if (known && !reg->count) {
            regions_refresh();
            redirect_segments(g_regions, g_region_count, IMP_REGISTER);
            g_early = reg->count;
        }
        sceKernelUsleep(known && reg->count ? 100000 : 10000);
    }
    if (!atomic_load(&st->running))
        return NULL;

    if (!known) {
        if (!resolve_module(st, 1))
            st->module.base = 0;
        else if (!is_minecraft())
            return NULL;
    }
    if (!game_init(st))
        st->module.base = 0;
    klog("[Vanta] eboot base=0x%lx size=0x%lx\n",
         (unsigned long)st->module.base, (unsigned long)st->module.size);

    OrbisUserServiceInitializeParams up;
    up.priority = ORBIS_KERNEL_PRIO_FIFO_LOWEST;
    sceUserServiceInitialize(&up); /* harmless if the game already did it */
    scePadInit();

    int ini = ini_load(st);
    char text[256];
    snprintf(text, sizeof(text), VANTA_VERSION_TEXT " loaded\nPress R3 for the menu%s",
             ini == 0 ? "\nvanta.ini has an error" :
             ini < 0 ? "\nvanta.ini is for another game version" : "");
    vanta_notify(text);

    int32_t pad = -1;
    int last_rev = atomic_load(&st->revision), pending = 0;
    int tries = 0, wait = 0, announced = 0, log_in = 600;

    while (atomic_load(&st->running)) {
        if (pad < 0) {
            int32_t user = -1;
            if (sceUserServiceGetInitialUser(&user) == 0)
                pad = scePadGetHandle(user, 0, 0); /* never open it ourselves */
        }
        atomic_store(&g_pad_handle, pad);

        /* An import may only be bound once the game has used it: retry. */
        if (tries < 12 && wait-- <= 0) {
            imports_install(st);
            tries++;
            wait = 60 * tries; /* less and less often */
        }
        if (!announced && atomic_load(&st->pad_hooked)) {
            announced = 1;
            vanta_notify("Vanta: controller features ready");
        }

        if (pad >= 0 && !atomic_load(&st->pad_hooked)) {
            OrbisPadData data;
            memset(&data, 0, sizeof(data));
            if (scePadReadState(pad, &data) != 0)
                pad = -1;
            else if (data.connected) {
                pad_input_t in = pad_input(&data);
                menu_update(st, &in, now_us());
            }
        }

        /* Text mode until a frame was drawn, and again if drawing stops while open. */
        uint64_t drawn = atomic_load(&st->last_draw_us);
        if (!drawn)
            st->text_only = 1;
        else if (st->menu_open)
            st->text_only = now_us() > drawn && now_us() - drawn > 1500000 &&
                            now_us() - st->opened_us > 1500000;

        /* Notifications stand in for the menu while nothing is being drawn. */
        int rev = atomic_load(&st->revision);
        if (rev != last_rev) {
            last_rev = rev;
            pending = NOTIFY_SETTLE;
        } else if (pending > 0 && --pending == 0) {
            if (st->text_only) {
                menu_text(st, text, sizeof(text));
                vanta_notify(text);
            }
            log_in = 120; /* shortly after every menu change */
        }

        if (log_in > 0 && --log_in == 0)
            log_write(st);

        if (st->module.base)
            game_tick(st);
        sceKernelUsleep(pad >= 0 ? POLL_US : 500000);
    }
    return NULL;
}

/* ---- Lifecycle ---------------------------------------------------- */

static void vanta_shutdown(void) {
    atomic_store(&g_vanta.running, 0);
    if (g_thread_started) {
        scePthreadJoin(g_thread, NULL);
        g_thread_started = 0;
    }
    imports_remove();
    if (g_vanta.module.base) {
        game_patch_reach(&g_vanta, 0);
        patches_sync(&g_vanta, 1);
    }
}

attr_public int32_t plugin_load(int32_t argc, const char *argv[]) {
    (void)argc; (void)argv;
    memset(&g_vanta, 0, sizeof(g_vanta));
    g_vanta.offsets = vanta_offsets_default();
    modules_defaults(&g_vanta);
    g_vanta.text_only = 1;
    atomic_store(&g_vanta.running, 1);

    int ret = scePthreadCreate(&g_thread, NULL, vanta_thread, NULL, "vanta");
    if (ret != 0) {
        klog("[Vanta] scePthreadCreate failed: 0x%08x\n", ret);
        vanta_shutdown();
        return -1;
    }
    g_thread_started = 1;
    return 0;
}

attr_public int32_t plugin_unload(int32_t argc, const char *argv[]) {
    (void)argc; (void)argv;
    vanta_shutdown();
    return 0;
}

int32_t attr_module_hidden module_start(size_t argc, const void *args) {
    (void)argc; (void)args;
    return 0;
}

int32_t attr_module_hidden module_stop(size_t argc, const void *args) {
    (void)argc; (void)args;
    return 0;
}
