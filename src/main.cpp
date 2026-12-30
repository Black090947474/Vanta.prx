// GoldHEN plugin entry and worker thread.
#include "mc.h"
#include <cstdio>
#include <orbis/UserService.h>
#include <orbis/Pad.h>
#include <orbis/libkernel.h>

#define PUBLIC extern "C" __attribute__((visibility("default")))
#define HIDDEN extern "C" __attribute__((visibility("hidden")))

PUBLIC const char *g_pluginName;
PUBLIC const char *g_pluginDesc;
PUBLIC const char *g_pluginAuth;
PUBLIC uint32_t    g_pluginVersion;
const char *g_pluginName    = "Kyas MC";
const char *g_pluginDesc    = "Minecraft menu";
const char *g_pluginAuth    = "Black090947474";
uint32_t    g_pluginVersion = 0x00000100;

namespace mc {
Config            g_config{};
std::atomic<bool> g_running{false}, g_menu_open{false}, g_unlocked{false};
}
using namespace mc;

static OrbisPthread s_thread;
static bool         s_started;
static constexpr uint64_t BOOT_US = 10000000;      // let the game open its controller first

static int find_pad() {
    int32_t user = -1;
    return sceUserServiceGetInitialUser(&user) == 0 ? scePadGetHandle(user, 0, 0) : -1; // never open it ourselves
}

static void write_status() {
    static char text[16384];
    size_t n = (size_t)snprintf(text, sizeof(text), "Kyas MC " MC_VERSION "\nactivated=%d\n", (int)g_unlocked.load());
    n += world::report(text + n, sizeof(text) - n);
    n += plat_report(text + n, sizeof(text) - n);
    plat_write_file(MC_DIR "mc_status.txt", text, n, 0);
}

static void *worker(void *) {
    const uint64_t begin = plat_now_us();
    bool module = false, known = false;

    // The game registers its display buffers once, early in boot.
    while (g_running.load() && plat_now_us() - begin < BOOT_US) {
        if (!module && (module = plat_resolve_module(0)) && !(known = plat_has_game_strings() != 0)) return nullptr; // another game
        const bool hooked = known && plat_hook_registration() > 0;
        sceKernelUsleep(hooked ? 100000 : 10000);
    }
    if (!module) module = plat_resolve_module(1);
    if (!g_running.load() || !module || (!known && !plat_has_game_strings())) return nullptr;

    sceKernelMkdir("/data/KyasHub", 0777);
    config::load();
    key::init();

    OrbisUserServiceInitializeParams up{};
    up.priority = 700;                 // lowest; harmless if the game already did this
    sceUserServiceInitialize(&up);
    scePadInit();
    plat_notify(g_unlocked.load() ? "Kyas MC v" MC_VERSION "\nL3+R3: menu"
                                  : "Kyas MC v" MC_VERSION "\nL3+R3: menu\nGet your free code in the Key tab");

    int      pad = -1, tries = 0, last_rev = menu::revision.load();
    uint64_t next_try = 0, open_since = 0, notify_at = 0, status_at = plat_now_us() + 20000000;
    bool     was_open = false, was_ready = false;
    char     text[256];

    while (g_running.load()) {
        const uint64_t now = plat_now_us();
        if (pad < 0) plat_set_pad(pad = find_pad());
        if (tries < 12 && now >= next_try) { // imports can be bound late
            plat_install();
            next_try = now + 1000000ull * (uint64_t)++tries;
        }
        key::tick(now);
        world::tick(now);

        static Snapshot snap;
        if (!was_ready && world::needed()) {
            world::snapshot(snap);
            if (snap.have_view) { was_ready = true; plat_notify("Kyas MC: ESP ready"); }
        }

        const bool open = g_menu_open.load();
        if (open && !was_open) open_since = now;
        if (!open && was_open) { config::save(); status_at = now; }
        was_open = open;
        // Notifications replace the menu while nothing is being drawn.
        const int rev = menu::revision.load();
        if (rev != last_rev) { last_rev = rev; notify_at = now + 400000; }
        if (notify_at && now >= notify_at) {
            const uint64_t drawn = plat_last_draw_us();
            if (!open || (drawn && now - drawn < 1000000)) {
                notify_at = 0;
            } else if (now - open_since > 1000000) {
                notify_at = 0;
                menu::row_text(text, sizeof(text));
                plat_notify(text);
            }
        }
        if (now >= status_at) { status_at = now + 30000000; write_status(); }
        sceKernelUsleep(world::needed() ? 8000 : 50000);
    }
    return nullptr;
}

PUBLIC int32_t plugin_load(int32_t, const char **) {
    config::defaults();
    g_running.store(true);
    plat_set_running(1);
    OrbisPthreadAttr attr;
    const bool big = scePthreadAttrInit(&attr) == 0 && scePthreadAttrSetstacksize(&attr, 512 * 1024) == 0;
    if (scePthreadCreate(&s_thread, big ? &attr : nullptr, (void *)worker, nullptr, "kyasmc") != 0) {
        g_running.store(false);
        plat_set_running(0);
        return -1;
    }
    s_started = true;
    return 0;
}

PUBLIC int32_t plugin_unload(int32_t, const char **) {
    g_running.store(false);
    plat_set_running(0);
    if (s_started) scePthreadJoin(s_thread, nullptr);
    s_started = false;
    plat_remove();
    return 0;
}

HIDDEN int module_start(size_t, const void *) { return 0; }
HIDDEN int module_stop(size_t, const void *)  { return 0; }
