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
attr_public uint32_t    g_pluginVersion = 0x00000230; /* 2.30 */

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
    for (int i = 0; i < 64 && addr < end; i++) {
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

int make_cpu_accessible(uint64_t addr, uint64_t size) {
    if (region_has(addr, size, 3))
        return 1;
    uint64_t end = addr + size;
    for (uint64_t a = addr; a < end;) {
        OrbisKernelVirtualQueryInfo q;
        memset(&q, 0, sizeof(q));
        if (sceKernelVirtualQuery((void *)a, 0, &q, sizeof(q)) != 0 ||
            (uint64_t)q.start_addr > a || (uint64_t)q.end_addr <= a)
            return 0;
        uint64_t stop = (uint64_t)q.end_addr < end ? (uint64_t)q.end_addr : end;
        uint64_t lo = a & ~0x3FFFull, hi = (stop + 0x3FFF) & ~0x3FFFull;
        if (sceKernelMprotect((void *)lo, hi - lo, q.prot | 3) != 0)
            return 0;
        a = stop;
    }
    return region_has(addr, size, 3); /* a call that returns 0 is no proof */
}

/* ---- Main module -------------------------------------------------- */

static OrbisKernelModuleSegmentInfo g_segments[4];
static int g_segment_count;

static int resolve_module(vanta_state_t *st) {
    OrbisKernelModule handles[256];
    size_t count = 0;
    if (sceKernelGetModuleList(handles, 256, &count) != 0 || count == 0)
        return 0;
    if (count > 256)
        count = 256;

    /* Pass 0 wants a module called eboot*, pass 1 takes the first list entry
     * (assumed to be the main executable; the log line shows its name). */
    for (size_t n = 0; n <= count; n++) {
        int fallback = (n == count);
        size_t i = fallback ? 0 : n;
        OrbisKernelModuleInfo info;
        memset(&info, 0, sizeof(info));
        info.size = sizeof(info);
        if (sceKernelGetModuleInfo(handles[i], &info) != 0)
            continue;
        if (!fallback && strncmp(info.name, "eboot", 5) != 0)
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

enum { IMP_PAD_READ, IMP_PAD_STATE, IMP_FLIP, IMP_FLIP_WL, IMP_SUBMIT, IMP_SUBMIT_WL, IMP_VO_FLIP, IMP_COUNT };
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

static int32_t pad_read_hook(int32_t handle, OrbisPadData *data, int32_t num) {
    atomic_fetch_add(&g_in_hook, 1);
    int32_t ret = scePadRead(handle, data, num);
    pad_filter(handle, data, ret);
    atomic_fetch_sub(&g_in_hook, 1);
    return ret;
}

static int32_t pad_state_hook(int32_t handle, OrbisPadData *data) {
    atomic_fetch_add(&g_in_hook, 1);
    int32_t ret = scePadReadState(handle, data);
    if (ret == 0)
        pad_filter(handle, data, 1);
    atomic_fetch_sub(&g_in_hook, 1);
    return ret;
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
static atomic_uint g_vo_flips;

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

/* Only counted: tells whether this game flips from the CPU instead. */
static int32_t vo_flip_hook(int32_t handle, int32_t index, uint32_t mode, int64_t arg) {
    atomic_fetch_add(&g_in_hook, 1);
    atomic_fetch_add(&g_vo_flips, 1);
    int32_t ret = ((vo_flip_fn)g_imports[IMP_VO_FLIP].original)(handle, index, mode, arg);
    atomic_fetch_sub(&g_in_hook, 1);
    return ret;
}

/* Redirect the slots of every resolved import that has none yet. */
static void imports_install(void) {
    for (int k = 0; k < IMP_COUNT; k++) {
        import_t *im = &g_imports[k];
        if (!im->original || im->count)
            continue;
        int found = 0, kept = 0;
        for (int i = 0; i < g_segment_count; i++)
            if (!(g_segments[i].prot & VM_PROT_EXECUTE))
                found = import_find((uint64_t)g_segments[i].address, g_segments[i].size,
                                    im->original, im->slots, found, MAX_SLOTS);
        for (int i = 0; i < found; i++) {
            if (!make_writable((uint64_t)im->slots[i], 8))
                continue;
            __atomic_store_n(im->slots[i], im->hook, __ATOMIC_SEQ_CST);
            im->slots[kept++] = im->slots[i];
        }
        im->count = kept;
        if (kept)
            klog("[Vanta] %s: %d slot(s)\n", im->name, kept);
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

/* Memory both the CPU and the GPU can use. Never freed: the GPU may still read it. */
static void *gpu_alloc(void) {
    const int prot = 0x33; /* CPU RW + GPU RW */
    void *p = NULL;
    off_t phys = 0;
    if (sceKernelAllocateDirectMemory(0, (off_t)sceKernelGetDirectMemorySize(), 0x10000, 0x10000,
                                      0 /* write-back onion */, &phys) == 0) {
        if (sceKernelMapDirectMemory(&p, 0x10000, prot, 0, phys, 0x10000) == 0)
            return p;
        sceKernelReleaseDirectMemory(phys, 0x10000);
    }
    p = NULL;
    return sceKernelMapNamedFlexibleMemory(&p, 0x10000, prot, 0, "vanta") == 0 ? p : NULL;
}

static char g_gnm_name[64] = "not found";

/* The GPU driver has a separate module on PS4 Pro titles, so look it up by prefix. */
static int gnm_resolve(void) {
    OrbisKernelModule handles[256];
    size_t count = 0;
    if (sceKernelGetModuleList(handles, 256, &count) != 0)
        return 0;
    for (size_t i = 0; i < count && i < 256; i++) {
        OrbisKernelModuleInfo info;
        memset(&info, 0, sizeof(info));
        info.size = sizeof(info);
        if (sceKernelGetModuleInfo(handles[i], &info) != 0 ||
            strncmp(info.name, "libSceGnmDriver", 15) != 0)
            continue;
        snprintf(g_gnm_name, sizeof(g_gnm_name), "%s", info.name);
        void *submit_wl = NULL;
        void *submit = NULL, *flip = NULL, *flip_wl = NULL;
        int h = (int)handles[i];
        sceKernelDlsym(h, "sceGnmSubmitCommandBuffers", &submit);
        sceKernelDlsym(h, "sceGnmSubmitAndFlipCommandBuffers", &flip);
        sceKernelDlsym(h, "sceGnmSubmitAndFlipCommandBuffersForWorkload", &flip_wl);
        void *mem = submit && flip ? gpu_alloc() : NULL;
        if (!mem)
            return 0;
        overlay_env_t env = { (gnm_submit_fn)submit, (gnm_flip_fn)flip, (gnm_flip_wl_fn)flip_wl,
                              sleep_us, now_us, mem };
        overlay_init(&env);
        g_imports[IMP_FLIP].original = (uint64_t)flip;
        g_imports[IMP_FLIP_WL].original = (uint64_t)flip_wl;
        sceKernelDlsym(h, "sceGnmSubmitCommandBuffersForWorkload", &submit_wl);
        g_imports[IMP_SUBMIT].original = (uint64_t)submit;
        g_imports[IMP_SUBMIT_WL].original = (uint64_t)submit_wl;
        return 1;
    }
    return 0;
}

static uint64_t find_export(const char *module, const char *symbol) {
    OrbisKernelModule handles[256];
    size_t count = 0;
    if (sceKernelGetModuleList(handles, 256, &count) != 0)
        return 0;
    for (size_t i = 0; i < count && i < 256; i++) {
        OrbisKernelModuleInfo info;
        void *p = NULL;
        memset(&info, 0, sizeof(info));
        info.size = sizeof(info);
        if (sceKernelGetModuleInfo(handles[i], &info) == 0 && strcmp(info.name, module) == 0 &&
            sceKernelDlsym((int)handles[i], symbol, &p) == 0)
            return (uint64_t)p;
    }
    return 0;
}

static void imports_setup(void) {
    pad_read_fn  rd = scePadRead;
    pad_state_fn rs = scePadReadState;
    g_imports[IMP_PAD_READ]  = (import_t){ .name = "scePadRead", .original = (uint64_t)rd, .hook = (uint64_t)pad_read_hook };
    g_imports[IMP_PAD_STATE] = (import_t){ .name = "scePadReadState", .original = (uint64_t)rs, .hook = (uint64_t)pad_state_hook };
    g_imports[IMP_FLIP]      = (import_t){ .name = "GnmFlip", .hook = (uint64_t)flip_hook };
    g_imports[IMP_FLIP_WL]   = (import_t){ .name = "GnmFlipForWorkload", .hook = (uint64_t)flip_wl_hook };
    g_imports[IMP_SUBMIT]    = (import_t){ .name = "GnmSubmit", .hook = (uint64_t)submit_hook };
    g_imports[IMP_SUBMIT_WL] = (import_t){ .name = "GnmSubmitForWorkload", .hook = (uint64_t)submit_wl_hook };
    g_imports[IMP_VO_FLIP]   = (import_t){ .name = "VideoOutSubmitFlip", .hook = (uint64_t)vo_flip_hook,
        .original = find_export("libSceVideoOut.sprx", "sceVideoOutSubmitFlip") };
    if (!gnm_resolve())
        klog("[Vanta] GPU driver not usable, drawn menu disabled\n");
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
    ADD("neo_mode=%d gpu_driver=%s\n", sceKernelIsNeoMode(), g_gnm_name);
    for (int i = 0; i < IMP_COUNT; i++)
        ADD("import %s: resolved=%d slots=%d\n", g_imports[i].name,
            g_imports[i].original != 0, g_imports[i].count);
    ADD("controller_hook=%d videoout_flips=%u\n", atomic_load(&st->pad_hooked), atomic_load(&g_vo_flips));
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
    static const char *const marks[] = { "minecraft:", "com.mojang", "Mojang" };
    for (int i = 0; i < g_segment_count; i++) {
        uint64_t a = (uint64_t)g_segments[i].address;
        if (!is_cpu_readable(a, g_segments[i].size))
            continue;
        for (size_t m = 0; m < sizeof(marks) / sizeof(marks[0]); m++)
            if (mem_contains((const void *)a, g_segments[i].size, marks[m]))
                return 1;
    }
    return 0;
}

static void *vanta_thread(void *unused) {
    (void)unused;
    vanta_state_t *st = &g_vanta;
    for (int waited = 0; waited < START_DELAY_US && atomic_load(&st->running); waited += 100000)
        sceKernelUsleep(100000);
    if (!atomic_load(&st->running))
        return NULL;

    /* Late on purpose: by now the eboot is mapped and its imports are bound. */
    if (!resolve_module(st) || !game_init(st))
        st->module.base = 0;
    if (st->module.base && !is_minecraft())
        return NULL; /* another game: nothing hooked, nothing shown */
    klog("[Vanta] eboot base=0x%lx size=0x%lx\n",
         (unsigned long)st->module.base, (unsigned long)st->module.size);

    OrbisUserServiceInitializeParams up;
    up.priority = ORBIS_KERNEL_PRIO_FIFO_LOWEST;
    sceUserServiceInitialize(&up); /* harmless if the game already did it */
    scePadInit();
    imports_setup();

    int ini = ini_load(st);
    char text[256];
    snprintf(text, sizeof(text), VANTA_VERSION_TEXT " loaded\nPress R3 for the menu%s",
             ini == 0 ? "\nvanta.ini has an error" :
             ini < 0 ? "\nvanta.ini is for another game version" : "");
    vanta_notify(text);

    int32_t pad = -1;
    int last_rev = atomic_load(&st->revision), pending = 0;
    int tries = 0, wait = 0, announced = 0, was_open = 0, log_in = 600;

    while (atomic_load(&st->running)) {
        if (pad < 0) {
            int32_t user = -1;
            if (sceUserServiceGetInitialUser(&user) == 0)
                pad = scePadGetHandle(user, 0, 0); /* never open it ourselves */
        }
        atomic_store(&g_pad_handle, pad);

        /* An import may only be bound once the game has used it: retry. */
        if (tries < 60 && wait-- <= 0) {
            imports_install();
            if (g_imports[IMP_FLIP].count + g_imports[IMP_FLIP_WL].count > 0 &&
                atomic_load(&st->overlay_status) == OVL_NO_HOOK)
                atomic_store(&st->overlay_status, OVL_SEARCHING);
            tries++;
            wait = 60;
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

        /* Notifications stand in for the menu while nothing is being drawn. */
        int rev = atomic_load(&st->revision);
        if (rev != last_rev) {
            last_rev = rev;
            pending = NOTIFY_SETTLE;
        } else if (pending > 0 && --pending == 0) {
            int drawn = now_us() - atomic_load(&st->last_draw_us) < 1000000 &&
                        atomic_load(&st->last_draw_us) != 0;
            if (!drawn) {
                menu_text(st, text, sizeof(text));
                vanta_notify(text);
                if (st->menu_open && !was_open) {
                    snprintf(text, sizeof(text), "Vanta: drawn menu unavailable\n%s",
                             overlay_status_text(atomic_load(&st->overlay_status)));
                    vanta_notify(text);
                }
            }
            was_open = st->menu_open;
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
    game_patch_reach(&g_vanta, 0);
    patches_sync(&g_vanta, 1);
}

attr_public int32_t plugin_load(int32_t argc, const char *argv[]) {
    (void)argc; (void)argv;
    memset(&g_vanta, 0, sizeof(g_vanta));
    g_vanta.offsets = vanta_offsets_default();
    modules_defaults(&g_vanta);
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
