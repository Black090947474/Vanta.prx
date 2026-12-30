// Controller filter, called from the game's own pad reads.
// Assumes the default controls: R2 attack, L2 use, X jump, L3 sprint, O sneak.
#include "mc.h"
#include <orbis/Pad.h>

namespace mc::pad {

static constexpr uint32_t MENU = ORBIS_PAD_BUTTON_L3 | ORBIS_PAD_BUTTON_R3;
static std::atomic<uint32_t> s_sticks{0x80808080};
static std::atomic<int>      s_cps{0};

Sticks sticks() {
    const uint32_t v = s_sticks.load();
    return {(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)};
}
int measured_cps() { return s_cps.load(); }

static uint32_t random() {
    static uint32_t x = 2463534242u;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    return x;
}

// Presses and releases by the clock, so it does not matter how often the game reads the controller.
struct Clicker {
    bool     down = false, active = false;
    uint64_t edge = 0;
    bool run(bool on, int cps, bool jitter, uint64_t now) {
        if (!on) { active = down = false; return false; }
        const uint64_t half = 500000u / (uint64_t)(cps < 1 ? 1 : cps);
        if (!active) { active = down = true; edge = now + half; return true; }
        if (now >= edge) {
            down = !down;
            const uint64_t from = now - edge < half ? edge : now;    // keep the average rate exact
            edge = from + (jitter ? half * (75 + random() % 51) / 100 : half);
        }
        return down;
    }
};

// Presses the game saw during the last second.
static void count_click(bool pressed, uint64_t now) {
    static uint64_t at[64];
    static unsigned n;
    static bool prev;
    if (pressed && !prev) at[n++ % 64] = now;
    prev = pressed;
    int c = 0;
    for (unsigned i = 0; i < 64 && i < n; i++) c += now - at[i] < 1000000;
    s_cps.store(c);
}

static void trigger(OrbisPadData &d, uint32_t button, uint8_t &analog, bool down) {
    if (down) { d.buttons |= button; analog = 255; }
    else      { d.buttons &= ~button; analog = 0; }
}

static bool centred(uint8_t v) { return v > 128 - 30 && v < 128 + 30; }

static void filter(OrbisPadData *data, int n) {
    int newest = 0;
    for (int i = 1; i < n; i++)
        if (data[i].timestamp > data[newest].timestamp) newest = i;
    const OrbisPadData raw = data[newest];
    if (!raw.connected) return;

    static uint32_t prev;
    static bool     swallow;             // hide the menu buttons until both are released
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

    static Clicker attack, use;
    if (g_menu_open.load()) {
        for (int i = 0; i < n; i++) {
            data[i].buttons &= ORBIS_PAD_BUTTON_OPTIONS;
            data[i].leftStick = data[i].rightStick = {128, 128};
            data[i].analogButtons = {0, 0};
        }
        s_sticks.store(0x80808080);
        attack = use = {};
        return;
    }
    const auto &l = raw.leftStick, &r = raw.rightStick;
    s_sticks.store((uint32_t)l.x | (uint32_t)l.y << 8 | (uint32_t)r.x << 16 | (uint32_t)r.y << 24);
    if (swallow)
        for (int i = 0; i < n; i++) data[i].buttons &= ~(MENU | ORBIS_PAD_BUTTON_CIRCLE);

    const Config cfg = g_config;
    const bool r2 = held & ORBIS_PAD_BUTTON_R2, l2 = held & ORBIS_PAD_BUTTON_L2;
    if (!g_unlocked.load()) {
        count_click(r2, now);
        return;
    }

    const bool click_on = cfg.clicker && (r2 || cfg.clicker_always);
    const bool click = attack.run(click_on, cfg.cps, cfg.click_random, now);
    const bool place = use.run(cfg.place && l2, cfg.place_cps, cfg.click_random, now);
    count_click(click_on ? click : r2, now);

    // Anti-AFK: after 20 s without input, look a little to one side and back, every 15 s.
    static uint64_t last_input;
    static bool     was_idle;
    if (held || !centred(l.x) || !centred(l.y) || !centred(r.x) || !centred(r.y) || !last_input) last_input = now;
    const uint64_t idle = now - last_input;
    was_idle = idle > 20000000;
    int nudge = 0;
    if (cfg.anti_afk && was_idle) {
        const uint64_t phase = idle % 15000000;
        nudge = phase < 250000 ? 90 : phase < 500000 ? -90 : 0;
    }

    const bool forward = l.y < 64;
    for (int i = 0; i < n; i++) {
        OrbisPadData &d = data[i];
        if (click_on) trigger(d, ORBIS_PAD_BUTTON_R2, d.analogButtons.r2, click);
        if (cfg.place && l2) trigger(d, ORBIS_PAD_BUTTON_L2, d.analogButtons.l2, place);
        if (cfg.crits && (r2 || click_on)) d.buttons |= ORBIS_PAD_BUTTON_CROSS;
        if (cfg.walk && centred(l.y)) d.leftStick.y = 0;
        if (cfg.jump && (cfg.walk || !centred(l.x) || !centred(l.y))) d.buttons |= ORBIS_PAD_BUTTON_CROSS;
        if (cfg.sprint && !swallow && (forward || cfg.walk)) d.buttons |= ORBIS_PAD_BUTTON_L3;
        if (cfg.sneak && !swallow) d.buttons |= ORBIS_PAD_BUTTON_CIRCLE;
        if (nudge) d.rightStick.x = (uint8_t)(128 + nudge);
    }
}

} // namespace mc::pad

extern "C" void kyas_pad_filter(void *data, int count) {
    mc::pad::filter(static_cast<OrbisPadData *>(data), count);
}
