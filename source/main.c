/*
 * main.c — Vanta.prx GoldHEN Plugin Entry Point
 *
 * Plugin lifecycle:
 *   module_start -> plugin_load -> [game runs] -> plugin_unload -> module_stop
 *
 * We hook sceVideoOutSubmitFlip to draw our overlay each frame,
 * and sceVideoOutRegisterBuffers to capture framebuffer addresses.
 * Controller input is polled via scePadReadState.
 *
 * Build: OpenOrbis PS4 Toolchain + GoldHEN Plugins SDK
 */

#include <stdio.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/*  PS4 / Orbis system headers (OpenOrbis SDK)                       */
/* ------------------------------------------------------------------ */

#include <orbis/libkernel.h>
#include <orbis/Pad.h>
#include <orbis/SystemService.h>
#include <orbis/VideoOut.h>
#include <orbis/UserService.h>

/* ------------------------------------------------------------------ */
/*  GoldHEN Plugin SDK                                               */
/* ------------------------------------------------------------------ */

/*
 * plugin_common.h provides:
 *   attr_public     — __attribute__((used, visibility("default")))
 *   attr_module_hidden — __attribute__((weak, visibility("hidden")))
 *   final_printf    — debug output to kernel log
 *   NotifyStatic    — push a PS4 notification to the user
 *   TEX_ICON_SYSTEM — icon ID for notifications
 *
 * If building against the GoldHEN_Plugins_Repository common/ dir,
 * include "plugin_common.h". If building against the standalone
 * GoldHEN_Plugins_SDK, include "GoldHEN.h".
 *
 * Adjust the include path to match your SDK layout.
 */

/* Try both include styles — one will resolve depending on SDK setup */
#if __has_include("plugin_common.h")
    #include "plugin_common.h"
#elif __has_include("GoldHEN/GoldHEN.h")
    #include "GoldHEN/GoldHEN.h"
#else
    /* Fallback definitions if neither header is found */
    #define attr_public     __attribute__((used)) __attribute__((visibility("default")))
    #define attr_module_hidden __attribute__((weak)) __attribute__((visibility("hidden")))
    #define final_printf(fmt, ...) /* noop */

    static inline void NotifyStatic(int icon, const char* msg) {
        OrbisNotificationRequest req;
        memset(&req, 0, sizeof(req));
        req.type = 0;
        req.useIconImageUri = 0;
        req.targetId = -1;
        snprintf(req.message, sizeof(req.message), "%s", msg);
        sceKernelSendNotificationRequest(0, &req, sizeof(req), 0);
    }
    #define TEX_ICON_SYSTEM 0
#endif

#include "../include/vanta.h"

/* ------------------------------------------------------------------ */
/*  GoldHEN plugin metadata                                          */
/* ------------------------------------------------------------------ */

attr_public const char*    g_pluginName    = "Vanta";
attr_public const char*    g_pluginDesc    = "Minecraft Bedrock ESP & Utilities";
attr_public const char*    g_pluginAuth    = "Black090947474";
attr_public uint32_t       g_pluginVersion = VANTA_VERSION_U32;

/* ------------------------------------------------------------------ */
/*  Global state                                                      */
/* ------------------------------------------------------------------ */

vanta_state_t g_vanta;

/* ------------------------------------------------------------------ */
/*  Hook infrastructure                                               */
/*                                                                    */
/*  GoldHEN provides function hooking. The exact API depends on       */
/*  the SDK version. Common approaches:                               */
/*    1. GoldHEN_Hook library with HOOK_INIT / HOOK_INSTALL macros   */
/*    2. Manual function pointer swap via sys_dynlib_dlsym            */
/*                                                                    */
/*  We use manual hooking for maximum compatibility.                  */
/* ------------------------------------------------------------------ */

/* Original function pointers — saved before hook */
static int (*orig_sceVideoOutSubmitFlip)(int handle, int bufIndex,
                                          int flipMode, int64_t flipArg) = NULL;
static int (*orig_sceVideoOutRegisterBuffers)(int handle, int startIndex,
                                               void* const* addresses,
                                               int bufferNum,
                                               const void* attr) = NULL;
static int (*orig_scePadReadState)(int handle, void* data) = NULL;

/* ------------------------------------------------------------------ */
/*  Framebuffer capture hook                                         */
/* ------------------------------------------------------------------ */

static int hook_sceVideoOutRegisterBuffers(int handle, int startIndex,
                                            void* const* addresses,
                                            int bufferNum,
                                            const void* attr) {
    /* Capture buffer addresses */
    if (addresses && bufferNum > 0) {
        int count = bufferNum;
        if (count > FB_MAX_BUFFERS) count = FB_MAX_BUFFERS;

        for (int i = 0; i < count; i++) {
            g_vanta.fb.buffers[i] = addresses[i];
        }
        g_vanta.fb.buffer_count = count;

        /* Try to extract dimensions from attr (SceVideoOutBufferAttribute)
         * The struct layout depends on the SDK version.
         * Default to 1080p if we can't read it. */
        g_vanta.fb.width  = SCREEN_W_DEFAULT;
        g_vanta.fb.height = SCREEN_H_DEFAULT;
        g_vanta.fb.pitch  = g_vanta.fb.width * 4; /* BGRA = 4 bytes/pixel */

        if (addresses[0]) {
            g_vanta.fb.ready = 1;
            final_printf("[Vanta] Captured %d framebuffers at base %p\n",
                         count, addresses[0]);
        }
    }

    return orig_sceVideoOutRegisterBuffers(handle, startIndex, addresses,
                                            bufferNum, attr);
}

/* ------------------------------------------------------------------ */
/*  Frame render hook                                                */
/* ------------------------------------------------------------------ */

static int hook_sceVideoOutSubmitFlip(int handle, int bufIndex,
                                       int flipMode, int64_t flipArg) {
    if (!atomic_load(&g_vanta.running))
        goto passthrough;

    if (!g_vanta.fb.ready)
        goto passthrough;

    if (bufIndex < 0 || bufIndex >= g_vanta.fb.buffer_count)
        goto passthrough;

    uint32_t* fb = (uint32_t*)g_vanta.fb.buffers[bufIndex];
    if (!fb)
        goto passthrough;

    g_vanta.fb.current_index = bufIndex;

    /* ---- Per-frame game reads ---- */

    /* Read local player position */
    game_read_local_player(&g_vanta);

    /* Read view-projection matrix */
    game_read_view_matrix(&g_vanta);

    /* Read entities */
    int any_entity_esp = g_vanta.features.player_esp ||
                         g_vanta.features.hostile_esp ||
                         g_vanta.features.passive_esp ||
                         g_vanta.features.item_esp;
    if (any_entity_esp) {
        game_read_entities(&g_vanta);
    }

    /* Read block entities */
    if (g_vanta.features.chest_esp) {
        game_read_block_entities(&g_vanta);
    }

    /* ---- Apply patches ---- */

    if (g_vanta.features.no_fall_damage) {
        game_patch_fall_damage(&g_vanta);
    }
    if (g_vanta.features.force_day) {
        game_patch_daytime(&g_vanta);
    }

    /* ---- Render overlay ---- */

    esp_render(&g_vanta, fb);
    menu_render(&g_vanta, fb);

passthrough:
    return orig_sceVideoOutSubmitFlip(handle, bufIndex, flipMode, flipArg);
}

/* ------------------------------------------------------------------ */
/*  Input polling hook                                               */
/* ------------------------------------------------------------------ */

static int hook_scePadReadState(int handle, void* data) {
    int ret = orig_scePadReadState(handle, data);

    if (ret == 0 && data && atomic_load(&g_vanta.running)) {
        /*
         * ScePadData layout (from OpenOrbis):
         *   uint32_t buttons;     // at offset 0x10 (may vary)
         *   ...
         *
         * The exact offset of the buttons field depends on the
         * SDK version and struct packing. Common offsets:
         *   OpenOrbis: offsetof(ScePadData, buttons)
         *   Some SDKs: 0x10
         *
         * We try the standard struct access first.
         */
        uint32_t buttons = 0;

        /* Try reading buttons from the standard ScePadData struct.
         * If the SDK defines ScePadData with a buttons field, use it.
         * Otherwise fall back to known offset 0x10. */
        #ifdef SCE_PAD_BUTTON_CROSS  /* SDK has pad definitions */
            ScePadData* pad = (ScePadData*)data;
            buttons = pad->buttons;
        #else
            /* Fallback: buttons at offset 0x10 in the pad data struct */
            buttons = *(uint32_t*)((uint8_t*)data + 0x10);
        #endif

        menu_update(&g_vanta, buttons);
    }

    return ret;
}

/* ------------------------------------------------------------------ */
/*  Hook installation via sys_dynlib_dlsym                           */
/* ------------------------------------------------------------------ */

/*
 * On PS4, we resolve library functions via sceKernelDlsym and
 * patch their GOT/PLT entries, or use GoldHEN's hooking API.
 *
 * The simplest approach for a GoldHEN plugin is to use the
 * GoldHEN_Hook library's detour mechanism.
 *
 * Since the exact API varies, we provide both approaches.
 */

/* GoldHEN Hook API (if available) */
#if __has_include("GoldHEN/Hook.h")
    #include "GoldHEN/Hook.h"
    #define USE_GOLDHEN_HOOK 1
#endif

static int install_hooks(void) {
    int ret;

#ifdef USE_GOLDHEN_HOOK
    /* Method 1: GoldHEN Hook library */

    /* Hook sceVideoOutSubmitFlip */
    ret = GoldHEN_Hook_Function(
        sceVideoOutSubmitFlip,
        hook_sceVideoOutSubmitFlip,
        (void**)&orig_sceVideoOutSubmitFlip
    );
    if (ret != 0) {
        final_printf("[Vanta] Failed to hook sceVideoOutSubmitFlip: 0x%X\n", ret);
        return -1;
    }

    /* Hook sceVideoOutRegisterBuffers */
    ret = GoldHEN_Hook_Function(
        sceVideoOutRegisterBuffers,
        hook_sceVideoOutRegisterBuffers,
        (void**)&orig_sceVideoOutRegisterBuffers
    );
    if (ret != 0) {
        final_printf("[Vanta] Failed to hook sceVideoOutRegisterBuffers: 0x%X\n", ret);
        return -1;
    }

    /* Hook scePadReadState */
    ret = GoldHEN_Hook_Function(
        scePadReadState,
        hook_scePadReadState,
        (void**)&orig_scePadReadState
    );
    if (ret != 0) {
        final_printf("[Vanta] Failed to hook scePadReadState: 0x%X\n", ret);
        return -1;
    }

#else
    /* Method 2: Manual hooking via import table patching
     *
     * This is a fallback. The GoldHEN SDK's hooking mechanism
     * is preferred because it handles thread safety.
     *
     * For manual hooking:
     * 1. Resolve the function address via sceKernelDlsym
     * 2. Save the original
     * 3. Write our hook address into the import slot
     *
     * This requires the functions to be imported by the game,
     * which they are (every PS4 game uses VideoOut and Pad).
     */

    /* Resolve originals from libSceVideoOut */
    int handle_vo = 0;
    ret = sceKernelLoadStartModule("libSceVideoOut.sprx", 0, NULL, 0, NULL, NULL);
    if (ret >= 0) handle_vo = ret;

    if (handle_vo > 0) {
        sceKernelDlsym(handle_vo, "sceVideoOutSubmitFlip",
                       (void**)&orig_sceVideoOutSubmitFlip);
        sceKernelDlsym(handle_vo, "sceVideoOutRegisterBuffers",
                       (void**)&orig_sceVideoOutRegisterBuffers);
    }

    /* Resolve original from libScePad */
    int handle_pad = 0;
    ret = sceKernelLoadStartModule("libScePad.sprx", 0, NULL, 0, NULL, NULL);
    if (ret >= 0) handle_pad = ret;

    if (handle_pad > 0) {
        sceKernelDlsym(handle_pad, "scePadReadState",
                       (void**)&orig_scePadReadState);
    }

    if (!orig_sceVideoOutSubmitFlip || !orig_scePadReadState) {
        final_printf("[Vanta] Failed to resolve system functions\n");
        return -1;
    }

    /*
     * NOTE: The actual inline patching / GOT overwrite code is
     * platform-specific and depends on memory protection.
     * On PS4, use sceKernelMprotect to make the GOT writable,
     * then overwrite the function pointer.
     *
     * GoldHEN's built-in hooking is STRONGLY recommended instead.
     */

    final_printf("[Vanta] Manual hook setup — GOT patching needed\n");
    final_printf("[Vanta] Use GoldHEN_Hook library for proper hooking\n");
#endif

    return 0;
}

static void remove_hooks(void) {
#ifdef USE_GOLDHEN_HOOK
    /* GoldHEN Hook library handles unhooking */
    GoldHEN_Unhook_Function(sceVideoOutSubmitFlip);
    GoldHEN_Unhook_Function(sceVideoOutRegisterBuffers);
    GoldHEN_Unhook_Function(scePadReadState);
#else
    /* Manual: restore original pointers if we patched them */
    /* (skipped if GOT patching wasn't done) */
#endif
}

/* ------------------------------------------------------------------ */
/*  Module base resolution                                           */
/* ------------------------------------------------------------------ */

static int resolve_module_base(vanta_state_t* st) {
    /*
     * Find the main executable module (eboot.bin) base address.
     *
     * On PS4, we use sceKernelGetModuleInfo for module ID 0
     * (the main module), or iterate with sceKernelGetModuleList.
     */

    OrbisKernelModuleInfo info;
    memset(&info, 0, sizeof(info));
    info.size = sizeof(info);

    /* Module ID 0 is typically the main executable */
    int ret = sceKernelGetModuleInfo(0, &info);
    if (ret == 0 && info.segmentInfo[0].address) {
        st->module.base = (uint64_t)info.segmentInfo[0].address;
        st->module.size = info.segmentInfo[0].size;

        final_printf("[Vanta] Module base: 0x%lX, size: 0x%lX\n",
                     st->module.base, st->module.size);
        return 1;
    }

    /* Fallback: try iterating modules to find the game */
    int module_ids[256];
    size_t num_modules = 256;
    ret = sceKernelGetModuleList(module_ids, 256, &num_modules);
    if (ret != 0)
        return 0;

    for (size_t i = 0; i < num_modules; i++) {
        memset(&info, 0, sizeof(info));
        info.size = sizeof(info);
        ret = sceKernelGetModuleInfo(module_ids[i], &info);
        if (ret != 0) continue;

        /* Look for the main executable (eboot.bin) */
        if (info.segmentInfo[0].address && info.segmentInfo[0].size > 0x100000) {
            st->module.base = (uint64_t)info.segmentInfo[0].address;
            st->module.size = info.segmentInfo[0].size;

            final_printf("[Vanta] Found module #%d: base 0x%lX size 0x%lX\n",
                         module_ids[i], st->module.base, st->module.size);
            return 1;
        }
    }

    return 0;
}

/* ------------------------------------------------------------------ */
/*  Plugin init / shutdown                                           */
/* ------------------------------------------------------------------ */

static int vanta_init(void) {
    memset(&g_vanta, 0, sizeof(g_vanta));

    /* Default offsets — all UNKNOWN */
    g_vanta.offsets = vanta_offsets_default();

    /* Default features — all off */
    g_vanta.features.player_esp     = 0;
    g_vanta.features.hostile_esp    = 0;
    g_vanta.features.passive_esp    = 0;
    g_vanta.features.chest_esp      = 0;
    g_vanta.features.item_esp       = 0;
    g_vanta.features.coord_hud      = 0;
    g_vanta.features.no_fall_damage = 0;
    g_vanta.features.force_day      = 0;

    /* Menu */
    g_vanta.menu.state   = MENU_CLOSED;
    g_vanta.menu.cursor  = 0;

    /* Resolve module base */
    if (!resolve_module_base(&g_vanta)) {
        final_printf("[Vanta] Failed to resolve module base\n");
        /* Continue anyway — features that need the base will be gated */
    }

    /* Init game module */
    game_init(&g_vanta);

    /*
     * AOB SCANNING PLACEHOLDER
     *
     * This is where you'd run pattern scans to fill in the offsets.
     * Example:
     *
     *   uint64_t addr = aob_scan(g_vanta.module.base, g_vanta.module.size,
     *                            "48 8B ?? ?? ?? ?? ?? 48 85 C0 74");
     *   if (addr) {
     *       // Extract the RVA from the instruction
     *       int32_t rva = *(int32_t*)(addr + 3);
     *       g_vanta.offsets.entity_list_ptr = (addr + 7 + rva) - g_vanta.module.base;
     *   }
     *
     * Each pattern must be found from the actual eboot.bin first.
     * See config.h for RE recipes.
     */

    /* Install hooks */
    if (install_hooks() != 0) {
        final_printf("[Vanta] Hook installation failed\n");
        return -1;
    }

    atomic_store(&g_vanta.running, 1);
    atomic_store(&g_vanta.initialized, 1);

    NotifyStatic(TEX_ICON_SYSTEM, "Vanta v1.0 loaded\nR3 to open menu");
    final_printf("[Vanta] Plugin initialized successfully\n");

    return 0;
}

static void vanta_shutdown(void) {
    atomic_store(&g_vanta.running, 0);

    /* Wait a frame to ensure hooks aren't mid-execution */
    sceKernelUsleep(50000); /* 50ms */

    remove_hooks();

    NotifyStatic(TEX_ICON_SYSTEM, "Vanta unloaded");
    final_printf("[Vanta] Plugin shutdown\n");
}

/* ------------------------------------------------------------------ */
/*  GoldHEN plugin entry points                                      */
/* ------------------------------------------------------------------ */

int32_t attr_public plugin_load(int32_t argc, const char* argv[]) {
    final_printf("[Vanta] plugin_load called\n");
    return vanta_init();
}

int32_t attr_public plugin_unload(int32_t argc, const char* argv[]) {
    final_printf("[Vanta] plugin_unload called\n");
    vanta_shutdown();
    return 0;
}

/* Module start/stop — required by GoldHEN plugin format */
int64_t attr_module_hidden module_start(int64_t argc, const void *args) {
    return 0;
}

int64_t attr_module_hidden module_stop(int64_t argc, const void *args) {
    return 0;
}
