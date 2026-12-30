// Menu in the style of Kyas Hub. L3+R3 opens, D-pad moves and changes, L1/R1 switch tabs, X selects, O closes.
#include "rdr.h"
#include <cstdio>
#include <cstring>
#include <orbis/Pad.h>

namespace rdr::menu {

using finder::Cmd;
using finder::What;
std::atomic<int> revision{0};

enum class Type { Toggle, Int, What, Digits, Color, Slot, Action, Pick };
struct Row {
    const char *name;
    Type        type;
    void       *value;
    int         lo, hi;                              // Slot: lo = index
    void      (*action)();
    const char *unit;
};

static constexpr int DIGITS = 8;
struct Entry { char d[DIGITS + 1] = "00000000"; int at = DIGITS - 1; };
static Entry s_now, s_new;                           // written by the pad thread only
static What  s_what = What::Money;
static const char *const WHATS[] = {"Money", "Ammo", "XP", "Collectable", "Whole number", "Decimal"};

// Recover tab
struct Pick { int at, count; const char *const *names; };
static const char *const CASH_NAMES[] = {"$100", "$1,000", "$10,000", "$50,000"}, *const XP_NAMES[] = {"50", "100", "500", "1000"};
static const char *const WHO_NAMES[] = {"All three", "Health", "Stamina", "Dead Eye"};
static constexpr int CASH[] = {10000, 100000, 1000000, 5000000}, XP[] = {50, 100, 500, 1000}, WHO[] = {7, 1, 2, 4};
static Pick s_cash{0, 4, CASH_NAMES}, s_who{0, 4, WHO_NAMES}, s_xp{0, 4, XP_NAMES}, s_set{0, recover::SETS, nullptr};
static constexpr int TAB_FINDER = 0, TAB_RECOVER = 1, TAB_VALUES = 2, TAB_EXPORT = 5;
static int s_tab, s_row;
static const char *picked(const Pick &p) { return p.names ? p.names[p.at] : recover::set_name(p.at); }

static int value_of(const Entry &e) {
    int v = 0;
    for (int i = 0; i < DIGITS; i++) v = v * 10 + (e.d[i] - '0');
    return v;
}
static void entry_text(const Entry &e, char *out, size_t size) {
    if (s_what == What::Money) snprintf(out, size, "$%.6s.%.2s", e.d, e.d + 6);
    else                       snprintf(out, size, "%s", e.d);
}

static void send(Cmd c, const Entry &e) { finder::request(c, s_what, value_of(e)); }
static void do_add()    { recover::request(recover::Job::AddMoney, CASH[s_cash.at], 0); }
static void do_take()   { recover::request(recover::Job::TakeMoney, CASH[s_cash.at], 0); }
static void do_xp()     { recover::request(recover::Job::Xp, WHO[s_who.at], XP[s_xp.at]); }
static void do_items()  { recover::request(recover::Job::Items, s_set.at, 0); }
static void do_search() { send(Cmd::Search, s_now); }
static void do_up()     { send(Cmd::Up, s_now); }
static void do_down()   { send(Cmd::Down, s_now); }
static void do_same()   { send(Cmd::Same, s_now); }
static void do_set()    { send(Cmd::Set, s_new); }
static void do_freeze() { send(Cmd::Freeze, s_new); }
static void do_restart(){ send(Cmd::Reset, s_now); }
static void do_clear()  { for (int i = 0; i < finder::SLOTS; i++) finder::remove(i); }
static void do_off() {
    const Config c = g_config;
    config::defaults();                              // keeps the numbers and colour, switches everything off
    g_config.rapid_rate = c.rapid_rate; g_config.gallop_rate = c.gallop_rate;
    g_config.cross_size = c.cross_size; g_config.accent = c.accent;
    for (int i = 0; i < finder::SLOTS; i++) finder::set_frozen(i, false);
}

#define TOGGLE(n, f)         {n, Type::Toggle, &g_config.f, 0, 1, nullptr, ""}
#define INT(n, f, lo, hi, u) {n, Type::Int, &g_config.f, lo, hi, nullptr, u}
#define ACTION(n, fn)        {n, Type::Action, nullptr, 0, 0, fn, ""}
#define PICK(n, p)           {n, Type::Pick, &p, 0, 0, nullptr, ""}
#define SLOT(i)              {"", Type::Slot, nullptr, i, 0, nullptr, ""}

static const Row FINDER[] = {
    {"What to look for", Type::What, nullptr, 0, 0, nullptr, ""},
    {"Amount right now", Type::Digits, &s_now, 0, 0, nullptr, ""},
    ACTION("Search", do_search),
    ACTION("It went up", do_up),
    ACTION("It went down", do_down),
    ACTION("It stayed the same", do_same),
    {"New amount", Type::Digits, &s_new, 0, 0, nullptr, ""},
    ACTION("Set once", do_set),
    ACTION("Set and freeze", do_freeze),
    ACTION("Start over", do_restart),
};
static const Row RECOVER[] = {
    PICK("Money", s_cash),
    ACTION("Add money", do_add),
    ACTION("Take money away", do_take),
    PICK("XP for", s_who),
    PICK("XP amount", s_xp),
    ACTION("Add XP", do_xp),
    PICK("Collectables", s_set),
    ACTION("Give collectables", do_items),
};
static const Row VALUES[] = {SLOT(0), SLOT(1), SLOT(2), SLOT(3), SLOT(4), SLOT(5), ACTION("Forget all", do_clear)};
static const Row CONTROLS[] = {
    TOGGLE("Rapid fire (hold R2)", rapid),
    INT("Shots per second", rapid_rate, 1, 15, ""),
    TOGGLE("Run and gallop (hold X)", gallop),
    INT("Taps per second", gallop_rate, 1, 10, ""),
    TOGGLE("Auto walk", walk),
    TOGGLE("Anti AFK", anti_afk),
};
static const Row SCREEN[] = {
    TOGGLE("Crosshair", crosshair),
    INT("Crosshair size", cross_size, 1, 12, ""),
    TOGGLE("Frame rate", fps),
    TOGGLE("List of active features", list),
    {"Menu color", Type::Color, &g_config.accent, 0, 3, nullptr, ""},
    ACTION("Everything off", do_off),
};
static const Row EXPORT[] = {ACTION("Export the game program", dump::request)};
struct Tab { const char *name; const Row *rows; int count; bool locked; };
#define N(a) (int)(sizeof(a) / sizeof(Row))
static const Tab TABS[] = {{"Finder", FINDER, N(FINDER), true}, {"Recover", RECOVER, N(RECOVER), true}, {"Values", VALUES, N(VALUES), true},
                           {"Control", CONTROLS, N(CONTROLS), true}, {"Screen", SCREEN, N(SCREEN), true},
                           {"Export", EXPORT, N(EXPORT), false}, {"Status", nullptr, 0, false}};
static constexpr int TAB_COUNT = 7;

static bool usable(const Tab &t) { return !t.locked || g_allowed.load(); }

static void format(const Row &r, char *out, size_t size) {
    switch (r.type) {
    case Type::Toggle: snprintf(out, size, "%s", *(bool *)r.value ? "ON" : "OFF"); break;
    case Type::Int:    snprintf(out, size, "%d%s", *(int *)r.value, r.unit); break;
    case Type::What:   snprintf(out, size, "%s", WHATS[(int)s_what]); break;
    case Type::Pick:   snprintf(out, size, "%s", picked(*(Pick *)r.value)); break;
    case Type::Digits: entry_text(*(Entry *)r.value, out, size); break;
    case Type::Color:  snprintf(out, size, "%d", *(int *)r.value + 1); break;
    case Type::Slot: {
        const auto s = finder::slot(r.lo);
        snprintf(out, size, "%s", !s.used ? "-" : s.frozen ? "FROZEN" : "OFF");
        break;
    }
    default: snprintf(out, size, "X"); break;
    }
}
static void label(const Row &r, char *out, size_t size) {
    if (r.type != Type::Slot) { snprintf(out, size, "%s", r.name); return; }
    const auto s = finder::slot(r.lo);
    if (!s.used) snprintf(out, size, "%d. empty", r.lo + 1);
    else if (s.what == What::Money) snprintf(out, size, "%d. Money $%d.%02d", r.lo + 1, s.value / 100, s.value % 100);
    else snprintf(out, size, "%d. %s %d", r.lo + 1, WHATS[(int)s.what], s.value);
}

static void finder_text(char *out, size_t size) {
    const int n = finder::hits();
    switch (finder::state()) {
    case finder::State::Busy:     snprintf(out, size, "Searching... %d MB, %d places", finder::scanned_mb(), n); break;
    case finder::State::TooMany:  snprintf(out, size, "Too common. Change the amount in the game first."); break;
    case finder::State::NotFound: snprintf(out, size, "Nothing left. Start over, or try another type."); break;
    case finder::State::Set:      snprintf(out, size, "Done. See the Values tab."); break;
    case finder::State::Failed:   snprintf(out, size, "Not written: narrow down again (or slots full)."); break;
    case finder::State::Ready:
        if (n <= finder::MAX_PLACES) snprintf(out, size, "%d place%s. Pick the new amount and set it.", n, n == 1 ? "" : "s");
        else snprintf(out, size, "%d places. Change it in the game, search again.", n);
        break;
    default: snprintf(out, size, "Enter the amount you see and press Search."); break;
    }
}
static void export_text(char *out, size_t size) {
    switch (dump::state()) {
    case dump::State::Running: snprintf(out, size, "Writing %d of %d MB...", dump::done_mb(), dump::total_mb()); break;
    case dump::State::Done:    snprintf(out, size, "Finished: %d parts and info.txt", dump::parts()); break;
    case dump::State::Failed:  snprintf(out, size, "Failed at %d of %d MB. Is the disk full?", dump::done_mb(), dump::total_mb()); break;
    default:                   snprintf(out, size, "Not started"); break;
    }
}

static void change(const Row &r, int dir) {
    switch (r.type) {
    case Type::Toggle: *(bool *)r.value = !*(bool *)r.value; break;
    case Type::Int: {
        const int v = *(int *)r.value + dir;
        *(int *)r.value = v < r.lo ? r.lo : v > r.hi ? r.hi : v;
        break;
    }
    case Type::What:   s_what = (What)(((int)s_what + dir + (int)What::Count) % (int)What::Count); break;
    case Type::Pick:   { Pick &p = *(Pick *)r.value; p.at = (p.at + dir + p.count) % p.count; break; }
    case Type::Digits: { Entry &e = *(Entry *)r.value; e.at = (e.at + dir + DIGITS) % DIGITS; break; }
    case Type::Color:  *(int *)r.value = (*(int *)r.value + dir + r.hi + 1) % (r.hi + 1); break;
    case Type::Slot:   finder::set_frozen(r.lo, !finder::slot(r.lo).frozen); break;
    default: break;
    }
}
static void digit(Entry &e, int dir) { char &c = e.d[e.at]; c = (char)('0' + (c - '0' + dir + 10) % 10); }

void input(uint32_t pressed, uint32_t held, uint64_t now) {
    static uint64_t repeat_at;
    const uint32_t dpad = ORBIS_PAD_BUTTON_UP | ORBIS_PAD_BUTTON_DOWN | ORBIS_PAD_BUTTON_LEFT | ORBIS_PAD_BUTTON_RIGHT;
    if (pressed & dpad) repeat_at = now + 400000;
    else if ((held & dpad) && now >= repeat_at) {
        pressed |= held & dpad;
        repeat_at = now + 90000;
    }
    if (!pressed) return;

    const Tab &t = TABS[s_tab];
    if (pressed & ORBIS_PAD_BUTTON_CIRCLE) {
        g_menu_open.store(false);
    } else if (pressed & (ORBIS_PAD_BUTTON_L1 | ORBIS_PAD_BUTTON_R1)) {
        s_tab = (s_tab + (pressed & ORBIS_PAD_BUTTON_R1 ? 1 : TAB_COUNT - 1)) % TAB_COUNT;
        s_row = 0;
    } else if (t.count) {
        const Row &r = t.rows[s_row];
        if (pressed & ORBIS_PAD_BUTTON_UP)         s_row = (s_row + t.count - 1) % t.count;
        else if (pressed & ORBIS_PAD_BUTTON_DOWN)  s_row = (s_row + 1) % t.count;
        else if (!usable(t))                       ;
        else if (pressed & ORBIS_PAD_BUTTON_LEFT)  change(r, -1);
        else if (pressed & ORBIS_PAD_BUTTON_RIGHT) change(r, 1);
        else if (r.type == Type::Digits) {
            if (pressed & ORBIS_PAD_BUTTON_CROSS)  digit(*(Entry *)r.value, 1);
            if (pressed & ORBIS_PAD_BUTTON_SQUARE) digit(*(Entry *)r.value, -1);
        }
        else if (pressed & ORBIS_PAD_BUTTON_CROSS) { if (r.action) r.action(); else change(r, 1); }
        else if ((pressed & ORBIS_PAD_BUTTON_SQUARE) && r.type == Type::Slot) finder::remove(r.lo);
    }
    revision++;
}

void row_text(char *out, size_t size) {
    const Tab &t = TABS[s_tab];
    char v[32], l[48], info[64] = "";
    if (!t.count) {
        snprintf(out, size, "Kyas RDR [%s]\nPSN: %s\nOverlay: %s", t.name, guard::text(), plat_overlay_status());
        return;
    }
    const Row &r = t.rows[s_row];
    format(r, v, sizeof(v));
    label(r, l, sizeof(l));
    if (s_tab == TAB_FINDER) finder_text(info, sizeof(info));
    if (s_tab == TAB_RECOVER) recover::text(info, sizeof(info));
    if (s_tab == TAB_EXPORT) export_text(info, sizeof(info));
    char at[16] = "";
    if (r.type == Type::Digits) snprintf(at, sizeof(at), "  digit %d", ((Entry *)r.value)->at + 1);
    snprintf(out, size, "Kyas RDR [%s]\n%s: %s%s\n%s", t.name, l, usable(t) ? v : "LOCKED", at, usable(t) ? info : guard::text());
}

// ---- Drawing ---------------------------------------------------------------

static constexpr uint32_t BG = 0xFF14131A, ROW = 0xFF25232E, HEAD = 0xFF0C0B10, TEXT = 0xFFF2F0F7, DIM = 0xFF8F8A99;
static constexpr uint32_t GREEN = 0xFF4CE070, RED = 0xFFF05050;
static constexpr uint32_t ACCENTS[4] = {0xFFE0483C, 0xFF35C98A, 0xFF6B8FFF, 0xFFF0A030};

static void right_text(const canvas_t *c, int right, int y, const char *s, uint32_t col) {
    draw_text(c, right - (int)strlen(s) * char_w(c), y, s, col);
}

static void draw_status(const canvas_t *c, int x, int y) {
    const int line = 14 * c->scale;
    char b[96], id[17], version[7];
    plat_title(id, version);
    auto put = [&](uint32_t col) { draw_text(c, x, y, b, col); y += line; };
    const bool ok = g_allowed.load();
    snprintf(b, sizeof(b), "Game:       %s %s", id[0] ? id : "unknown", version);                put(TEXT);
    snprintf(b, sizeof(b), "Story mode: %s", ok ? "ready" : "LOCKED");                           put(ok ? GREEN : RED);
    snprintf(b, sizeof(b), "PSN:        %.40s", guard::text());                                  put(ok ? TEXT : RED);
    snprintf(b, sizeof(b), "Controller: %s", plat_pad_hooked() ? "connected" : "not found");     put(plat_pad_hooked() ? GREEN : RED);
    snprintf(b, sizeof(b), "Drawing:    %.40s", plat_overlay_status());                          put(TEXT);
    char t[64];
    recover::text(t, sizeof(t));
    snprintf(b, sizeof(b), "Recover:    %.60s", t);                                              put(recover::ready() ? GREEN : TEXT);
    y += 6 * c->scale;
    snprintf(b, sizeof(b), "Problems? Send " RDR_DIR "rdr_status.txt");                          put(DIM);
}

static void draw_digits(const canvas_t *c, const Entry &e, int right, int y, uint32_t col, uint32_t accent) {
    char v[32];
    entry_text(e, v, sizeof(v));
    const int x = right - (int)strlen(v) * char_w(c);
    const int at = s_what == What::Money ? e.at + 1 + (e.at >= 6) : e.at;       // "$" in front, "." after six digits
    draw_text(c, x, y, v, col);
    draw_fill(c, x + at * char_w(c), y + 8 * c->scale, 5 * c->scale, c->scale, accent);
}

void draw(const canvas_t *c) {
    const int s = c->scale, w = 342 * s, h = 224 * s, x = (c->width - w) / 2, y = (c->height - h) / 2;
    const uint32_t accent = ACCENTS[g_config.accent & 3];
    const int tab = s_tab, row = s_row;
    const Tab &t = TABS[tab];
    const bool open = usable(t);
    char info[64] = "";

    draw_fill(c, x, y, w, 18 * s, HEAD);
    draw_text(c, x + 6 * s, y + 6 * s, "KYAS RDR", accent);
    right_text(c, x + w - 6 * s, y + 6 * s, "Story mode  v" RDR_VERSION, DIM);
    const int tw = w / TAB_COUNT;
    for (int i = 0; i < TAB_COUNT; i++) {
        draw_fill(c, x + i * tw, y + 18 * s, tw, 15 * s, i == tab ? accent : ROW);
        draw_text(c, x + i * tw + 3 * s, y + 22 * s, TABS[i].name, i == tab ? HEAD : TEXT);
    }
    draw_fill(c, x, y + 33 * s, w, h - 33 * s, BG);

    int ry = y + 38 * s;
    if (!t.count) draw_status(c, x + 9 * s, ry + 4 * s);
    for (int i = 0; i < t.count; i++, ry += 15 * s) {
        const Row &r = t.rows[i];
        char v[32], l[48];
        format(r, v, sizeof(v));
        label(r, l, sizeof(l));
        draw_fill(c, x + 4 * s, ry, w - 8 * s, 13 * s, ROW);
        if (r.type == Type::Int)
            draw_fill(c, x + 4 * s, ry + 11 * s, (w - 8 * s) * (*(int *)r.value - r.lo) / (r.hi - r.lo), 2 * s, open ? accent : DIM);
        draw_text(c, x + 9 * s, ry + 3 * s, l, open ? TEXT : DIM);
        const bool on = r.type == Type::Toggle ? *(bool *)r.value : r.type == Type::Slot && finder::slot(r.lo).frozen;
        const uint32_t col = !open || r.type == Type::Action ? DIM
                           : r.type == Type::Toggle || r.type == Type::Slot ? (on ? GREEN : DIM) : TEXT;
        if (open && r.type == Type::Digits) draw_digits(c, *(Entry *)r.value, x + w - 9 * s, ry + 3 * s, col, accent);
        else right_text(c, x + w - 9 * s, ry + 3 * s, open ? v : "LOCKED", col);
        if (i == row) draw_frame(c, x + 4 * s, ry, w - 8 * s, 13 * s, accent);
    }
    if (!open) {
        draw_text(c, x + 9 * s, ry + 4 * s, guard::text(), RED);
    } else if (tab <= TAB_RECOVER) {
        if (tab == TAB_RECOVER) recover::text(info, sizeof(info));
        else finder_text(info, sizeof(info));
        draw_text(c, x + 9 * s, ry + 4 * s, info, accent);
    } else if (tab == TAB_EXPORT) {
        export_text(info, sizeof(info));
        draw_text(c, x + 9 * s, ry + 4 * s, info, accent);
        draw_text(c, x + 9 * s, ry + 22 * s, "Writes the program into " RDR_DUMP, DIM);
        draw_text(c, x + 9 * s, ry + 34 * s, "It is needed to find god mode, weapons and more.", DIM);
    }
    const bool digits = t.count && t.rows[row].type == Type::Digits;
    draw_text(c, x + 6 * s, y + h - 11 * s, digits ? "Left/right: digit  X: +1  Square: -1  O: close"
                                          : tab == TAB_VALUES ? "X: freeze on/off  Square: forget  O: close"
                                                     : "D-pad: change  X: select  L1/R1: tab  O: close", DIM);
}

void draw_screen(const canvas_t *c) {
    const uint32_t accent = ACCENTS[g_config.accent & 3];
    const int s = c->scale;
    if (g_config.crosshair && !g_menu_open.load()) {
        const int l = g_config.cross_size * s, cx = c->width / 2, cy = c->height / 2;
        draw_fill(c, cx - l, cy, 2 * l + s, s, accent);
        draw_fill(c, cx, cy - l, s, 2 * l + s, accent);
    }
    int y = 8 * s;
    auto put = [&](const char *text, uint32_t col) {
        draw_fill(c, 8 * s, y, (int)strlen(text) * char_w(c) + 6 * s, 12 * s, HEAD);
        draw_text(c, 11 * s, y + 3 * s, text, col);
        y += 13 * s;
    };
    static uint64_t since;
    static int frames, shown;
    const uint64_t now = plat_now_us();
    frames++;
    if (now - since >= 1000000) {
        shown = since && now - since < 2000000 ? (int)((uint64_t)frames * 1000000 / (now - since)) : 0;
        since = now;
        frames = 0;
    }
    if (g_config.fps) {
        char b[16];
        snprintf(b, sizeof(b), "%d FPS", shown);
        put(b, TEXT);
    }
    if (g_config.list) {
        for (int i = 0; i < finder::SLOTS; i++) {
            char l[48];
            if (finder::slot(i).frozen) { label(VALUES[i], l, sizeof(l)); put(l + 3, GREEN); }
        }
        for (const Row &r : CONTROLS)
            if (r.type == Type::Toggle && *(bool *)r.value) put(r.name, accent);
    }
}

} // namespace rdr::menu

extern "C" int kyas_draw_wanted(void) {
    using namespace rdr;
    return g_menu_open.load() || (g_allowed.load() && (g_config.crosshair || g_config.fps || g_config.list));
}
extern "C" void kyas_draw(const canvas_t *c) {
    using namespace rdr;
    if (g_allowed.load()) menu::draw_screen(c);
    if (g_menu_open.load()) menu::draw(c);
}
