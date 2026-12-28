/*
 * main.c - Vanta.prx GoldHEN plugin entry point.
 *
 * Default build: one worker thread polls the pad and shows the menu through
 * system notifications. No function hooks are installed.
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
attr_public uint32_t    g_pluginVersion = 0x00000100; /* 1.00 */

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

/* ---- Main module -------------------------------------------------- */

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
        st->module.base = lo;
        st->module.size = hi - lo;
        return 1;
    }
    return 0;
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
    vanta_notify("Vanta 1.0 loaded\nPress R3 for the menu");

    int32_t pad = -1;
    int last_sig = menu_signature(&g_vanta), pending = 0;

    while (atomic_load(&g_vanta.running)) {
        if (pad < 0) {
            int32_t user = -1;
            if (sceUserServiceGetInitialUser(&user) == 0)
                pad = scePadGetHandle(user, 0, 0); /* never open it ourselves */
        }
        if (pad >= 0) {
            OrbisPadData data;
            memset(&data, 0, sizeof(data));
            if (scePadReadState(pad, &data) != 0)
                pad = -1;
            else if (data.connected)
                menu_update(&g_vanta, data.buttons);
        }

        /* Notifications queue up, so wait until the user stops pressing. */
        int sig = menu_signature(&g_vanta);
        if (sig != last_sig) {
            last_sig = sig;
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
#ifdef VANTA_OVERLAY
    overlay_remove();
#endif
}

attr_public int32_t plugin_load(int32_t argc, const char *argv[]) {
    (void)argc; (void)argv;
    memset(&g_vanta, 0, sizeof(g_vanta));
    g_vanta.offsets = vanta_offsets_default();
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
