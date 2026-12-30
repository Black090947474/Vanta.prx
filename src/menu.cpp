// Menu in the style of Kyas Hub. L3+R3 opens, D-pad moves and changes, L1/R1 switch tabs, X selects, O closes.
#include "mc.h"
#include <cstdio>
#include <cstring>
#include <orbis/Pad.h>

namespace mc::menu {

std::atomic<int> revision{0};

enum class Type { Toggle, Int, Color, Action };
struct Row {
    const char *name;
    Type        type;
    void       *value;
    int         lo, hi, step;
    void      (*action)();
    const char *unit;
};

static void do_reset() { config::defaults(); }
static void do_off() {
    const Config c = g_config;
    config::defaults();                              // keeps the numbers and colour, switches everything off
    g_config.cps = c.cps; g_config.place_cps = c.place_cps; g_config.range = c.range;
    g_config.fov = c.fov; g_config.accent = c.accent;
}

#define TOGGLE(n, f)            {n, Type::Toggle, &g_config.f, 0, 1, 1, nullptr, ""}
#define INT(n, f, lo, hi, s, u) {n, Type::Int, &g_config.f, lo, hi, s, nullptr, u}
#define ACTION(n, fn)           {n, Type::Action, nullptr, 0, 0, 0, fn, ""}

static const Row COMBAT[] = {
    TOGGLE("Autoclicker (hold R2)", clicker),
    INT("Clicks per second", cps, 1, 20, 1, ""),
    TOGGLE("Click without holding R2", clicker_always),
    TOGGLE("Uneven clicks", click_random),
    TOGGLE("Fast place (hold L2)", place),
    INT("Places per second", place_cps, 1, 20, 1, ""),
    TOGGLE("Criticals (jump while hitting)", crits),
};
static const Row ESP[] = {
    TOGGLE("Player ESP", esp_player),
    TOGGLE("Chest ESP", esp_chest),
    TOGGLE("Barrels, shulkers, hoppers", esp_storage),
    TOGGLE("Hostile mobs", esp_hostile),
    TOGGLE("Animals and villagers", esp_passive),
    TOGGLE("Dropped items", esp_item),
    TOGGLE("3D boxes", boxes3d),
    TOGGLE("Tracers", tracers),
    TOGGLE("Name and distance", labels),
    ACTION("Learn chest (look at one, press X)", world::learn_chest),
    INT("Range", range, 10, 300, 10, " m"),
    INT("Field of view", fov, 30, 120, 1, ""),
};
static const Row MOVE[] = {
    TOGGLE("Auto sprint", sprint),
    TOGGLE("Auto sneak", sneak),
    TOGGLE("Auto jump", jump),
    TOGGLE("Auto walk", walk),
    TOGGLE("Anti AFK", anti_afk),
};
static const Row EXTRA[] = {
    TOGGLE("Coordinates", coords),
    TOGGLE("Player warning", radar),
    TOGGLE("CPS counter", cps_counter),
    TOGGLE("Crosshair", crosshair),
    TOGGLE("Breadcrumb trail", trail),
    TOGGLE("List of active features", hud),
    {"Menu color", Type::Color, &g_config.accent, 0, 3, 1, nullptr, ""},
    ACTION("Everything off", do_off),
    ACTION("Reset to defaults", do_reset),
};
struct Tab { const char *name; const Row *rows; int count; };
#define N(a) (int)(sizeof(a) / sizeof(Row))
static const Tab TABS[] = {{"Combat", COMBAT, N(COMBAT)}, {"ESP", ESP, N(ESP)}, {"Move", MOVE, N(MOVE)},
                           {"Extra", EXTRA, N(EXTRA)},    {"Key", nullptr, 0},  {"Status", nullptr, 0}};
static constexpr int TAB_COUNT = 6, TAB_KEY = 4;

static int  s_tab, s_row, s_digit;                   // written by the pad thread only
static char s_code[13] = "000000000000";
static const char *s_message = "";
static bool s_first = true;

static void format(const Row &r, char *out, size_t size) {
    switch (r.type) {
    case Type::Toggle: snprintf(out, size, "%s", *(bool *)r.value ? "ON" : "OFF"); break;
    case Type::Int:    snprintf(out, size, "%d%s", *(int *)r.value, r.unit); break;
    case Type::Color:  snprintf(out, size, "%d", *(int *)r.value + 1); break;
    default:           snprintf(out, size, "X"); break;
    }
}

static void change(const Row &r, int dir) {
    if (r.type == Type::Toggle) {
        *(bool *)r.value = !*(bool *)r.value;
    } else if (r.type == Type::Int) {
        const int v = *(int *)r.value + r.step * dir;
        *(int *)r.value = v < r.lo ? r.lo : v > r.hi ? r.hi : v;
    } else if (r.type == Type::Color) {
        *(int *)r.value = (*(int *)r.value + dir + r.hi + 1) % (r.hi + 1);
    }
}

static void key_input(uint32_t p) {
    if (p & ORBIS_PAD_BUTTON_UP)         s_code[s_digit] = s_code[s_digit] == '9' ? '0' : (char)(s_code[s_digit] + 1);
    else if (p & ORBIS_PAD_BUTTON_DOWN)  s_code[s_digit] = s_code[s_digit] == '0' ? '9' : (char)(s_code[s_digit] - 1);
    else if (p & ORBIS_PAD_BUTTON_LEFT)  s_digit = (s_digit + 11) % 12;
    else if (p & ORBIS_PAD_BUTTON_RIGHT) s_digit = (s_digit + 1) % 12;
    else if (p & ORBIS_PAD_BUTTON_CROSS)
        switch (key::enter(s_code)) {
        case key::Result::Ok:      s_message = "activated"; break;
        case key::Result::Expired: s_message = "this code has run out"; break;
        case key::Result::NoClock: s_message = "set the date of the console first"; break;
        default:                   s_message = "wrong code"; break;
        }
}

void input(uint32_t pressed, uint32_t held, uint64_t now) {
    static uint64_t repeat_at;
    const uint32_t dpad = ORBIS_PAD_BUTTON_UP | ORBIS_PAD_BUTTON_DOWN | ORBIS_PAD_BUTTON_LEFT | ORBIS_PAD_BUTTON_RIGHT;
    if (pressed & dpad) repeat_at = now + 400000;
    else if ((held & dpad) && now >= repeat_at) {
        pressed |= held & dpad;
        repeat_at = now + 90000;
    }
    if (s_first) { s_first = false; if (!g_unlocked.load()) s_tab = TAB_KEY; }
    if (!pressed) return;

    const Tab &t = TABS[s_tab];
    if (pressed & ORBIS_PAD_BUTTON_CIRCLE) {
        g_menu_open.store(false);
    } else if (pressed & (ORBIS_PAD_BUTTON_L1 | ORBIS_PAD_BUTTON_R1)) {
        s_tab = (s_tab + (pressed & ORBIS_PAD_BUTTON_R1 ? 1 : TAB_COUNT - 1)) % TAB_COUNT;
        s_row = 0;
    } else if (s_tab == TAB_KEY) {
        key_input(pressed);
    } else if (t.count) {
        const Row &r = t.rows[s_row];
        if (pressed & ORBIS_PAD_BUTTON_UP)         s_row = (s_row + t.count - 1) % t.count;
        else if (pressed & ORBIS_PAD_BUTTON_DOWN)  s_row = (s_row + 1) % t.count;
        else if (!g_unlocked.load())               s_tab = TAB_KEY, s_row = 0;   // nothing works without a code
        else if (pressed & ORBIS_PAD_BUTTON_LEFT)  change(r, -1);
        else if (pressed & ORBIS_PAD_BUTTON_RIGHT) change(r, 1);
        else if (pressed & ORBIS_PAD_BUTTON_CROSS) { if (r.action) r.action(); else change(r, 1); }
    }
    revision++;
}

void row_text(char *out, size_t size) {
    const Tab &t = TABS[s_tab];
    if (s_tab == TAB_KEY)
        snprintf(out, size, "Kyas MC [Key]\nNumber: %s\nCode: %.4s %.4s %.4s  digit %d\n%s", key::device(), s_code, s_code + 4,
                 s_code + 8, s_digit + 1, g_unlocked.load() ? "activated" : s_message);
    else if (!t.count)
        snprintf(out, size, "Kyas MC [%s]\nESP: %s\nOverlay: %s", t.name, world::step(), plat_overlay_status());
    else {
        char v[24];
        format(t.rows[s_row], v, sizeof(v));
        snprintf(out, size, "Kyas MC [%s]\n%s: %s", t.name, t.rows[s_row].name, g_unlocked.load() ? v : "LOCKED");
    }
}

// ---- Drawing ---------------------------------------------------------------

static constexpr uint32_t BG = 0xFF14131A, ROW = 0xFF25232E, HEAD = 0xFF0C0B10, TEXT = 0xFFF2F0F7, DIM = 0xFF8F8A99;
static constexpr uint32_t GREEN = 0xFF4CE070, RED = 0xFFF05050;
static constexpr uint32_t ACCENTS[4] = {0xFF35C98A, 0xFF6B8FFF, 0xFFE0529C, 0xFFF0A030};

static void right_text(const canvas_t *c, int right, int y, const char *s, uint32_t col) {
    draw_text(c, right - (int)strlen(s) * char_w(c), y, s, col);
}

static void draw_key(const canvas_t *c, int x, int y, uint32_t accent) {
    const int s = c->scale, line = 14 * s;
    char b[96];
    draw_text(c, x, y, "Free, but you need to be on the KyasHub Discord.", TEXT);
    y += line + 4 * s;
    draw_text(c, x, y, "1. On the KyasHub Discord, open this channel:", DIM);        y += line;
    draw_text(c, x, y, "#get-code   (Minecraft button)", accent);                                y += line;
    draw_text(c, x, y, "2. Type in your console number:", DIM);
    snprintf(b, sizeof(b), "%s", key::device());
    draw_text(c, x + 34 * char_w(c), y, b, accent);                     y += line;
    draw_text(c, x, y, "3. Enter the 12 digits here and press X:", DIM); y += line + 4 * s;
    const int box = 16 * s;
    for (int i = 0; i < 12; i++) {
        const int bx = x + i * (box + 3 * s) + i / 4 * 10 * s;
        const char d[2] = {s_code[i], 0};
        draw_fill(c, bx, y, box, 18 * s, i == s_digit ? accent : ROW);
        draw_text(c, bx + 5 * s, y + 6 * s, d, i == s_digit ? HEAD : TEXT);
    }
    y += 26 * s;
    if (g_unlocked.load()) {
        snprintf(b, sizeof(b), "Activated, %d days left", key::days_left());
        draw_text(c, x, y, b, GREEN);
    } else {
        draw_text(c, x, y, s_message[0] ? s_message : "Not activated yet", RED);
    }
}

static void draw_status(const canvas_t *c, int x, int y) {
    const int line = 14 * c->scale;
    char b[96];
    auto put = [&](uint32_t col) { draw_text(c, x, y, b, col); y += line; };
    snprintf(b, sizeof(b), "Activation: %s", g_unlocked.load() ? "active" : "missing, see Key"); put(g_unlocked.load() ? GREEN : RED);
    snprintf(b, sizeof(b), "Controller: %s", plat_pad_hooked() ? "connected" : "not found");     put(plat_pad_hooked() ? GREEN : RED);
    snprintf(b, sizeof(b), "Drawing:    %.40s", plat_overlay_status());                          put(TEXT);
    snprintf(b, sizeof(b), "Game data:  %.44s", world::step());                                  put(TEXT);
    snprintf(b, sizeof(b), "Players: %d   Chests: %d   Storage: %d", world::count(Kind::Player), world::count(Kind::Chest),
             world::count(Kind::Storage));                                                        put(TEXT);
    snprintf(b, sizeof(b), "Mobs: %d   Animals: %d   Items: %d", world::count(Kind::Hostile), world::count(Kind::Passive),
             world::count(Kind::Item));                                                           put(TEXT);
    y += 6 * c->scale;
    snprintf(b, sizeof(b), "Problems? Send " MC_DIR "mc_status.txt");                            put(DIM);
}

void draw(const canvas_t *c) {
    const int s = c->scale, w = 342 * s, h = 238 * s, x = (c->width - w) / 2, y = (c->height - h) / 2;
    const uint32_t accent = ACCENTS[g_config.accent & 3];
    const int tab = s_tab, row = s_row;
    const Tab &t = TABS[tab];
    const bool open = g_unlocked.load();

    draw_fill(c, x, y, w, 18 * s, HEAD);
    draw_text(c, x + 6 * s, y + 6 * s, "KYAS MC", accent);
    right_text(c, x + w - 6 * s, y + 6 * s, "v" MC_VERSION, DIM);
    const int tw = w / TAB_COUNT;
    for (int i = 0; i < TAB_COUNT; i++) {
        draw_fill(c, x + i * tw, y + 18 * s, tw, 15 * s, i == tab ? accent : ROW);
        draw_text(c, x + i * tw + 6 * s, y + 22 * s, TABS[i].name, i == tab ? HEAD : TEXT);
    }
    draw_fill(c, x, y + 33 * s, w, h - 33 * s, BG);

    int ry = y + 38 * s;
    if (tab == TAB_KEY) draw_key(c, x + 9 * s, ry + 4 * s, accent);
    else if (!t.count)  draw_status(c, x + 9 * s, ry + 4 * s);
    for (int i = 0; i < t.count; i++, ry += 15 * s) {
        const Row &r = t.rows[i];
        char v[24];
        format(r, v, sizeof(v));
        draw_fill(c, x + 4 * s, ry, w - 8 * s, 13 * s, ROW);
        if (r.type == Type::Int)
            draw_fill(c, x + 4 * s, ry + 11 * s, (w - 8 * s) * (*(int *)r.value - r.lo) / (r.hi - r.lo), 2 * s, open ? accent : DIM);
        draw_text(c, x + 9 * s, ry + 3 * s, r.name, open ? TEXT : DIM);
        const uint32_t col = !open || r.type == Type::Action ? DIM : r.type == Type::Toggle ? (*(bool *)r.value ? GREEN : DIM) : TEXT;
        right_text(c, x + w - 9 * s, ry + 3 * s, open ? v : "LOCKED", col);
        if (i == row) draw_frame(c, x + 4 * s, ry, w - 8 * s, 13 * s, accent);
    }
    draw_text(c, x + 6 * s, y + h - 11 * s, tab == TAB_KEY ? "D-pad: digits  X: check  L1/R1: tab  O: close"
                                                           : "D-pad: change  X: select  L1/R1: tab  O: close", DIM);
}

} // namespace mc::menu
