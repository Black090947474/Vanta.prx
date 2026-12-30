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
static bool ok(uint64_t a, size_t n) {
    const uint64_t b = (uint64_t)heap;
    if (a < b || a + n > b + HEAP) return false;
    if (unmapped && a + n > b + 32u * (1 << 20)) return false;
    return a + n <= b + HOLE || a >= b + HOLE + 0x4000; // one unmapped page in the middle
}
int mem_read(uint64_t a, void *o, size_t n) { if (!ok(a, n)) return 0; memcpy(o, (void *)a, n); return 1; }
int mem_write32(uint64_t a, uint32_t v) { if ((a & 3) || !ok(a, 4)) return 0; memcpy((void *)a, &v, 4); return 1; }
void mem_cache_reset(void) {}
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

int main() {
    using finder::Cmd; using finder::State; using finder::What;
    heap = (uint8_t *)mmap(nullptr, HEAP, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    mprotect(heap + HOLE, 0x4000, PROT_NONE);          // reading the hole would crash the test
    config::defaults();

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
    // recovery: XP, with a second place that does not follow, then the 1000 preset
    press(ORBIS_PAD_BUTTON_RIGHT);
    at(7000000) = at(7100000) = 12345;
    for (int i = 0; i < 7; i++) press(ORBIS_PAD_BUTTON_DOWN);
    press(ORBIS_PAD_BUTTON_CROSS); finder::tick(clock_us);                         // start over
    for (int i = 0; i < 3; i++) press(ORBIS_PAD_BUTTON_DOWN);
    press(ORBIS_PAD_BUTTON_CROSS); finder::tick(clock_us);
    CHECK(finder::hits() == 2);
    at(7000000) = 12400;
    press(ORBIS_PAD_BUTTON_DOWN); press(ORBIS_PAD_BUTTON_CROSS); finder::tick(clock_us);
    CHECK(finder::hits() == 1);
    press(ORBIS_PAD_BUTTON_DOWN); press(ORBIS_PAD_BUTTON_DOWN); press(ORBIS_PAD_BUTTON_RIGHT); shot("build/recover_xp.ppm");
    press(ORBIS_PAD_BUTTON_UP); press(ORBIS_PAD_BUTTON_UP); press(ORBIS_PAD_BUTTON_UP); press(ORBIS_PAD_BUTTON_UP); press(ORBIS_PAD_BUTTON_UP);
    press(ORBIS_PAD_BUTTON_LEFT);                                                 // XP was found, money must not be written there
    for (int i = 0; i < 6; i++) press(ORBIS_PAD_BUTTON_DOWN);
    press(ORBIS_PAD_BUTTON_CROSS); finder::tick(clock_us);
    CHECK(finder::state() == State::Failed && at(7000000) == 12400);
    for (int i = 0; i < 6; i++) press(ORBIS_PAD_BUTTON_UP);
    press(ORBIS_PAD_BUTTON_RIGHT);
    for (int i = 0; i < 6; i++) press(ORBIS_PAD_BUTTON_DOWN);
    press(ORBIS_PAD_BUTTON_CROSS); finder::tick(clock_us);
    CHECK(at(7000000) == 1000 && at(7100000) == 12345 && !finder::slot(1).frozen);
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
