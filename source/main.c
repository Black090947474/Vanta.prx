/*
 * main.c - Vanta.prx GoldHEN plugin entry point.
 *
 * Default build: a worker thread shows the menu through system notifications.
 * Pad input is filtered by redirecting the game's own import slots for
 * scePadRead / scePadReadState; no library code is patched. Until that works
 * the thread polls the pad itself, so the menu opens either way.
 *
 * OVERLAY=1 build (experimental): additionally hooks libSceVideoOut and draws
 * into the framebuffer, but only when the game registered LINEAR buffers.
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
attr_public const char *g_pluginDesc    = "Minecraft Bedrock utilities";
attr_public const char *g_pluginAuth    = "Black090947474";
attr_public uint32_t    g_pluginVersion = 0x00000110; /* 1.10 */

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

/* ---- Pad import redirection --------------------------------------- */

#define MAX_SLOTS 16

typedef int32_t (*pad_read_fn)(int32_t, OrbisPadData *, int32_t);
typedef int32_t (*pad_state_fn)(int32_t, OrbisPadData *);

static uint64_t   *g_read_slots[MAX_SLOTS], *g_state_slots[MAX_SLOTS];
static int         g_read_count, g_state_count;
static atomic_int  g_pad_handle = -1;
static atomic_int  g_in_hook;
static atomic_flag g_filter_lock = ATOMIC_FLAG_INIT;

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

    while (atomic_flag_test_and_set(&g_filter_lock))
        ;
    atomic_store(&g_vanta.pad_hooked, 1);
    pad_verdict_t v = pad_evaluate(&g_vanta, data[newest].buttons, sceKernelGetProcessTime());
    atomic_flag_clear(&g_filter_lock);

    for (int i = 0; i < n; i++) {
        data[i].buttons &= ~v.clear;
        if (v.zero_r2) data[i].analogButtons.r2 = 0;
        if (v.zero_l2) data[i].analogButtons.l2 = 0;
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

static int slots_write(uint64_t **slots, int count, uint64_t value) {
    int kept = 0;
    for (int i = 0; i < count; i++) {
        if (!make_writable((uint64_t)slots[i], 8))
            continue;
        __atomic_store_n(slots[i], value, __ATOMIC_SEQ_CST);
        slots[kept++] = slots[i];
    }
    return kept;
}

/* Returns the number of redirected slots. Safe to call again while it is 0. */
static int pad_install(void) {
    pad_read_fn  read_fn  = scePadRead;
    pad_state_fn state_fn = scePadReadState;
    g_read_count = g_state_count = 0;
    for (int i = 0; i < g_segment_count; i++) {
        if (g_segments[i].prot & VM_PROT_EXECUTE)
            continue;
        uint64_t base = (uint64_t)g_segments[i].address, size = g_segments[i].size;
        g_read_count  = import_find(base, size, (uint64_t)read_fn,  g_read_slots,  g_read_count,  MAX_SLOTS);
        g_state_count = import_find(base, size, (uint64_t)state_fn, g_state_slots, g_state_count, MAX_SLOTS);
    }
    g_read_count  = slots_write(g_read_slots,  g_read_count,  (uint64_t)pad_read_hook);
    g_state_count = slots_write(g_state_slots, g_state_count, (uint64_t)pad_state_hook);
    return g_read_count + g_state_count;
}

static void pad_remove(void) {
    pad_read_fn  read_fn  = scePadRead;
    pad_state_fn state_fn = scePadReadState;
    slots_write(g_read_slots,  g_read_count,  (uint64_t)read_fn);
    slots_write(g_state_slots, g_state_count, (uint64_t)state_fn);
    g_read_count = g_state_count = 0;
    sceKernelUsleep(50000); /* callers that already loaded the old pointer */
    while (atomic_load(&g_in_hook))
        sceKernelUsleep(1000);
}

/* ---- Experimental framebuffer overlay ----------------------------- */

#ifdef VANTA_OVERLAY
HOOK_INIT(sceVideoOutRegisterBuffers);
HOOK_INIT(sceVideoOutSubmitFlip);

static int32_t sceVideoOutRegisterBuffers_hook(int32_t handle, int32_t start,
        void *const *addrs, int32_t num, const OrbisVideoOutBufferAttribute *attr) {
    int32_t ret = HOOK_CONTINUE(sceVideoOutRegisterBuffers,
        int32_t (*)(int32_t, int32_t, void *const *, int32_t,
                    const OrbisVideoOutBufferAttribute *),
        handle, start, addrs, num, attr);
    if (ret < 0 || !addrs || !attr)
        return ret;

    klog("[Vanta] buffers: fmt=0x%x tmode=%d %ux%u pitch=%u start=%d num=%d\n",
         attr->format, attr->tmode, attr->width, attr->height,
         attr->pixelPitch, start, num);

    /* Plain CPU writes into a tiled buffer only produce garbage. */
    if (attr->tmode != ORBIS_VIDEO_OUT_TILING_MODE_LINEAR)
        return ret;

    for (int i = 0; i < num; i++) {
        int slot = start + i;
        if (slot < 0 || slot >= FB_MAX_BUFFERS)
            continue;
        g_vanta.fb.buffers[slot] = addrs[i];
        if (slot + 1 > g_vanta.fb.buffer_count)
            g_vanta.fb.buffer_count = slot + 1;
    }
    g_vanta.fb.width  = (int)attr->width;
    g_vanta.fb.height = (int)attr->height;
    g_vanta.fb.pitch  = (int)attr->pixelPitch * 4;
    g_vanta.fb.ready  = 1;
    return ret;
}

static int32_t sceVideoOutSubmitFlip_hook(int32_t handle, int32_t index,
                                          uint32_t mode, int64_t arg) {
    if (atomic_load(&g_vanta.running) && g_vanta.fb.ready &&
        index >= 0 && index < g_vanta.fb.buffer_count && g_vanta.fb.buffers[index]) {
        esp_render(&g_vanta, g_vanta.fb.buffers[index]);
        menu_render(&g_vanta, g_vanta.fb.buffers[index]);
    }
    return HOOK_CONTINUE(sceVideoOutSubmitFlip,
        int32_t (*)(int32_t, int32_t, uint32_t, int64_t), handle, index, mode, arg);
}

static void overlay_remove(void) {
    if (Detour_sceVideoOutSubmitFlip.StubPtr)      UNHOOK(sceVideoOutSubmitFlip);
    if (Detour_sceVideoOutRegisterBuffers.StubPtr) UNHOOK(sceVideoOutRegisterBuffers);
}

static int overlay_install(void) {
    HOOK(sceVideoOutRegisterBuffers);
    HOOK(sceVideoOutSubmitFlip);
    if (!Detour_sceVideoOutRegisterBuffers.StubPtr ||
        !Detour_sceVideoOutSubmitFlip.StubPtr) {
        overlay_remove();
        return 0;
    }
    return 1;
}
#endif

/* ---- Worker thread ------------------------------------------------ */

static void game_tick(vanta_state_t *st) {
    const vanta_features_t *f = &st->features;
    if (f->player_esp || f->hostile_esp || f->passive_esp || f->chest_esp ||
        f->item_esp || f->coord_hud) {
        game_read_local_player(st);
        game_read_view_matrix(st);
    }
    if (f->player_esp || f->hostile_esp || f->passive_esp || f->item_esp)
        game_read_entities(st);
    else
        st->entity_count = 0;
    if (f->chest_esp)
        game_read_block_entities(st);
    else
        st->block_entity_count = 0;
    game_patch_reach(st, f->reach);
    if (f->no_fall_damage)
        game_patch_fall_damage(st);
    if (f->force_day)
        game_patch_daytime(st);
}

static void *vanta_thread(void *unused) {
    (void)unused;
    for (int waited = 0; waited < START_DELAY_US && atomic_load(&g_vanta.running);
         waited += 100000)
        sceKernelUsleep(100000);
    if (!atomic_load(&g_vanta.running))
        return NULL;

    /* Resolved here: the eboot is certainly mapped by now. */
    if (!resolve_module(&g_vanta) || !game_init(&g_vanta)) {
        g_vanta.module.base = 0;
        klog("[Vanta] eboot module not resolved\n");
    } else {
        klog("[Vanta] eboot base=0x%lx size=0x%lx\n",
             (unsigned long)g_vanta.module.base, (unsigned long)g_vanta.module.size);
    }

    OrbisUserServiceInitializeParams up;
    up.priority = ORBIS_KERNEL_PRIO_FIFO_LOWEST;
    sceUserServiceInitialize(&up); /* harmless if the game already did it */
    scePadInit();
    vanta_notify("Vanta 1.1 loaded\nPress R3 for the menu");

    int32_t pad = -1;
    int last_rev = atomic_load(&g_vanta.menu.revision), pending = 0;
    int slots = 0, tries = 0, wait = 0, announced = 0;

    while (atomic_load(&g_vanta.running)) {
        if (pad < 0) {
            int32_t user = -1;
            if (sceUserServiceGetInitialUser(&user) == 0)
                pad = scePadGetHandle(user, 0, 0); /* never open it ourselves */
        }
        atomic_store(&g_pad_handle, pad);

        /* The import may only be bound once the game has used it: retry. */
        if (pad >= 0 && !slots && tries < 60 && wait-- <= 0) {
            slots = pad_install();
            tries++;
            wait = 60;
            if (slots || tries == 60)
                klog("[Vanta] pad slots: read=%d state=%d\n", g_read_count, g_state_count);
        }
        if (!announced && atomic_load(&g_vanta.pad_hooked)) {
            announced = 1;
            vanta_notify("Vanta: autoclicker ready");
        }

        if (pad >= 0 && !atomic_load(&g_vanta.pad_hooked)) {
            OrbisPadData data;
            memset(&data, 0, sizeof(data));
            if (scePadReadState(pad, &data) != 0)
                pad = -1;
            else if (data.connected)
                menu_update(&g_vanta, data.buttons);
        }

        /* Notifications queue up, so wait until the user stops pressing. */
        int rev = atomic_load(&g_vanta.menu.revision);
        if (rev != last_rev) {
            last_rev = rev;
            pending = NOTIFY_SETTLE;
        } else if (pending > 0 && --pending == 0) {
            char text[256];
            menu_text(&g_vanta, text, sizeof(text));
            vanta_notify(text);
        }

        if (g_vanta.module.base)
            game_tick(&g_vanta);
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
    pad_remove();
    game_patch_reach(&g_vanta, 0);
#ifdef VANTA_OVERLAY
    overlay_remove();
#endif
}

attr_public int32_t plugin_load(int32_t argc, const char *argv[]) {
    (void)argc; (void)argv;
    memset(&g_vanta, 0, sizeof(g_vanta));
    g_vanta.offsets = vanta_offsets_default();
    g_vanta.features.cps = 10;
    g_vanta.features.reach_tenths = REACH_MIN;
    g_vanta.features.through_walls = 1;
    atomic_store(&g_vanta.running, 1);

#ifdef VANTA_OVERLAY
    if (!overlay_install())
        klog("[Vanta] overlay hooks failed, menu uses notifications only\n");
#endif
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
