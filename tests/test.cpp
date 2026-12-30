// Builds a small fake game in memory and lets the plugin find everything in it.
#include "mc.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <sys/mman.h>
#include <vector>
#include <orbis/Pad.h>

namespace mc { Config g_config{}; std::atomic<bool> g_running{true}, g_menu_open{false}, g_unlocked{false}; }
using namespace mc;

static int fails;
#define CHECK(x) do { if (!(x)) { printf("FAILED line %d: %s\n", __LINE__, #x); fails++; } } while (0)

static constexpr size_t MOD = 6 << 20, HEAP = 24 << 20;
static uint8_t *mod, *heap;
static uint64_t clock_us = 1000000;
static int64_t  unix_time = 1798635600;
static std::vector<uint8_t> f_code, f_cfg;

extern "C" {
int mem_read(uint64_t a, void *o, size_t n) {
    auto in = [&](uint8_t *b, size_t s) { return a >= (uint64_t)b && a + n <= (uint64_t)b + s; };
    if (!in(mod, MOD) && !in(heap, HEAP)) return 0;
    memcpy(o, (void *)a, n);
    return 1;
}
void mem_cache_reset(void) {}
void mem_module(uint64_t *b, uint64_t *s) { *b = (uint64_t)mod; *s = MOD; }
int mem_next_heap(uint64_t from, mem_region_t *r) {
    if (from >= (uint64_t)heap + HEAP) return 0;
    if (from < (uint64_t)heap) from = (uint64_t)heap;
    *r = {from, (uint64_t)heap + HEAP - from};
    return 1;
}
uint64_t plat_now_us(void) { return clock_us; }
int64_t plat_unix_time(void) { return unix_time; }
int plat_console_id(uint8_t o[16]) { for (int i = 0; i < 16; i++) o[i] = (uint8_t)(i * 7 + 1); return 1; }
void plat_notify(const char *) {}
int plat_pad_hooked(void) { return 1; }
const char *plat_overlay_status(void) { return "active"; }
static std::vector<uint8_t> f_chest;
int mem_make_readable(uint64_t, uint64_t) { return 0; }
int plat_write_file(const char *p, const void *d, size_t n, int) {
    (strstr(p, "code") ? f_code : strstr(p, "chest") ? f_chest : f_cfg).assign((const uint8_t *)d, (const uint8_t *)d + n);
    return 1;
}
long plat_read_file(const char *p, void *d, size_t n) {
    auto &f = strstr(p, "code") ? f_code : strstr(p, "chest") ? f_chest : f_cfg;
    if (f.empty()) return -1;
    const size_t k = f.size() < n ? f.size() : n;
    memcpy(d, f.data(), k);
    return (long)k;
}
void kyas_pad_filter(void *, int);
int kyas_draw_wanted(void);
void kyas_draw(const canvas_t *);
}

static OrbisPadData read_pad(uint32_t b, uint8_t lx = 128, uint8_t ly = 128, uint8_t rx = 128, uint8_t ry = 128) {
    OrbisPadData d{};
    d.connected = 1; d.buttons = b; d.timestamp = clock_us;
    d.leftStick = {lx, ly}; d.rightStick = {rx, ry};
    kyas_pad_filter(&d, 1);
    return d;
}
static void tap(uint32_t b) { read_pad(b); clock_us += 16000; read_pad(0); clock_us += 16000; }

static size_t mod_at = 0x1000, heap_at = 0x2000;
static uint64_t put(uint8_t *base, size_t &at, size_t n, size_t align = 16) {
    at = (at + align - 1) & ~(align - 1);
    const uint64_t a = (uint64_t)base + at;
    at += n;
    return a;
}
static void w64(uint64_t a, uint64_t v) { memcpy((void *)a, &v, 8); }

static uint64_t make_type(const char *name) {
    const std::string s = std::to_string(strlen(name)) + name;
    const uint64_t str = put(mod, mod_at, s.size() + 2, 1) + 1;
    memcpy((void *)str, s.c_str(), s.size() + 1);
    const uint64_t ti = put(mod, mod_at, 24);
    w64(ti, (uint64_t)mod + 0x100); w64(ti + 8, str);
    const uint64_t second = put(mod, mod_at, 32);        // vtable of a second base class: must be ignored
    w64(second, (uint64_t)-16); w64(second + 8, ti); w64(second + 16, (uint64_t)mod + 0x300);
    const uint64_t vt = put(mod, mod_at, 64);
    w64(vt, 0); w64(vt + 8, ti); w64(vt + 16, (uint64_t)mod + 0x200);
    return vt + 16;
}

struct Actor { uint64_t obj, box, rot; };
static std::mt19937 rng(5);
static uint32_t OFF_BOX = 0x2A8, OFF_ROT = 0x2B0;
static Actor make_actor(uint64_t vt) {
    Actor a;
    heap_at += 0x40 + rng() % 0x3000 / 16 * 16;
    a.obj = put(heap, heap_at, 0x800);
    for (int i = 8; i < 0x800; i += 8)                   // noise: pointers, small numbers, floats
        if (rng() % 3 == 0) w64(a.obj + i, (uint64_t)heap + rng() % (HEAP - 64) / 8 * 8);
        else { float f[2] = {(float)(rng() % 1000) / 7, (float)(rng() % 90)}; memcpy((void *)(a.obj + i), f, 8); }
    a.box = put(heap, heap_at, 32);
    a.rot = put(heap, heap_at, 16);
    w64(a.obj, vt); w64(a.obj + OFF_BOX, a.box); w64(a.obj + OFF_ROT, a.rot);
    return a;
}
static void place(const Actor &a, Vec3 p, float w = 0.6f, float h = 1.8f) {
    const float b[6] = {p.x - w / 2, p.y, p.z - w / 2, p.x + w / 2, p.y + h, p.z + w / 2};
    memcpy((void *)a.box, b, 24);
}
static void look(const Actor &a, float pitch, float yaw) { const float r[4] = {pitch, yaw, pitch, yaw}; memcpy((void *)a.rot, r, 16); }

static constexpr int W = 1920, H = 1080;
static std::vector<uint32_t> screen(W * H);
static canvas_t canvas{(uint8_t *)screen.data(), W, H, W, nullptr, 0, 0, 1, 2};
static void shot(const char *name) {
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) screen[y * W + x] = 0xFF7FA8D0;
    kyas_draw(&canvas);
    if (!name) return;
    FILE *f = fopen(name, "wb");
    fprintf(f, "P6 %d %d 255\n", W, H);
    for (uint32_t v : screen) { const uint8_t c[3] = {(uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v}; fwrite(c, 1, 3, f); }
    fclose(f);
}
static bool box_of(uint32_t rgb, int &x0, int &y0, int &x1, int &y1) {
    x0 = W; y0 = H; x1 = y1 = -1;
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++)
        if ((screen[y * W + x] & 0xFFFFFF) == rgb) { if (x < x0) x0 = x; if (x > x1) x1 = x; if (y < y0) y0 = y; if (y > y1) y1 = y; }
    return x1 >= 0;
}

// The same without any type names: shapes, sticks and one look at a chest.
static int plain_test(bool with_size) {
    g_unlocked = true;
    mod  = (uint8_t *)mmap(nullptr, MOD, 3, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    heap = (uint8_t *)mmap(nullptr, HEAP, 3, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    for (size_t i = MOD / 2; i < MOD; i++) mod[i] = (uint8_t)rng();
    auto table = [] { const uint64_t v = put(mod, mod_at, 64); w64(v, (uint64_t)mod + 0x200); return v; };
    const uint64_t vt_actor = table(), vt_mob = table(), vt_chest = table(), vt_other = table();
    for (size_t i = 0; i < 4000; i++) { float f[2] = {(float)(rng() % 1000) / 7, (float)(rng() % 90)}; memcpy(heap + 0x100000 + rng() % 0x400000 / 4 * 4, f, 8); }
    heap_at = 0x600000;
    const uint64_t pool = put(heap, heap_at, 64 * 32);    // hitboxes in a row, each with width and height
    int used = 0;
    // Two kinds of string objects: 16 byte buffer or pointer in the same place, as the game's library might do it
    auto name = [&](const Actor &a, const char *id) {
        const std::string t = std::string("minecraft:") + id + "<>";
        const uint64_t at = a.obj + 0x120;
        memset((void *)at, 0, 16);
        if (t.size() < 16) memcpy((void *)at, t.c_str(), t.size() + 1);
        else { const uint64_t h = put(heap, heap_at, 64); memcpy((void *)h, t.c_str(), t.size() + 1); w64(at, h); }
    };
    auto spawn = [&](uint64_t vt, const char *id) {
        Actor a = make_actor(vt);
        name(a, id);
        a.box = pool + (uint64_t)used++ * 32;
        w64(a.obj + OFF_BOX, a.box);
        look(a, 3, (float)(rng() % 300));
        return a;
    };
    auto put_box = [&](const Actor &a, Vec3 p, float w, float h) { place(a, p, w, h); const float s[2] = {with_size ? w : 0, with_size ? h : 0}; memcpy((void *)(a.box + 24), s, 8); };
    Vec3 pos{-812.5f, 70, 2300.5f};
    float yaw = 40, pitch = 5;
    const Actor me = spawn(vt_actor, "player"), other = spawn(vt_mob, "player"), idle = spawn(vt_mob, "player"), cow = spawn(vt_mob, "cow"),
                zombie = spawn(vt_mob, "zombie_villager"), creeper = spawn(vt_mob, "creeper");
    Actor ghost{0, pool + (uint64_t)used++ * 32, 0};      // left over from someone who is gone: no object points to it
    const uint64_t copy = put(heap, heap_at, 32);         // a copy of my box that nothing points to
    std::vector<uint64_t> chests;
    for (int i = 0; i < 5; i++) {
        heap_at += 0x300;
        const uint64_t c = put(heap, heap_at, 0x200);
        w64(c, vt_chest);
        const int32_t p[3] = {-813 + i * 4, 70, 2303 + i};
        memcpy((void *)(c + 0x34), p, 12);
        chests.push_back(c);
    }
    const uint64_t behind = put(heap, heap_at, 0x100); w64(behind, vt_other);
    const int32_t bp[3] = {-813, 70, 2305}; memcpy((void *)(behind + 0x10), bp, 12);

    // What fooled 1.2.0: objects that keep my own block, and the block I look at
    const uint64_t vt_track = table(), vt_look = table();
    const uint64_t track = put(heap, heap_at, 0x80), looked = put(heap, heap_at, 0x80);
    w64(track, vt_track); w64(looked, vt_look);
    bool facing = false;

    g_config.esp_player = g_config.esp_chest = g_config.esp_hostile = g_config.esp_passive = true;
    int t = 0;
    auto step = [&](uint8_t lx, uint8_t ly, uint8_t rx, uint8_t ry) {
        clock_us += 8000; t++;
        if (ly != 128) pos.z += (ly < 128 ? 0.034f : -0.034f);
        if (rx != 128) yaw += rx > 128 ? 0.6f : -0.6f;
        if (ry != 128) pitch += ry > 128 ? 0.15f : -0.15f;
        put_box(me, pos, 0.6f, 1.8f); look(me, pitch, yaw);
        memcpy((void *)copy, (void *)me.box, 32);
        put_box(other, {pos.x + 5 + sinf((float)t * 0.01f) * 2, 70, 2310}, 0.6f, 1.8f);   // walks all the time
        put_box(idle, {-800, 70, 2310}, 0.6f, 1.8f);                                      // never moves
        put_box(ghost, {-795, 70, 2310}, 0.6f, 1.8f);
        put_box(cow, {-805 + sinf((float)t * 0.01f), 70, 2310}, 0.9f, 1.3f);
        put_box(zombie, {-820 + sinf((float)t * 0.01f), 70, 2310}, 0.6f, 1.9f);
        put_box(creeper, {-825 + sinf((float)t * 0.01f), 70, 2310}, 0.6f, 1.8f);
        const int32_t mine[3] = {(int)floorf(pos.x), (int)floorf(pos.y), (int)floorf(pos.z)}, seen[3] = {-813, 70, facing ? 2303 : 2290};
        memcpy((void *)(track + 0x18), mine, 12); memcpy((void *)(looked + 0x18), seen, 12);
        read_pad(0, lx, ly, rx, ry);
        world::tick(clock_us);
    };
    static Snapshot s;
    int found = -1, ready = -1;
    for (int i = 0; i < 12000 && ready < 0; i++) {        // walk forward, rest, back, rest, look right, down, left, up
        const int ph = i / 125 % 8;
        step(128, ph == 0 ? 0 : ph == 2 ? 255 : 128, ph == 4 ? 240 : ph == 6 ? 10 : 128, ph == 5 ? 240 : ph == 7 ? 10 : 128);
        world::snapshot(s);
        if (s.have_pos && found < 0) found = i;
        if (s.have_view) ready = i;
    }
    static char rep[16384];
    world::report(rep, sizeof(rep));
    printf("plain: self after %.1f s, view after %.1f s\n", found * 0.008, ready * 0.008);
    CHECK(ready >= 0);
    CHECK(length(s.pos - pos) < 0.1f && fabsf(s.yaw - yaw) < 1 && fabsf(s.pitch - pitch) < 1);
    pos = {-812.5f, 70, 2300.5f}; yaw = 0; pitch = 25;    // looking at the chest at -813, 70, 2303
    for (int i = 0; i < 400; i++) step(128, 128, 128, 128);
    CHECK(world::count(Kind::Player) == 2 && world::count(Kind::Passive) == 1 && world::count(Kind::Hostile) == 2);
    world::snapshot(s);
    int named = 0;
    for (int i = 0; i < s.count; i++) named += !strcmp(s.e[i].name, "Creeper") || !strcmp(s.e[i].name, "Zombie villager") || !strcmp(s.e[i].name, "Cow");
    CHECK(named == 3);
    CHECK(world::count(Kind::Chest) == 0);
    facing = true;
    world::learn_chest();
    for (int i = 0; i < 600; i++) step(128, 128, 128, 128);
    CHECK(strstr(world::chest_hint(), "walk") && world::count(Kind::Chest) == 0);
    facing = false;
    for (int i = 0; i < 150; i++) step(128, 255, 128, 128);     // walk away
    for (int i = 0; i < 700; i++) step(128, 128, 128, 128);
    CHECK(!world::chest_hint());
    world::report(rep, sizeof(rep));
    CHECK(strstr(rep, "off=52"));                         // 0x34
    CHECK(world::count(Kind::Chest) == 5 && !f_chest.empty());
    if (fails) printf("%s", rep);
    shot("/tmp/mc_plain.ppm");

    w64(zombie.obj, 0);                                   // killed: its box stays in memory, the object is gone
    for (int i = 0; i < 40; i++) step(128, 128, 128, 128);
    if (!with_size) CHECK(world::count(Kind::Hostile) == 1);

    // Another world: a new object, the view is known after a few steps, without looking around
    memset((void *)me.obj, 0, 0x800); memset((void *)me.box, 0, 32); memset((void *)copy, 0, 32);
    world::tick(clock_us += 8000);
    for (int i = 0; i < 50; i++) { clock_us += 200000; read_pad(0); world::tick(clock_us); }
    world::snapshot(s); CHECK(!s.have_view);
    const Actor again = spawn(vt_actor, "player");
    for (int i = 0; i < 1500; i++) {
        clock_us += 8000;
        const bool go = i / 125 % 2 == 0;
        if (go) pos.z += 0.034f;
        put_box(again, pos, 0.6f, 1.8f); look(again, 5, 77);
        read_pad(0, 128, go ? 0 : 128); world::tick(clock_us);
    }
    world::snapshot(s); CHECK(s.have_view && s.yaw == 77);
    printf(fails ? "plain: %d checks failed\n" : "plain: all checks passed\n", fails);
    return fails != 0;
}

int main(int argc, char **argv) {
    if (argc > 1 && !strcmp(argv[1], "plain")) { config::defaults(); return plain_test(argc == 2); }
    const std::string code = argc > 1 ? argv[1] : "";
    config::defaults();
    key::init();
    if (code.empty()) { printf("%s\n", key::device()); }

    // Code from the activation page's own function (tests/run.mjs passes it in)
    if (code.size() == 12) {
        std::string bad = code; bad[11] = bad[11] == '0' ? '1' : '0';
        CHECK(key::enter(bad.c_str()) == key::Result::Wrong && !g_unlocked);
        CHECK(key::enter("000000000000") != key::Result::Ok && !g_unlocked);
        // typed in with the controller
        read_pad(ORBIS_PAD_BUTTON_L3 | ORBIS_PAD_BUTTON_R3); clock_us += 16000;
        CHECK(g_menu_open);
        CHECK(!(read_pad(ORBIS_PAD_BUTTON_L3 | ORBIS_PAD_BUTTON_R3).buttons)); clock_us += 16000;
        read_pad(0);
        shot("/tmp/mc_key.ppm");
        for (char d : code) { for (int i = 0; i < d - '0'; i++) tap(ORBIS_PAD_BUTTON_UP); tap(ORBIS_PAD_BUTTON_RIGHT); }
        tap(ORBIS_PAD_BUTTON_CROSS);
        CHECK(g_unlocked && key::days_left() == 7);
        key::tick(clock_us);
        CHECK(f_code.size() == 12);
        const int64_t t0 = unix_time;
        unix_time = t0 + 7 * 86400; clock_us += 31000000; key::tick(clock_us); CHECK(g_unlocked);
        unix_time = t0 + 8 * 86400; clock_us += 31000000; key::tick(clock_us); CHECK(!g_unlocked);
        CHECK(key::enter(code.c_str()) == key::Result::Expired);
        unix_time = 1000; CHECK(key::enter(code.c_str()) == key::Result::NoClock);
        unix_time = t0; key::init(); CHECK(g_unlocked);  // read back after a restart
        tap(ORBIS_PAD_BUTTON_CIRCLE); CHECK(!g_menu_open);
    }

    // Locked: the controller passes through untouched
    g_unlocked = false;
    g_config.clicker = g_config.sprint = true;
    clock_us += 1000000;
    for (int i = 0; i < 60; i++, clock_us += 16667) CHECK(read_pad(ORBIS_PAD_BUTTON_R2, 128, 0).buttons == ORBIS_PAD_BUTTON_R2);
    g_unlocked = true;

    // Autoclicker rate, at 60 reads per second
    for (int cps : {5, 10, 15, 20}) {
        for (bool jitter : {false, true}) {
            g_config.cps = cps; g_config.click_random = jitter;
            read_pad(0); clock_us += 50000;
            int n = 0; bool was = false;
            for (int i = 0; i < 600; i++, clock_us += 16667) {
                const OrbisPadData d = read_pad(ORBIS_PAD_BUTTON_R2);
                const bool on = d.buttons & ORBIS_PAD_BUTTON_R2;
                CHECK(on == (d.analogButtons.r2 == 255));
                n += on && !was; was = on;
            }
            printf("cps %d%s: %.1f\n", cps, jitter ? " uneven" : "", n / 10.0);
            CHECK(abs(n - cps * 10) <= cps * 3);
        }
    }
    CHECK(read_pad(0, 128, 0).buttons & ORBIS_PAD_BUTTON_L3);
    CHECK(!(read_pad(0, 128, 255).buttons & ORBIS_PAD_BUTTON_L3));
    config::defaults();

    // The fake game
    mod  = (uint8_t *)mmap(nullptr, MOD, 3, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    heap = (uint8_t *)mmap(nullptr, HEAP, 3, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    for (size_t i = MOD / 2; i < MOD; i++) mod[i] = (uint8_t)rng();
    const uint64_t vt_local = make_type("LocalPlayer"), vt_player = make_type("RemotePlayer"), vt_chest = make_type("ChestBlockActor"),
                   vt_zombie = make_type("Zombie"), vt_server = make_type("ServerPlayer"), vt_hopper = make_type("HopperBlockActor");
    const Actor stale = make_actor(vt_local), me = make_actor(vt_local), other = make_actor(vt_player), zombie = make_actor(vt_zombie);
    Vec3 pos{1200.5f, 64, -830.5f};
    float yaw = 30, pitch = 10;
    place(stale, {5, 70, 5}); look(stale, 0, 1);
    place(me, pos); look(me, pitch, yaw);
    const float body[4] = {0, yaw, 0, yaw};              // decoy: turns with the player but has no pitch
    const uint64_t decoy = put(heap, heap_at, 16); memcpy((void *)decoy, body, 16); w64(me.obj + 0x2C0, decoy);
    place(other, {pos.x, 64, pos.z + 10});
    place(zombie, {pos.x + 6, 64, pos.z + 10}, 0.6f, 1.95f);
    std::vector<uint64_t> chests;
    for (int i = 0; i < 6; i++) {
        heap_at += 0x100;
        const uint64_t c = put(heap, heap_at, 0x200);
        w64(c, vt_chest);
        const int32_t p[3] = {1195 + i * 3, 64 + i, -815 - i};
        memcpy((void *)(c + 0x2C), p, 12);
        const int32_t other_ints[3] = {27, i, 1}; memcpy((void *)(c + 0x60), other_ints, 12);
        chests.push_back(c);
    }

    g_config.esp_player = g_config.esp_chest = g_config.esp_hostile = g_config.coords = g_config.radar = true;
    int ticks = 0, ready = -1;
    for (; ticks < 6000; ticks++) {                      // 48 s at 8 ms
        clock_us += 8000;
        const int phase = ticks / 125 % 6;               // right, rest, down, rest, left and up, rest
        uint8_t rx = 128, ry = 128;
        if (phase == 0) { rx = 230; yaw += 0.6f; }
        if (phase == 2) { ry = 230; pitch += 0.15f; }
        if (phase == 4) { rx = 20; yaw -= 0.6f; ry = 20; pitch -= 0.15f; }
        if (phase == 1) { pos.x += 0.01f; place(me, pos); }
        if (phase == 3) { pos.x -= 0.01f; place(me, pos); }
        look(me, pitch, yaw);
        const float b2[4] = {0, yaw, 0, yaw}; memcpy((void *)decoy, b2, 16);
        read_pad(0, 128, 128, rx, ry);
        world::tick(clock_us);
        static Snapshot s;
        world::snapshot(s);
        if (s.have_view && ready < 0) { ready = ticks; printf("ready after %.1f s\n", ticks * 0.008); break; }
    }
    CHECK(ready >= 0);
    static char rep[16384];
    world::report(rep, sizeof(rep));
    CHECK(strstr(rep, "box: found=1 off=0x2a8 ptr=1"));
    CHECK(strstr(rep, "view: found=1 off=0x2b0 ptr=1"));

    auto run = [&](int n) { while (n--) { clock_us += 8000; read_pad(0); world::tick(clock_us); } };
    pos = {1200.5f, 64, -830.5f};
    place(me, pos); look(me, 0, 0);                      // straight at +Z, eye 1.62 high
    run(400);
    world::report(rep, sizeof(rep));
    if (!strstr(rep, "block: off=44")) printf("%s", rep);
    CHECK(strstr(rep, "block: off=44"));                 // 0x2C
    CHECK(world::count(Kind::Player) == 1 && world::count(Kind::Chest) == 6 && world::count(Kind::Hostile) == 1);

    g_config.esp_chest = g_config.esp_hostile = g_config.labels = g_config.radar = g_config.coords = false;
    shot(nullptr);
    int x0, y0, x1, y1;
    CHECK(box_of(0xFF3C3C, x0, y0, x1, y1));
    // Expected: centre 960, from 1.62 below to 0.18 above the eye, 9.7 blocks away at the near side
    const float k = 540 / tanf(35 * 0.01745329f) / 9.7f;
    printf("player box %d..%d, %d..%d\n", x0, x1, y0, y1);
    CHECK(abs((x0 + x1) / 2 - 960) <= 2 && fabsf((float)(x1 - x0) - 0.6f * k) < 3);
    CHECK(fabsf((float)y0 - (540 - 0.18f * k)) < 3 && fabsf((float)y1 - (540 + 1.62f * k)) < 3);
    look(me, 0, -20); run(3); shot(nullptr);             // turned left: the player is now further right
    CHECK(box_of(0xFF3C3C, x0, y0, x1, y1) && x0 > 1100);
    look(me, 20, 0); run(3); shot(nullptr);              // looking down: he moves up
    CHECK(box_of(0xFF3C3C, x0, y0, x1, y1) && y1 < 540);
    look(me, 0, 180); run(3); shot(nullptr);             // behind us
    CHECK(!box_of(0xFF3C3C, x0, y0, x1, y1));

    look(me, 8, 0);
    g_config.esp_chest = g_config.esp_hostile = g_config.labels = g_config.radar = g_config.coords = g_config.cps_counter = g_config.tracers = true;
    run(3); shot("/tmp/mc_esp.ppm");
    w64(other.obj, 0); w64(chests[0], 0); run(200);      // gone from the game
    CHECK(world::count(Kind::Player) == 0 && world::count(Kind::Chest) == 5);
    const float nan = NAN; memcpy((void *)zombie.box, &nan, 4); run(3);
    CHECK(world::count(Kind::Hostile) == 0);

    if (!code.empty()) {
        read_pad(ORBIS_PAD_BUTTON_L3 | ORBIS_PAD_BUTTON_R3); clock_us += 16000; read_pad(0);
        for (int i = 0; i < 3; i++) tap(ORBIS_PAD_BUTTON_R1); // Key, Status, Combat, ESP
        shot("/tmp/mc_menu.ppm");
        for (int t = 0; t < 6; t++) { shot(nullptr); for (int i = 0; i < 12; i++) { tap(ORBIS_PAD_BUTTON_DOWN); tap(ORBIS_PAD_BUTTON_CROSS); } tap(ORBIS_PAD_BUTTON_R1); }
        config::sanitize(g_config);
        config::save(); g_config.range = 0; config::load(); CHECK(g_config.range >= 10 && !g_config.walk);
    }

    // The host's late copies must not show every player twice
    config::defaults();
    g_config.esp_player = g_config.esp_storage = true;
    const Actor a1 = make_actor(vt_player), a2 = make_actor(vt_server);
    place(a1, {pos.x + 5, 64, pos.z}); place(a2, {pos.x + 4, 64, pos.z}); run(200);
    CHECK(world::count(Kind::Player) == 1);
    // Far more containers than can be shown: with them switched off the players stay
    for (int i = 0; i < 1500; i++) { const uint64_t h = put(heap, heap_at, 0x80); w64(h, vt_hopper); }
    g_config.esp_storage = false;
    const Actor a3 = make_actor(vt_player); place(a3, {pos.x - 5, 64, pos.z}); run(400);
    CHECK(world::count(Kind::Player) == 2);

    // Leaving the world for a minute, then another one with a new player object: no new search needed
    w64(me.obj, 0); w64(stale.obj, 0); run(7500);
    CHECK(!strcmp(world::step(), "waiting for a world"));
    const Actor again = make_actor(vt_local); place(again, {40, 70, 40}); look(again, 0, 90); run(200);
    CHECK(!strcmp(world::step(), "ready"));
    printf(fails ? "%d checks failed\n" : "all checks passed\n", fails);
    return fails != 0;
}
