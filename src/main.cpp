// GoldHEN plugin entry, story mode guard and worker thread.
#include "rdr.h"
#include <cstdio>
#include <cstring>
#include <orbis/UserService.h>
#include <orbis/Pad.h>
#include <orbis/libkernel.h>

#define PUBLIC extern "C" __attribute__((visibility("default")))
#define HIDDEN extern "C" __attribute__((visibility("hidden")))

PUBLIC const char *g_pluginName;
PUBLIC const char *g_pluginDesc;
PUBLIC const char *g_pluginAuth;
PUBLIC uint32_t    g_pluginVersion;
const char *g_pluginName    = "Kyas RDR";
const char *g_pluginDesc    = "Red Dead Redemption 2 story mode menu";
const char *g_pluginAuth    = "Black090947474";
uint32_t    g_pluginVersion = 0x00000100;

namespace rdr {
Config            g_config{};
std::atomic<bool> g_running{false}, g_menu_open{false}, g_allowed{false};

namespace guard {
static std::atomic<int> s_raw{-1};
static std::atomic<bool> s_checked{false};
int raw() { return s_raw.load(); }
const char *text() {
    return g_allowed.load() ? "signed out, story mode" : !s_checked.load() ? "checking..."
         : s_raw.load() == 2 ? "Sign out of PSN: story mode only" : "PSN state unknown: locked";
}
void tick(uint64_t now) {                            // worker thread
    static uint64_t next;
    if (now < next) return;
    next = now + 500000;
    int32_t user = -1;
    int r = -1;
    if (sceUserServiceGetInitialUser(&user) != 0) user = -1;
    const bool ok = !plat_psn_signed_in(user, &r);
    s_raw.store(r);
    s_checked.store(true);
    if (g_allowed.exchange(ok) && !ok) plat_notify("Kyas RDR: signed in to PSN\nEverything is off (story mode only)");
}
} // namespace guard
} // namespace rdr
using namespace rdr;

static OrbisPthread s_thread;
static bool         s_started;
static constexpr uint64_t BOOT_US = 10000000;        // let the game open its controller first

static int find_pad() {
    int32_t user = -1;
    return sceUserServiceGetInitialUser(&user) == 0 ? scePadGetHandle(user, 0, 0) : -1; // never open it ourselves
}

// Europe and America. Without an answer from GoldHEN the plugins.ini entry decides.
static bool is_rdr2() {
    char id[17], version[7];
    plat_title(id, version);
    return !id[0] || !strcmp(id, "CUSA08519") || !strcmp(id, "CUSA03041");
}

static void write_status() {
    static char text[16384];
    size_t n = (size_t)snprintf(text, sizeof(text), "Kyas RDR " RDR_VERSION "\nallowed=%d psn=0x%08x\nfinder state=%d hits=%d scanned=%d MB\n"
                                "export state=%d %d of %d MB\n", (int)g_allowed.load(), (unsigned)guard::raw(), (int)finder::state(),
                                finder::hits(), finder::scanned_mb(), (int)dump::state(), dump::done_mb(), dump::total_mb());
    n += recover::report(text + n, sizeof(text) - n);
    n += plat_report(text + n, sizeof(text) - n);
    plat_write_file(RDR_DIR "rdr_status.txt", text, n, 0);
}

static void *worker(void *) {
    if (!is_rdr2()) return nullptr;
    const uint64_t begin = plat_now_us();
    bool module = false;

    // The game registers its display buffers once, early in boot.
    while (g_running.load() && plat_now_us() - begin < BOOT_US) {
        if (!module) module = plat_resolve_module(0) != 0;
        const bool hooked = module && plat_hook_registration() > 0;
        if (module) recover::tick(plat_now_us());       // scripts loaded before the hook would never call it
        sceKernelUsleep(hooked ? 100000 : 10000);
    }
    if (!module) module = plat_resolve_module(1) != 0;
    if (!g_running.load() || !module) return nullptr;

    sceKernelMkdir("/data/KyasHub", 0777);
    sceKernelMkdir("/data/KyasHub/rdr2", 0777);
    config::load();

    OrbisUserServiceInitializeParams up{};
    up.priority = 700;                               // lowest; harmless if the game already did this
    sceUserServiceInitialize(&up);
    scePadInit();
    guard::tick(plat_now_us());
    plat_notify(g_allowed.load() ? "Kyas RDR v" RDR_VERSION "\nL3+R3: menu"
                                 : "Kyas RDR v" RDR_VERSION "\nL3+R3: menu\nSign out of PSN to unlock story mode");

    int      pad = -1, tries = 0, last_rev = menu::revision.load();
    uint64_t next_try = 0, open_since = 0, notify_at = 0, status_at = plat_now_us() + 20000000;
    bool     was_open = false, was_allowed = false;
    auto     last_state = finder::state();
    char     text[256];

    while (g_running.load()) {
        const uint64_t now = plat_now_us();
        if (pad < 0) plat_set_pad(pad = find_pad());
        if (tries < 12 && now >= next_try) {         // imports can be bound late
            plat_install();
            next_try = now + 1000000ull * (uint64_t)++tries;
        }
        guard::tick(now);
        const bool allowed = g_allowed.load();
        if (was_allowed && !allowed) finder::drop_all();
        was_allowed = allowed;
        finder::tick(now);
        recover::tick(now);
        dump::tick();
        if (finder::state() != last_state) { last_state = finder::state(); menu::revision++; }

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
        sceKernelUsleep(finder::active() ? 15000 : 50000);
    }
    return nullptr;
}

PUBLIC int32_t plugin_load(int32_t, const char **) {
    config::defaults();
    g_running.store(true);
    plat_set_running(1);
    OrbisPthreadAttr attr;
    const bool big = scePthreadAttrInit(&attr) == 0 && scePthreadAttrSetstacksize(&attr, 512 * 1024) == 0;
    if (scePthreadCreate(&s_thread, big ? &attr : nullptr, (void *)worker, nullptr, "kyasrdr") != 0) {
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
    recover::disconnect();
    plat_remove();
    return 0;
}

HIDDEN int module_start(size_t, const void *) { return 0; }
HIDDEN int module_stop(size_t, const void *)  { return 0; }
