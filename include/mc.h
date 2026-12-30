// Kyas MC - shared types and module APIs. World axes: Y up; yaw 0 = +Z, 90 = -X; pitch down positive.
#pragma once
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include "platform.h"

#define MC_VERSION  "1.3.0"
#define MC_DIR      "/data/KyasHub/"

namespace mc {

struct Vec3 { float x = 0, y = 0, z = 0; };
inline Vec3  operator-(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline float length(Vec3 a) { return sqrtf(dot(a, a)); }
inline int   ifloor(float v) { const int i = (int)v; return (float)i > v ? i - 1 : i; }
struct Box { Vec3 lo, hi; };
inline Vec3 foot(const Box &b) { return {(b.lo.x + b.hi.x) / 2, b.lo.y, (b.lo.z + b.hi.z) / 2}; }

struct Config {
    // Combat
    bool clicker, clicker_always, click_random, place, crits;
    int  cps, place_cps;
    // ESP
    bool esp_player, esp_chest, esp_storage, esp_hostile, esp_passive, esp_item, boxes3d, tracers, labels;
    int  range, fov;
    // Movement
    bool sprint, sneak, jump, walk, anti_afk;
    // Extra
    bool coords, cps_counter, crosshair, trail, radar, hud;
    int  accent;
};

enum class Kind : uint8_t { Local, Player, Hostile, Passive, Item, Chest, Storage };
struct Entity { Kind kind = Kind::Player; Box box; float dist = 0; char name[20] = ""; };

static constexpr int MAX_ENTITIES = 384, MAX_TRAIL = 256;
struct Snapshot {
    bool   have_pos = false, have_view = false;
    Vec3   pos, eye;
    float  yaw = 0, pitch = 0;
    int    count = 0;
    Entity e[MAX_ENTITIES];
    int    trail_count = 0, trail_next = 0;
    Vec3   trail[MAX_TRAIL];
};

struct Sticks { uint8_t lx, ly, rx, ry; };   // 128 = centred

namespace world {
void tick(uint64_t now);                     // worker thread
void snapshot(Snapshot &out);                // any thread
bool needed();                               // a feature that needs game data is on
const char *step();                          // what the search is doing or waiting for
int  count(Kind k);
const char *chest_hint();                    // what to do so that chests show, or nullptr
void learn_chest();                          // any thread: the player looks at a chest
size_t report(char *out, size_t size);
}
namespace pad  { Sticks sticks(); int measured_cps(); }
namespace menu {
void input(uint32_t pressed, uint32_t held, uint64_t now);
void row_text(char *out, size_t size);
extern std::atomic<int> revision;
void draw(const canvas_t *c);
}
namespace esp  { bool wanted(); void draw(const canvas_t *c); }
namespace key {
void init();                                 // worker thread, once
void tick(uint64_t now);                     // notices the end of the code's time
const char *device();                        // "M 1234 5678"
enum class Result { Ok, Wrong, Expired, NoClock };
Result enter(const char digits[12]);         // checks; the worker thread stores it
int  days_left();
}
namespace config { void defaults(); void load(); bool save(); void sanitize(Config &c); }

extern Config            g_config;
extern std::atomic<bool> g_running, g_menu_open, g_unlocked;

} // namespace mc
