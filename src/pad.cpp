// Controller filter, called from the game's own pad reads.
// Assumes the default controls: R2 fires, tapping X runs and gallops, left stick moves.
#include "rdr.h"
#include <orbis/Pad.h>

namespace rdr::pad {

static constexpr uint32_t MENU = ORBIS_PAD_BUTTON_L3 | ORBIS_PAD_BUTTON_R3;

// Presses and releases by the clock, so it does not matter how often the game reads the controller.
struct Clicker {
    bool     down = false, active = false;
    uint64_t edge = 0;
    bool run(bool on, int rate, uint64_t now) {
        if (!on) { active = down = false; return false; }
        const uint64_t half = 500000u / (uint64_t)(rate < 1 ? 1 : rate);
        if (!active) { active = down = true; edge = now + half; return true; }
        if (now >= edge) {
            down = !down;
            edge = (now - edge < half ? edge : now) + half;          // keep the average rate exact
        }
        return down;
    }
};

static bool centred(uint8_t v) { return v > 128 - 30 && v < 128 + 30; }

static void filter(OrbisPadData *data, int n) {
    int newest = 0;
    for (int i = 1; i < n; i++)
        if (data[i].timestamp > data[newest].timestamp) newest = i;
    const OrbisPadData raw = data[newest];
    if (!raw.connected) return;

    static uint32_t prev;
    static bool     swallow;             // hide the menu buttons until they are released
    static Clicker  fire, run;
    static uint64_t last_input;
    const uint64_t now = plat_now_us();
    const uint32_t held = raw.buttons, pressed = held & ~prev;
    prev = held;

    if ((held & MENU) == MENU && (pressed & MENU)) {
        g_menu_open.store(!g_menu_open.load());
        menu::revision++;
        swallow = true;
    } else if (g_menu_open.load()) {
        menu::input(pressed, held, now);
        if (!g_menu_open.load()) swallow = true;
    }
    if (swallow && !(held & (MENU | ORBIS_PAD_BUTTON_CIRCLE))) swallow = false;

    if (g_menu_open.load()) {
        for (int i = 0; i < n; i++) {
            data[i].buttons &= ORBIS_PAD_BUTTON_OPTIONS;
            data[i].leftStick = data[i].rightStick = {128, 128};
            data[i].analogButtons = {0, 0};
        }
        fire = run = {};
        last_input = now;
        return;
    }
    if (swallow)
        for (int i = 0; i < n; i++) data[i].buttons &= ~(MENU | ORBIS_PAD_BUTTON_CIRCLE);
    if (!g_allowed.load()) return;

    const Config cfg = g_config;
    const auto &l = raw.leftStick, &r = raw.rightStick;
    const bool r2 = held & ORBIS_PAD_BUTTON_R2, x = held & ORBIS_PAD_BUTTON_CROSS;
    const bool shot = fire.run(cfg.rapid && r2, cfg.rapid_rate, now);
    const bool kick = run.run(cfg.gallop && x, cfg.gallop_rate, now);

    // Anti-AFK: after 60 s without input, look a little to one side and back, every 30 s.
    if (held || !centred(l.x) || !centred(l.y) || !centred(r.x) || !centred(r.y) || !last_input) last_input = now;
    const uint64_t idle = now - last_input, phase = idle % 30000000;
    const int nudge = !cfg.anti_afk || idle < 60000000 ? 0 : phase < 250000 ? 90 : phase < 500000 ? -90 : 0;

    for (int i = 0; i < n; i++) {
        OrbisPadData &d = data[i];
        if (cfg.rapid && r2 && !shot) { d.buttons &= ~ORBIS_PAD_BUTTON_R2; d.analogButtons.r2 = 0; }
        if (cfg.gallop && x && !kick) d.buttons &= ~ORBIS_PAD_BUTTON_CROSS;
        if (cfg.walk && centred(l.y)) d.leftStick.y = 0;
        if (nudge) d.rightStick.x = (uint8_t)(128 + nudge);
    }
}

} // namespace rdr::pad

extern "C" void kyas_pad_filter(void *data, int count) {
    rdr::pad::filter(static_cast<OrbisPadData *>(data), count);
}
