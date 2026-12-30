// A small fake game in memory: money, ammo and a decimal value the plugin has to find by itself.
#include "rdr.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <sys/mman.h>
#include <vector>
#include <orbis/Pad.h>

namespace rdr {
Config g_config{};
std::atomic<bool> g_running{true}, g_menu_open{false}, g_allowed{true};
static bool signed_in;
namespace guard { void tick(uint64_t) { if (signed_in) g_allowed.store(false); } const char *text() { return "guard"; } int raw() { return 1; } }
}
using namespace rdr;

static int fails;
#define CHECK(x) do { if (!(x)) { printf("FAILED line %d: %s\n", __LINE__, #x); fails++; } } while (0)

static constexpr size_t HEAP = 48u << 20, HOLE = 16u << 20;
static uint8_t *heap;
static bool unmapped;                                  // the game released the second half
static uint64_t clock_us = 1000000;
static std::map<std::string, std::vector<uint8_t>> files;
static std::vector<uint8_t> code;

extern "C" {
extern char __executable_start, _end;
static bool in_exe(uint64_t a, size_t n) { return a >= (uint64_t)&__executable_start && a + n <= (uint64_t)&_end; }
static bool ok(uint64_t a, size_t n) {
    if (in_exe(a, n)) return true;                     // the fake game program with its function table
    const uint64_t b = (uint64_t)heap;
    if (a < b || a + n > b + HEAP) return false;
    if (unmapped && a + n > b + 32u * (1 << 20)) return false;
    return a + n <= b + HOLE || a >= b + HOLE + 0x4000; // one unmapped page in the middle
}
int mem_read(uint64_t a, void *o, size_t n) { if (!ok(a, n)) return 0; memcpy(o, (void *)a, n); return 1; }
int mem_write32(uint64_t a, uint32_t v) { if ((a & 3) || !ok(a, 4)) return 0; memcpy((void *)a, &v, 4); return 1; }
void mem_cache_reset(void) {}
int mem_read_live(uint64_t a, void *o, size_t n) { return mem_read(a, o, n); }
int mem_swap64(uint64_t a, uint64_t was, uint64_t v) { if (*(uint64_t *)a != was) return 0; *(uint64_t *)a = v; return 1; }
uint64_t plat_game_base(void) { return (uint64_t)&__executable_start; }
void mem_module(uint64_t *b, uint64_t *n) { *b = plat_game_base(); *n = (uint64_t)&_end - *b; }
void mem_self(uint64_t *lo, uint64_t *hi) { *lo = (uint64_t)heap + (40u << 20); *hi = *lo + (1 << 20); }
int mem_next_heap(uint64_t from, mem_region_t *r) {
    const uint64_t b = (uint64_t)heap, lo[2] = {b, b + HOLE + 0x4000}, hi[2] = {b + HOLE, b + HEAP};
    for (int i = 0; i < 2; i++) if (from < hi[i]) { const uint64_t a = from > lo[i] ? from : lo[i]; *r = {a, hi[i] - a}; return 1; }
    return 0;
}
int mem_segments(mem_region_t *o, int) { o[0] = {(uint64_t)code.data(), 30000000}; o[1] = {(uint64_t)code.data() + 30000000, code.size() - 30000000}; return 2; }
int mem_read_code(uint64_t a, void *o, size_t n) { memcpy(o, (void *)a, n); return 1; }
uint64_t plat_now_us(void) { return clock_us; }
void plat_notify(const char *) {}
void plat_title(char id[17], char v[7]) { strcpy(id, "CUSA08519"); strcpy(v, "01.00"); }
int plat_pad_hooked(void) { return 1; }
const char *plat_overlay_status(void) { return "active"; }
int plat_write_file(const char *p, const void *d, size_t n, int app) {
    auto &f = files[p];
    if (!app) f.clear();
    f.insert(f.end(), (const uint8_t *)d, (const uint8_t *)d + n);
    return 1;
}
long plat_read_file(const char *p, void *d, size_t n) {
    if (!files.count(p)) return -1;
    auto &f = files[p];
    const size_t k = f.size() < n ? f.size() : n;
    memcpy(d, f.data(), k);
    return (long)k;
}
void kyas_pad_filter(void *, int);
int kyas_draw_wanted(void);
void kyas_draw(const canvas_t *);
}

static int  &at(size_t off)  { return *(int *)(heap + off); }
static float &atf(size_t off) { return *(float *)(heap + off); }
static void run(finder::Cmd c, finder::What w, int v) { finder::request(c, w, v); finder::tick(clock_us); }
static OrbisPadData pad(uint32_t buttons, uint8_t ly = 128) {
    OrbisPadData d{};
    d.connected = 1; d.buttons = buttons; d.timestamp = clock_us;
    d.leftStick = {128, ly}; d.rightStick = {128, 128};
    d.analogButtons.r2 = buttons & ORBIS_PAD_BUTTON_R2 ? 255 : 0;
    kyas_pad_filter(&d, 1);
    return d;
}
static void press(uint32_t b) { clock_us += 20000; pad(b); clock_us += 20000; pad(0); }
static void shot(const char *name) {
    std::vector<uint32_t> px(1280 * 720, 0xFF605040);
    canvas_t c{}; c.base = (uint8_t *)px.data(); c.width = 1280; c.height = 720; c.pitch = 1280; c.bgr = 1; c.scale = 2;
    kyas_draw(&c);
    FILE *f = fopen(name, "wb"); fprintf(f, "P6 1280 720 255\n");
    for (uint32_t p : px) { fputc(p >> 16 & 255, f); fputc(p >> 8 & 255, f); fputc(p & 255, f); }
    fclose(f);
}

// The game's script functions, reached only through the function table.
namespace game {
struct Ctx { uint64_t *ret; uint32_t argc, p0; uint64_t *arg; uint32_t vec, p1; uint8_t rest[0xC0]; };
using Fn = void (*)(Ctx *);
struct Node { uint64_t next; Fn fn[7]; uint32_t count, pad; uint64_t hash[7]; };
static uint64_t table[256];
alignas(16) static Node nodes[64];
static int node_count;
static int online, cash = 12345, ped = 77, inventory = 1, waits, points[3] = {120, 340, 55}, refuse_money, found_calls;
static std::map<uint32_t, int> satchel, found;
static std::map<uint32_t, uint32_t> slot_used;
static void *const OWNER = &satchel;
static uint32_t jh(std::string s) { uint32_t h = 0; for (char c : s) { h += (uint8_t)tolower(c); h += h << 10; h ^= h >> 6; } h += h << 3; h ^= h >> 11; return h + (h << 15); }
static const char *codes[] = {"ACT", "PAM", "AML", "ART", "GRL", "GUN", "HOR", "INV", "LND", "PLT", "SPT", "VEH"};
static uint32_t card(int i) { return jh(std::string("DOCUMENT_CIG_CARD_") + codes[i / 12] + "_" + std::to_string(i % 12 + 1)); }
static void add(uint64_t h, Fn f) {
    Node *n = (Node *)table[h & 255];
    if (!n || n->count == 7) { Node *m = &nodes[node_count++]; m->next = (uint64_t)n; table[h & 255] = (uint64_t)m; n = m; }
    n->fn[n->count] = f; n->hash[n->count++] = h;
}
static Fn lookup(uint64_t h) {
    for (Node *n = (Node *)table[h & 255]; n; n = (Node *)n->next) for (uint32_t i = 0; i < n->count; i++) if (n->hash[i] == h) return n->fn[i];
    return nullptr;
}
#define F(name, n) static void name(Ctx *c) { CHECK(c->argc == n && c->vec == 0); uint64_t *a = c->arg; (void)a; auto r = [&](int v) { *c->ret = (uint32_t)v; }; (void)r;
F(wait, 1) waits++; }
F(threads, 1) r(1); }
F(pedtype, 1) r(0); }
F(is_online, 0) r(online); }
F(player, 0) r(ped); }
F(cash_get, 0) r(cash); }
F(cash_add, 2) CHECK(a[1] == jh("ADD_REASON_DEFAULT")); if (!refuse_money) cash += (int)a[0]; r(1); }
F(cash_take, 1) cash -= (int)a[0]; r(1); }
F(p_get, 2) CHECK((int)a[0] == ped); r(points[a[1]]); }
F(p_max, 2) r(1100); }
F(p_set, 3) points[a[1]] = (int)a[2]; }
F(inv, 1) r(inventory); }
F(backup, 0) r(0); }
F(guid, 5) CHECK(a[0] == 1 && a[2] == jh("CHARACTER") && a[3] == jh("SLOTID_NONE")); *(uint64_t *)a[4] = (uint64_t)OWNER; r(1); }
F(valid, 1) r(*(uint64_t *)a[0] == (uint64_t)OWNER); }
F(key, 2) r(a[0] != jh("PROVISION_TRINKET_CAT_EYE")); }
static bool upgrade(uint32_t i) { return i == jh("PROVISION_TALISMAN_BEAR_CLAW"); }
F(fits, 2) r(a[1] == (upgrade((uint32_t)a[0]) ? jh("SLOTID_UPGRADE") : jh("SLOTID_SATCHEL"))); }
F(defslot, 2) r(0); }
F(give, 7) CHECK(a[0] == 1 && *(uint64_t *)a[2] == (uint64_t)OWNER && a[5] == 1); satchel[(uint32_t)a[3]]++; slot_used[(uint32_t)a[3]] = (uint32_t)a[4]; r(1); }
F(count, 3) auto i = satchel.find((uint32_t)a[1]); r(i == satchel.end() ? 0 : i->second); }
F(card_at, 3) CHECK(a[1] == jh("CIGARETTE_CARDS")); r(5000 + (int)a[0]); }
F(card_item, 1) r((int)card((int)a[0] - 5000)); }
F(card_found, 1) r(found[(uint32_t)a[0]]); }
F(card_mailed, 1) r(a[0] == 5000 + 13); }               // second card of the second set was mailed earlier
F(card_add, 2) found[(uint32_t)a[0]] += (int)a[1]; found_calls++; }
#undef F
static void fill() {
    add(0x8E34C953364A76DDull, threads); add(0xEC9A1261BF0CE510ull, pedtype);
    for (uint64_t h : {0x10FAB35428CCC9D7ull, 0x9DE624D2FC4B603Full, 0xCA97246103B63917ull}) add(h, is_online);
    add(0x096275889B8E0EE0ull, player); add(0x0C02DABFA3B98176ull, cash_get); add(0xBC3422DC91667621ull, cash_add); add(0x466BC8769CF26A7Aull, cash_take);
    add(0x219DA04BAA9CB065ull, p_get); add(0x223BF310F854871Cull, p_max); add(0x09A59688C26D88DFull, p_set); add(0x13D234A2A3F66E63ull, inv);
    add(0x7C7E4AB748EA3B07ull, backup); add(0x886DFD3E185C8A89ull, guid); add(0xB881CA836CC4B6D4ull, valid); add(0x6D5D51B188333FD1ull, key);
    add(0x780C5B9AE2819807ull, fits); add(0x6452B1D357D81742ull, defslot); add(0xCB5D11F9508A928Dull, give); add(0xE787F05DFC977BDEull, count);
    add(0x126CBEBBA46693CFull, card_at); add(0xEC3959E9950BF56Bull, card_item); add(0xF83D3DDA4D3C8169ull, card_found);
    add(0x9A03F22AD446EEACull, card_mailed); add(0x3EA62E56F386C997ull, card_add);
}
static uint64_t rva(Fn f) { return (uint64_t)f - plat_game_base(); }
static void breathe() { uint64_t ret = 0, arg = 0; Ctx c{}; c.ret = &ret; c.arg = &arg; c.argc = 1; lookup(0x4EDE34FBADD967A6ull)(&c); }
}

static void test_recover() {
    using recover::Job; using recover::Msg; using namespace game;
    // scripts run, the worker ticks, until the job is over
    auto go = [&](Job j, int x, int y) { recover::request(j, x, y); for (int i = 0; i < 400; i++) { breathe(); recover::tick(clock_us += 1000); } return recover::msg(); };
    recover::g_build = {(uint64_t)table - plat_game_base(), rva(wait), {{0x8E34C953364A76DDull, rva(threads)}, {0xEC9A1261BF0CE510ull, rva(pedtype)}}};
    recover::tick(clock_us += 300000);
    CHECK(recover::msg() == Msg::Starting && !recover::ready());         // table still empty
    add(0x4EDE34FBADD967A6ull, wait);
    recover::tick(clock_us += 300000);
    CHECK(lookup(0x4EDE34FBADD967A6ull) == wait);                        // not hooked before the version is confirmed
    fill();
    recover::tick(clock_us += 300000);
    CHECK(recover::ready() && lookup(0x4EDE34FBADD967A6ull) != wait);
    breathe(); CHECK(waits == 1);                                          // the game's own function still runs

    CHECK(go(Job::AddMoney, 100000, 0) == Msg::MoneyDone && cash == 112345);
    CHECK(go(Job::TakeMoney, 5000000, 0) == Msg::MoneyDone && cash == 0);
    cash = recover::MAX_CASH - 5; CHECK(go(Job::AddMoney, 10000, 0) == Msg::CashFull && cash == recover::MAX_CASH - 5);
    refuse_money = 1; cash = 5; CHECK(go(Job::AddMoney, 10000, 0) == Msg::Refused && cash == 5); refuse_money = 0;
    online = 1; CHECK(go(Job::AddMoney, 10000, 0) == Msg::Online && cash == 5);
    CHECK(go(Job::Xp, 7, 100) == Msg::Online && go(Job::Items, 1, 0) == Msg::Online && satchel.empty()); online = 0;
    g_allowed.store(false); recover::request(Job::AddMoney, 10000, 0); breathe(); CHECK(cash == 5); g_allowed.store(true);

    // XP: the array of the scripts and one that only looks similar
    CHECK(go(Job::Xp, 7, 100) == Msg::XpNotFound && points[0] == 120);
    auto put = [&](size_t off, uint32_t n, float a, float b, float c) {
        uint64_t *v = (uint64_t *)(heap + off); memset(v, 0, 200); v[0] = n; const float f[3] = {a, b, c};
        for (int i = 0; i < 3; i++) memcpy(&v[1 + i], &f[i], 4); };
    const size_t xp = 64 * 1024 - 24, fake = 20u << 20;                  // across the end of a read block
    put(xp, 23, 120.5f, 340.f, 55.f); put(fake, 23, 120.f, 340.f, 57.f); put(fake + 4096, 2, 120.f, 340.f, 55.f);
    CHECK(go(Job::Xp, 5, 100) == Msg::XpDone);
    CHECK(points[0] == 220 && points[1] == 340 && points[2] == 155);
    CHECK(atf(xp + 8) == 220.5f && atf(xp + 16) == 340.f && atf(xp + 24) == 155.f && atf(fake + 8) == 120.f && atf(fake + 4104) == 120.f);
    CHECK(go(Job::Xp, 2, 1000) == Msg::XpDone && points[1] == 1100 && atf(xp + 16) == 1100.f);
    CHECK(go(Job::Xp, 2, 1000) == Msg::XpFull && atf(xp + 16) == 1100.f);
    for (int i = 0; i < 9; i++) put((24u << 20) + i * 4096, 23, 220.f, 1100.f, 155.f);
    CHECK(go(Job::Xp, 1, 100) == Msg::XpUnclear && points[0] == 220);
    memset(heap + (24u << 20), 0, 9 * 4096);
    // the place is reused between the search and the writing
    recover::request(Job::Xp, 1, 100); breathe(); recover::tick(clock_us += 1000); at(xp) = 5; breathe();
    CHECK(recover::msg() == Msg::XpNotFound && points[0] == 220 && atf(xp + 8) == 220.5f);

    // collectables
    satchel[card(2)] = 1;
    CHECK(go(Job::Items, 1, 0) == Msg::ItemsDone);
    for (int i = 0; i < 12; i++) CHECK(satchel[card(i)] == 1);
    CHECK(satchel[jh("DOCUMENT_CIG_CARD_ACT_SET")] == 1 && found_calls == 11 && slot_used[card(0)] == jh("SLOTID_SATCHEL"));
    CHECK(go(Job::Items, 0, 0) == Msg::ItemsDone && found_calls == 11 + 131);
    CHECK(satchel[card(13)] == 0 && satchel[jh("DOCUMENT_CIG_CARD_PAM_SET")] == 0 && satchel[jh("DOCUMENT_CIG_CARD_VEH_SET")] == 1);
    CHECK(satchel[jh("DOCUMENT_CIG_CARD_ACT_SET")] == 1);
    CHECK(go(Job::Items, 13, 0) == Msg::ItemsDone && slot_used[jh("PROVISION_TALISMAN_BEAR_CLAW")] == jh("SLOTID_UPGRADE"));
    CHECK(go(Job::Items, 14, 0) == Msg::ItemsDone);
    char t[128]; recover::text(t, sizeof(t)); CHECK(!strcmp(t, "19 added, 0 already yours, 1 refused."));
    inventory = 5; CHECK(go(Job::Items, 2, 0) == Msg::NoSatchel); inventory = 1;

    // paused game: the job is dropped and does not run later
    recover::request(Job::AddMoney, 10000, 0); recover::tick(clock_us += 9000000); breathe();
    CHECK(recover::msg() == Msg::Paused && cash == 5);
    CHECK(recover::report(t, sizeof(t)) == sizeof(t) - 1);
    recover::disconnect(); CHECK(lookup(0x4EDE34FBADD967A6ull) == wait);
    memset(heap, 0, 1 << 20); satchel.clear();
}

int main() {
    using finder::Cmd; using finder::State; using finder::What;
    heap = (uint8_t *)mmap(nullptr, HEAP, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    mprotect(heap + HOLE, 0x4000, PROT_NONE);          // reading the hole would crash the test
    config::defaults();
    test_recover();

    // money: two real copies, decoys that do not follow, one inside the plugin's own memory
    const size_t real[2] = {5000000, 35000000};
    for (size_t o : real) at(o) = 12345;
    for (int i = 0; i < 500; i++) at(1000 + i * 400) = 12345;
    at(40u * (1 << 20) + 64) = 12345;
    run(Cmd::Search, What::Money, 12345);
    CHECK(finder::state() == State::Ready && finder::hits() == 502);
    run(Cmd::Set, What::Money, 999);                   // too many places: must not write
    CHECK(finder::state() == State::Failed && at(1000) == 12345);
    for (size_t o : real) at(o) = 12000;
    run(Cmd::Search, What::Money, 12000);
    CHECK(finder::hits() == 2);
    run(Cmd::Freeze, What::Money, 5000000);
    CHECK(at(real[0]) == 5000000 && at(real[1]) == 5000000 && at(1000) == 12345 && finder::active());
    at(real[0]) -= 700;
    finder::tick(clock_us);
    CHECK(at(real[0]) == 5000000);
    at(real[1]) = -99;                                 // memory reused by something else: leave it alone
    finder::tick(clock_us);
    CHECK(at(real[1]) == -99 && finder::slot(0).places == 1);
    unmapped = true; finder::tick(clock_us); unmapped = false;
    CHECK(finder::slot(0).places == 1);

    // decimal, found by its direction only after the first search
    run(Cmd::Reset, What::Money, 0);
    CHECK(finder::state() == State::Empty);
    atf(9000000) = 87.6f; atf(9100000) = 87.2f;
    run(Cmd::Search, What::Decimal, 87);
    CHECK(finder::hits() == 2);
    atf(9000000) = 40.f; run(Cmd::Down, What::Decimal, 0);
    CHECK(finder::hits() == 1);
    run(Cmd::Same, What::Decimal, 0); CHECK(finder::hits() == 1);
    atf(9000000) = 50.f; run(Cmd::Up, What::Decimal, 0); CHECK(finder::hits() == 1);
    atf(9000000) = 51.f; run(Cmd::Set, What::Decimal, 100);   // moved since the search: not written
    CHECK(finder::state() == State::Failed && atf(9000000) == 51.f);
    run(Cmd::Same, What::Decimal, 0); CHECK(finder::state() == State::NotFound);

    // the end of a region and too common values
    at(HOLE - 4) = 77777; at(HEAP - 4) = 77777; at(HOLE + 0x4000) = 77777;
    run(Cmd::Reset, What::Ammo, 0); run(Cmd::Search, What::Ammo, 77777);
    CHECK(finder::hits() == 3);
    run(Cmd::Reset, What::Ammo, 0); run(Cmd::Search, What::Ammo, 0);
    CHECK(finder::state() == State::TooMany && finder::hits() == 0);

    // signing in during a search stops it and nothing is written afterwards
    signed_in = true; run(Cmd::Reset, What::Ammo, 0); run(Cmd::Search, What::Ammo, 77777);
    CHECK(!g_allowed.load() && finder::hits() == 0);
    at(real[0]) = 100; finder::tick(clock_us);
    CHECK(at(real[0]) == 100);
    finder::drop_all();
    signed_in = false; g_allowed.store(true); finder::tick(clock_us);
    CHECK(at(real[0]) == 100 && !finder::slot(0).used);

    // controller
    g_config.rapid = g_config.gallop = true;
    int edges = 0; bool prev = false;
    for (int i = 0; i < 1000; i++) { clock_us += 4000; const bool d = pad(ORBIS_PAD_BUTTON_R2).buttons & ORBIS_PAD_BUTTON_R2; edges += d && !prev; prev = d; }
    CHECK(edges >= 31 && edges <= 33);                 // 8 per second for 4 s
    g_allowed.store(false);
    for (int i = 0; i < 100; i++) { clock_us += 4000; CHECK(pad(ORBIS_PAD_BUTTON_R2).buttons & ORBIS_PAD_BUTTON_R2); }
    g_config.walk = true; CHECK(pad(0).leftStick.y == 128);
    CHECK(!kyas_draw_wanted()); g_config.crosshair = true; CHECK(!kyas_draw_wanted());
    g_allowed.store(true);
    CHECK(pad(0).leftStick.y == 0 && kyas_draw_wanted());
    g_config.walk = false;

    // the whole way through the menu: 123.45 dollars to 99999.00
    at(real[0]) = at(real[1]) = 0; for (int i = 0; i < 500; i++) at(1000 + i * 400) = 0;
    at(real[0]) = 12345;
    press(ORBIS_PAD_BUTTON_L3 | ORBIS_PAD_BUTTON_R3);
    CHECK(g_menu_open.load() && pad(ORBIS_PAD_BUTTON_R2).buttons == 0);
    pad(0);
    auto type = [&](int v) {                           // cursor starts on the last digit
        for (int i = 0; i < 8; i++, v /= 10) {
            for (int k = 0; k < v % 10; k++) press(ORBIS_PAD_BUTTON_CROSS);
            press(ORBIS_PAD_BUTTON_LEFT);
        }
    };
    press(ORBIS_PAD_BUTTON_DOWN); type(12345); shot("build/finder.ppm");
    press(ORBIS_PAD_BUTTON_DOWN); press(ORBIS_PAD_BUTTON_CROSS); finder::tick(clock_us);
    CHECK(finder::hits() == 1);
    for (int i = 0; i < 4; i++) press(ORBIS_PAD_BUTTON_DOWN);
    type(9999900); shot("build/finder2.ppm");
    press(ORBIS_PAD_BUTTON_DOWN); press(ORBIS_PAD_BUTTON_DOWN); press(ORBIS_PAD_BUTTON_CROSS); finder::tick(clock_us);
    CHECK(at(real[0]) == 9999900 && finder::slot(0).frozen);
    g_config.fps = g_config.list = true;
    const char *names[] = {"recover", "values", "control", "screen", "export", "status"};
    char text[256];
    for (const char *n : names) {
        press(ORBIS_PAD_BUTTON_R1);
        shot((std::string("build/") + n + ".ppm").c_str());
        menu::row_text(text, sizeof(text));
        CHECK(strlen(text) > 10);
    }
    press(ORBIS_PAD_BUTTON_R1); g_allowed.store(false); shot("build/locked.ppm"); g_allowed.store(true);
    press(ORBIS_PAD_BUTTON_R1);
    // recovery through the menu: second amount, then the job button
    for (int i = 0; i < 2; i++) press(ORBIS_PAD_BUTTON_RIGHT);
    shot("build/recover.ppm"); menu::row_text(text, sizeof(text)); CHECK(strstr(text, "$10,000") != nullptr);
    press(ORBIS_PAD_BUTTON_DOWN); press(ORBIS_PAD_BUTTON_CROSS);
    CHECK(recover::msg() == recover::Msg::Working);
    press(ORBIS_PAD_BUTTON_R1); press(ORBIS_PAD_BUTTON_SQUARE); finder::tick(clock_us);
    CHECK(!finder::slot(0).used);
    press(ORBIS_PAD_BUTTON_CIRCLE); CHECK(!g_menu_open.load());

    // settings
    g_config.rapid_rate = 15; g_config.walk = true; CHECK(config::save());
    config::defaults(); config::load(); CHECK(g_config.rapid_rate == 15 && !g_config.walk);
    files[RDR_DIR "rdr_cfg.bin"][0] ^= 1; config::load(); CHECK(g_config.rapid_rate == 8);

    // export: the parts put together are the program again
    code.resize(61000003); for (size_t i = 0; i < code.size(); i++) code[i] = (uint8_t)(i * 2654435761u >> 24);
    dump::request(); dump::tick();
    CHECK(dump::state() == dump::State::Done && dump::parts() == 3);
    std::vector<uint8_t> all;
    for (int i = 0; i < 3; i++) { char p[64]; snprintf(p, sizeof(p), RDR_DUMP "part_%02d.bin", i); all.insert(all.end(), files[p].begin(), files[p].end()); }
    CHECK(all == code && files.count(RDR_DUMP "info.txt"));

    puts(fails ? "FAILED" : "all checks passed");
    return fails != 0;
}
