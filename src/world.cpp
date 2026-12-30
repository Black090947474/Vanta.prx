// Finds players, mobs and containers in the running game. No offsets are hardcoded.
//
//  1. C++ type names ("12RemotePlayer") in the executable -> type info -> vtable.
//  2. Objects are the places on the heap that start with one of those vtables.
//  3. The hitbox is the field whose size is exactly a standing player (0.6 x 1.8 x 0.6).
//  4. The view is the pair of angles that follows the right stick and rests when it rests.
//  5. A container's position is the integer triple that is near the player in all of them.
//
// If the game has no type names, "plain" mode finds the same things by shape: every entity's hitbox is
// followed by its own width and height, the own one is the one that walks when the left stick is pushed,
// the view sits next to a pointer to that hitbox, and a chest is learned once by looking at one.
// The game's memory is only read, never written.
#include "mc.h"
#include <cstdio>
#include <cstring>

namespace mc::world {

struct Type { const char *name; Kind kind; uint64_t str, info, vtable; int objects; };
static Type T[] = {
#define TY(n, k) {n, Kind::k, 0, 0, 0, 0}
    TY("LocalPlayer", Local), TY("RemotePlayer", Player), TY("ServerPlayer", Player),
    TY("ChestBlockActor", Chest), TY("EnderChestBlockActor", Chest),
    TY("BarrelBlockActor", Storage), TY("ShulkerBoxBlockActor", Storage), TY("HopperBlockActor", Storage),
    TY("ItemActor", Item),
    TY("Zombie", Hostile), TY("Skeleton", Hostile), TY("Creeper", Hostile), TY("Spider", Hostile), TY("CaveSpider", Hostile),
    TY("EnderMan", Hostile), TY("Slime", Hostile), TY("Witch", Hostile), TY("Blaze", Hostile), TY("Ghast", Hostile),
    TY("Husk", Hostile), TY("Drowned", Hostile), TY("Phantom", Hostile), TY("Pillager", Hostile), TY("PigZombie", Hostile),
    TY("WitherSkeleton", Hostile), TY("ZombieVillager", Hostile), TY("Guardian", Hostile), TY("Silverfish", Hostile),
    TY("Cow", Passive), TY("Pig", Passive), TY("Sheep", Passive), TY("Chicken", Passive), TY("Wolf", Passive),
    TY("Horse", Passive), TY("Rabbit", Passive), TY("Villager", Passive), TY("VillagerV2", Passive), TY("IronGolem", Passive),
#undef TY
};
static constexpr int TYPES = sizeof(T) / sizeof(T[0]);
static constexpr size_t CHUNK = 0x4000;
static constexpr int SERVER_PLAYER = 2;             // the host's second, slightly late copy of every player
static_assert(TYPES > SERVER_PLAYER);

enum class Step { Wait, Names, Infos, Tables, Objects };
static Step        s_step = Step::Wait;
static std::atomic<const char *> s_text{"off, no feature needs it"};
static uint64_t    s_base, s_size, s_at;      // main module, scan position
static uint8_t     s_buf[CHUNK + 64];
static uint64_t    s_passes, s_scanned, s_pass_bytes, s_unread;
static int         s_locked;                         // mappings of the game that stay unreadable
static bool        s_plain;                          // working without type names
static const char *s_why = "";                       // why

struct Obj { uint64_t addr; int type; };
static constexpr int MAX_OBJ = 1024;
static Obj s_obj[MAX_OBJ];
static int s_objs;

struct Ref { uint32_t off; bool ptr; };       // field at `off`, or behind the pointer at `off`
static Ref  s_box;      static bool s_have_box;
static Ref  s_rot;      static bool s_have_rot;
static int  s_block = -1;                     // offset of the block position

static Snapshot         s_out, s_new;
static std::atomic_flag s_lock = ATOMIC_FLAG_INIT;
static std::atomic<int> s_counts[7];

static bool has_position_feature() { const Config &c = g_config; return c.coords || c.trail; }
bool needed() {
    const Config &c = g_config;
    return g_unlocked.load() && (c.esp_player || c.esp_chest || c.esp_storage || c.esp_hostile || c.esp_passive ||
                                 c.esp_item || c.radar || has_position_feature());
}
const char *step() { return s_text.load(); }
int count(Kind k) { return s_counts[(int)k].load(); }

template <class V> static bool rd(uint64_t a, V &v) { return mem_read(a, &v, sizeof(V)) != 0; }

// ---- Steps 1 and 2: types -------------------------------------------------

// s_buf holds `n` bytes from address `a`, plus up to 63 bytes of the next chunk.
static void match_names(uint64_t a, size_t n, size_t avail) {
    for (size_t i = 0; i < n && i + 3 < avail; i++) {
        if (s_buf[i] || s_buf[i + 1] < '1' || s_buf[i + 1] > '9') continue;
        size_t p = i + 1, len = 0;
        while (p < avail && s_buf[p] >= '0' && s_buf[p] <= '9' && len < 100) len = len * 10 + (size_t)(s_buf[p++] - '0');
        if (len < 3 || len > 24 || p + len >= avail || s_buf[p + len]) continue;
        for (Type &t : T)
            if (!t.str && strlen(t.name) == len && !memcmp(t.name, s_buf + p, len)) t.str = a + i + 1;
    }
}

// One slice of a pass over the main module. Returns true at the end of it.
template <class F> static bool pass(int chunks, F f) {
    while (chunks-- > 0) {
        if (s_at >= s_base + s_size) return true;
        const uint64_t left = s_base + s_size - s_at;
        const size_t n = left < CHUNK ? (size_t)left : CHUNK;
        size_t avail = 0;
        if (mem_read(s_at, s_buf, n)) {
            avail = n;
            if (left > CHUNK && mem_read(s_at + n, s_buf + n, left - n < 64 ? (size_t)(left - n) : 64))
                avail += left - n < 64 ? (size_t)(left - n) : 64;
            f(s_at, n, avail);
        } else s_unread += n;
        s_at += n;
    }
    return false;
}

static int known(uint64_t Type::*field) {
    int n = 0;
    for (const Type &t : T) n += t.*field != 0;
    return n;
}

static bool in_module(uint64_t a) { return a >= s_base && a < s_base + s_size; }

// Slots that hold a known address: `from` is what is looked for, f(type, slot) decides.
template <class F> static void match_slots(uint64_t Type::*from, uint64_t a, size_t n, F f) {
    uint64_t lo = UINT64_MAX, hi = 0;
    for (const Type &t : T)
        if (t.*from) { if (t.*from < lo) lo = t.*from; if (t.*from > hi) hi = t.*from; }
    for (size_t i = 0; i + 8 <= n; i += 8) {
        uint64_t v;
        memcpy(&v, s_buf + i, 8);
        if (v < lo || v > hi) continue;
        for (Type &t : T)
            if (t.*from == v) f(t, a + i);
    }
}

static void load_chest();
static void go_plain(const char *why) {
    for (Type &t : T) t.str = t.info = t.vtable = 0;
    s_plain = true;
    s_why = why;
    s_step = Step::Objects;
    s_at = 0;
    load_chest();
}

static void find_types() {
    const int slice = 256;                          // 4 MB per tick
    if (s_step == Step::Names) {
        s_text.store("searching the game's type names");
        if (!pass(slice, match_names)) return;
        if (!known(&Type::str)) return go_plain(s_unread > s_size / 4 ? "the PS4 does not let the plugin read the game" : "no type names in this build");
        s_step = Step::Infos; s_at = s_base;
    } else if (s_step == Step::Infos) {
        s_text.store("searching type information");
        if (!pass(slice, [](uint64_t a, size_t n, size_t) {
                match_slots(&Type::str, a, n, [](Type &t, uint64_t slot) { if (!t.info) t.info = slot - 8; });
            })) return;
        if (!known(&Type::info)) return go_plain("type names, but no type information");
        s_step = Step::Tables; s_at = s_base;
    } else if (s_step == Step::Tables) {
        s_text.store("searching vtables");
        if (!pass(slice, [](uint64_t a, size_t n, size_t) {
                match_slots(&Type::info, a, n, [](Type &t, uint64_t slot) {
                    uint64_t top, fn;               // offset to top, type info, first function
                    if (!t.vtable && rd(slot - 8, top) && !top && rd(slot + 8, fn) && in_module(fn)) t.vtable = slot + 8;
                });
            })) return;
        if (!T[0].vtable) return go_plain("no player type");
        s_step = Step::Objects; s_at = 0;
    }
}

// ---- Step 2: objects ------------------------------------------------------

static bool alive(const Obj &o) { uint64_t v; return rd(o.addr, v) && v == T[o.type].vtable; }

static bool ours(uint64_t a, const void *p, size_t n) { return a >= (uint64_t)p && a < (uint64_t)p + n; }

// Only what a switched-on feature shows, so that hundreds of hoppers cannot crowd out the players.
static bool wanted(int type) {
    const Config &c = g_config;
    switch (T[type].kind) {
    case Kind::Local:   return true;
    case Kind::Player:  return (c.esp_player || c.radar) && (type != SERVER_PLAYER || !T[SERVER_PLAYER - 1].vtable);
    case Kind::Hostile: return c.esp_hostile;
    case Kind::Passive: return c.esp_passive;
    case Kind::Item:    return c.esp_item;
    case Kind::Chest:   return c.esp_chest;
    case Kind::Storage: return c.esp_storage;
    }
    return false;
}

static void remember(uint64_t addr, int type) {
    if (!wanted(type)) return;
    if (ours(addr, T, sizeof(T)) || ours(addr, s_buf, sizeof(s_buf))) return;   // this plugin's own copies
    for (int i = 0; i < s_objs; i++)
        if (s_obj[i].addr == addr) { s_obj[i].type = type; return; }
    if (s_objs < MAX_OBJ) s_obj[s_objs++] = {addr, type};
}

static void prune() {
    int n = 0;
    for (int i = 0; i < s_objs; i++)
        if (wanted(s_obj[i].type) && alive(s_obj[i])) s_obj[n++] = s_obj[i];
    s_objs = n;
}

static uint64_t s_vt_lo, s_vt_hi;

static bool scan_plain(uint64_t a, size_t n, size_t avail);

static bool scan_chunk(uint64_t a, size_t n) {
    bool hit = false;
    mem_cache_reset();                               // the game may free memory at any time
    if (!mem_read(a, s_buf, n)) return false;
    if (s_plain) hit = scan_plain(a, n, n + (n == CHUNK && mem_read(a + n, s_buf + n, 32) ? 32 : 0));
    for (size_t i = 0; i + 8 <= n; i += 8) {
        uint64_t v;
        memcpy(&v, s_buf + i, 8);
        if (v < s_vt_lo || v > s_vt_hi) continue;
        for (int k = 0; k < TYPES; k++)
            if (T[k].vtable == v) { remember(a + i, k); hit = true; }
    }
    return hit;
}

// New objects mostly appear next to old ones: chunks with a hit are looked at again every second or so.
static constexpr int MAX_HOT = 1024;
static uint64_t s_hot[MAX_HOT];
static int s_hots, s_hot_next;
static void scan_hot(int chunks) {
    while (chunks-- > 0 && s_hots) scan_chunk(s_hot[s_hot_next++ % s_hots], CHUNK);
}
static void note_hot(uint64_t a) {
    static int replace;
    for (int i = 0; i < s_hots; i++) if (s_hot[i] == a) return;
    if (s_hots < MAX_HOT) s_hot[s_hots++] = a;
    else s_hot[replace++ % MAX_HOT] = a;
}

static bool chest_busy();
static void scan_heap(int chunks) {
    static mem_region_t r;
    s_vt_lo = UINT64_MAX; s_vt_hi = 0;
    for (const Type &t : T)
        if (t.vtable) { if (t.vtable < s_vt_lo) s_vt_lo = t.vtable; if (t.vtable > s_vt_hi) s_vt_hi = t.vtable; }
    while (chunks-- > 0) {
        if (!r.size && !mem_next_heap(s_at, &r)) {
            s_at = 0;                                // whole heap done, start over
            s_passes++;
            s_pass_bytes = s_scanned;
            s_scanned = 0;
            return;
        }
        if (in_module(r.addr) && r.addr + r.size <= s_base + s_size) { s_at = r.addr + r.size; r.size = 0; continue; }
        const size_t n = r.size < CHUNK ? (size_t)r.size : CHUNK;
        if (scan_chunk(r.addr, n) && n == CHUNK) note_hot(r.addr);
        s_scanned += n;
        r.addr += n;
        r.size -= n;
        s_at = r.addr;
    }
}

// ---- Steps 3 to 5: fields -------------------------------------------------

static bool field(uint64_t obj, Ref f, void *out, size_t n) {
    uint64_t a = obj + f.off;
    if (f.ptr && !rd(a, a)) return false;
    return mem_read(a, out, n) != 0;
}
static bool near(float a, float b, float eps) { return fabsf(a - b) <= eps; }
static bool sane(const Box &b) {
    const float v[6] = {b.lo.x, b.lo.y, b.lo.z, b.hi.x, b.hi.y, b.hi.z};
    for (float f : v) if (!std::isfinite(f) || fabsf(f) > 3.1e7f) return false;
    const Vec3 s = b.hi - b.lo;
    return s.x > 0.05f && s.x < 20 && s.y > 0.05f && s.y < 20 && s.z > 0.05f && s.z < 20 && b.lo.y > -200 && b.lo.y < 1000;
}
static bool standing_player(const Box &b) {
    // Far from the origin a float cannot hold 0.6 exactly.
    const float far = fmaxf(fabsf(b.lo.x), fabsf(b.lo.z)), eps = 0.01f + far * 2.5e-7f;
    const Vec3 s = b.hi - b.lo;
    return sane(b) && near(s.x, 0.6f, eps) && near(s.y, 1.8f, 0.01f) && near(s.z, 0.6f, eps);
}

static constexpr uint32_t OBJ_SPAN = 0x2000;

static void find_box() {
    for (int i = 0; i < s_objs; i++) {
        if (T[s_obj[i].type].kind != Kind::Local) continue;
        for (int ptr = 1; ptr >= 0; ptr--)
            for (uint32_t off = 8; off < OBJ_SPAN; off += ptr ? 8 : 4) {
                const Ref f{off, ptr != 0};
                Box b;
                if (field(s_obj[i].addr, f, &b, sizeof(b)) && standing_player(b)) {
                    s_box = f;
                    s_have_box = true;
                    return;
                }
            }
    }
}

// The local player: with several copies, the one that moved last.
static uint64_t local_player(uint64_t now, Box &box) {
    static struct { uint64_t addr, moved; Vec3 at; } seen[8];
    static int next;
    uint64_t best = 0, best_moved = 0;
    for (int i = 0; i < s_objs; i++) {
        Box b;
        if (T[s_obj[i].type].kind != Kind::Local || !field(s_obj[i].addr, s_box, &b, sizeof(b)) || !sane(b)) continue;
        int k = 0;
        while (k < 8 && seen[k].addr != s_obj[i].addr) k++;
        if (k == 8) { k = next++ % 8; seen[k] = {s_obj[i].addr, 1, foot(b)}; }
        if (length(foot(b) - seen[k].at) > 0.001f) { seen[k].at = foot(b); seen[k].moved = now; }
        if (!best || seen[k].moved > best_moved) { best = s_obj[i].addr; best_moved = seen[k].moved; box = b; }
    }
    return best;
}

struct Cand { uint64_t base; Ref f; float pitch, yaw; int16_t yaw_ok, pitch_ok, bad; };
static constexpr int MAX_CAND = 8000;
static Cand s_cand[MAX_CAND];
static int  s_cands;
static uint64_t s_cand_for;

static float turn(float a, float b) { const float d = a - b; return d - 360.0f * (float)ifloor(d / 360.0f + 0.5f); }

static bool read_rot(uint64_t obj, Ref f, float &pitch, float &yaw) {
    float v[2];
    if (!field(obj, f, v, sizeof(v)) || !std::isfinite(v[0]) || !std::isfinite(v[1]) || fabsf(v[0]) > 90.5f || fabsf(v[1]) > 100000)
        return false;
    pitch = v[0];
    yaw = v[1];
    return true;
}

// Samples ten times a second. The stick must have been in the same state for the whole interval.
// `id` names the player: a new one starts the search again. Returns the object the view belongs to.
static uint64_t find_view(const uint64_t *bases, int base_count, uint64_t id, uint64_t now) {
    static uint64_t next, begun;
    static int hold_x, hold_y, same_x, same_y;
    static uint64_t rest;
    const Sticks s = pad::sticks();
    auto dir = [](uint8_t v) { return v < 128 - 60 ? -1 : v > 128 + 60 ? 1 : 0; };
    const int x = dir(s.rx), y = dir(s.ry);
    const bool idle = s.rx > 118 && s.rx < 138 && s.ry > 118 && s.ry < 138;
    if (!idle || g_menu_open.load()) rest = now;
    if (x != hold_x) { hold_x = x; same_x = 0; }
    if (y != hold_y) { hold_y = y; same_y = 0; }

    if (id != s_cand_for || (s_cands == 0 && now - begun > 2000000)) {
        s_cand_for = id;
        s_cands = 0;
        begun = now;
        for (int b = 0; b < base_count; b++)
            for (int ptr = 1; ptr >= 0; ptr--)
                for (uint32_t off = 8; off < OBJ_SPAN && s_cands < MAX_CAND; off += ptr ? 8 : 4) {
                    const Ref f{off, ptr != 0};
                    float p, w;
                    if (read_rot(bases[b], f, p, w) && (fabsf(p) > 1e-4f || fabsf(w) > 1e-4f))
                        s_cand[s_cands++] = {bases[b], f, p, w, 0, 0, 0};
                }
        next = now + 100000;
        return 0;
    }
    if (now < next) return 0;
    next = now + 100000;
    same_x++;
    same_y++;
    int n = 0;
    for (int i = 0; i < s_cands; i++) {
        Cand c = s_cand[i];
        float p, w;
        if (!read_rot(c.base, c.f, p, w)) continue;
        const float dy = turn(w, c.yaw), dp = p - c.pitch;
        c.yaw = w;
        c.pitch = p;
        if (now - rest > 600000) {
            if (fabsf(dy) > 0.01f || fabsf(dp) > 0.01f) c.bad++;          // moves while nobody looks around
        } else if (!g_menu_open.load()) {
            if (x && same_x > 3) { if (dy * (float)x > 0.05f) c.yaw_ok++; else c.bad++; }
            if (y && same_y > 3 && fabsf(p) < 88) { if (fabsf(dp) > 0.05f) c.pitch_ok++; else c.bad++; }
        }
        if (c.bad > 6 + (c.yaw_ok + c.pitch_ok) / 4) continue;
        s_cand[n++] = c;
    }
    s_cands = n;
    const Cand *best = nullptr;
    for (int i = 0; i < n; i++) {
        const Cand &c = s_cand[i];
        if (c.yaw_ok >= 8 && c.pitch_ok >= 5 && (!best || c.yaw_ok + c.pitch_ok - 2 * c.bad > best->yaw_ok + best->pitch_ok - 2 * best->bad))
            best = &c;
    }
    if (!best) return 0;
    s_rot = best->f;
    s_have_rot = true;
    return best->base;
}

static bool block_near(const int32_t p[3], Vec3 me, float range) {
    return p[1] >= -64 && p[1] <= 320 && (p[0] || p[1] || p[2]) &&
           fabsf((float)p[0] - me.x) < range && fabsf((float)p[2] - me.z) < range;
}

static bool is_block(Kind k) { return k == Kind::Chest || k == Kind::Storage; }

// The position triple is near the player in (almost) every container, and different in each.
static void find_block(Vec3 me) {
    int total = 0, best = -1, best_score = 0, second = 0;
    int32_t p[3];
    for (int i = 0; i < s_objs; i++) total += is_block(T[s_obj[i].type].kind);
    if (!total) return;
    for (uint32_t off = 8; off < 0x200; off += 4) {
        static int32_t seen[64][3];
        int ok = 0, distinct = 0;
        for (int i = 0; i < s_objs; i++) {
            if (!is_block(T[s_obj[i].type].kind) || !mem_read(s_obj[i].addr + off, p, sizeof(p)) || !block_near(p, me, 400)) continue;
            ok++;
            bool dup = false;
            for (int k = 0; k < distinct && !dup; k++) dup = !memcmp(seen[k], p, sizeof(p));
            if (!dup && distinct < 64) memcpy(seen[distinct++], p, sizeof(p));
        }
        if (ok * 10 < total * 6) continue;
        if (distinct > best_score) { second = best_score; best_score = distinct; best = (int)off; }
        else if (distinct > second) second = distinct;
    }
    // A single container is only proof if no other field fits as well.
    if (best >= 0 && (best_score > second || best_score >= 4)) s_block = best;
}

// ---- Putting it together ----------------------------------------------------

// Neither side waits: the game's threads and this one have fixed priorities, so spinning on a lock
// whose holder shares the core would freeze the game. A missed exchange only costs one frame.
static void publish() {
    if (s_lock.test_and_set(std::memory_order_acquire)) return;
    s_out = s_new;
    s_lock.clear(std::memory_order_release);
}
void snapshot(Snapshot &out) {
    if (s_lock.test_and_set(std::memory_order_acquire)) return;   // keeps the previous one
    out = s_out;
    s_lock.clear(std::memory_order_release);
}

static bool duplicate(const Entity &e) {
    for (int i = 0; i < s_new.count; i++)
        if (s_new.e[i].kind == e.kind && length(s_new.e[i].box.lo - e.box.lo) < 0.5f) return true;
    return false;
}

static void put_plain(int n[7]);
static void collect() {
    int n[7] = {};
    s_new.count = 0;
    for (int i = 0; i < s_objs && s_new.count < MAX_ENTITIES; i++) {
        Entity e;
        e.kind = T[s_obj[i].type].kind;
        if (e.kind == Kind::Local || !alive(s_obj[i])) continue;
        if (is_block(e.kind)) {
            int32_t p[3];
            if (s_block < 0 || !mem_read(s_obj[i].addr + (uint32_t)s_block, p, sizeof(p)) || !block_near(p, s_new.pos, 400)) continue;
            e.box.lo = {(float)p[0], (float)p[1], (float)p[2]};
            e.box.hi = {e.box.lo.x + 1, e.box.lo.y + 1, e.box.lo.z + 1};
        } else if (!field(s_obj[i].addr, s_box, &e.box, sizeof(Box)) || !sane(e.box)) {
            continue;
        }
        e.dist = length(foot(e.box) - s_new.pos);
        if (e.dist > 400 || (e.kind == Kind::Player && e.dist < 1.0f) || duplicate(e)) continue;  // our own copy
        n[(int)e.kind]++;
        s_new.e[s_new.count++] = e;
    }
    if (s_plain) put_plain(n);
    for (int i = 0; i < 7; i++) s_counts[i].store(n[i]);
}

static void trail() {
    if (!g_config.trail) { s_new.trail_count = s_new.trail_next = 0; return; }
    if (s_new.trail_count && length(s_new.pos - s_new.trail[(s_new.trail_next + MAX_TRAIL - 1) % MAX_TRAIL]) < 1.0f) return;
    s_new.trail[s_new.trail_next] = s_new.pos;
    s_new.trail_next = (s_new.trail_next + 1) % MAX_TRAIL;
    if (s_new.trail_count < MAX_TRAIL) s_new.trail_count++;
}

#include "plain.inc"

static bool chest_busy() { return s_learn == Learn::Voting || s_learn == Learn::Checking; }

void tick(uint64_t now) {
    static uint64_t next_prune, next_search, lost;
    if (!needed()) {
        if (s_new.have_pos || s_new.count) { s_new = {}; publish(); }
        s_text.store("off, no feature needs it");
        return;
    }
    if (s_step == Step::Wait) {
        mem_module(&s_base, &s_size);
        if (!s_size) return;
        s_locked = mem_make_readable(s_base, s_size);
        mem_cache_reset();
        s_at = s_base;
        s_step = Step::Names;
    }
    if (s_step != Step::Objects) { find_types(); return; }

    scan_heap(s_passes && (!s_plain || s_have_rot) && !chest_busy() ? 64 : 256);   // 1 MB per tick, 4 MB while searching
    scan_hot(8);
    if (now >= next_prune) { next_prune = now + 500000; prune(); }

    if (s_plain) { tick_plain(now); return; }

    const bool search = now >= next_search;
    if (search) next_search = now + 1000000;
    if (!s_have_box) {
        s_text.store("join a world and stand still for a moment");
        if (search) find_box();
        if (!s_have_box) return;
    }
    Box me;
    const uint64_t obj = local_player(now, me);
    if (!obj) {
        s_text.store("waiting for a world");
        if (s_new.have_pos) { s_new = {}; publish(); }
        bool exists = false;                         // between worlds there is no player: keep what was found
        for (int i = 0; i < s_objs; i++) exists |= T[s_obj[i].type].kind == Kind::Local && alive(s_obj[i]);
        if (!lost || !exists) lost = now;
        if (now - lost > 20000000) { s_have_box = s_have_rot = false; s_cand_for = 0; lost = 0; }  // it was the wrong field
        return;
    }
    lost = 0;
    s_new.have_pos = true;
    s_new.pos = foot(me);
    s_new.eye = {s_new.pos.x, s_new.pos.y + (me.hi.y - me.lo.y) * 0.9f, s_new.pos.z};
    if (!s_have_rot) find_view(&obj, 1, obj, now);
    s_new.have_view = s_have_rot && read_rot(obj, s_rot, s_new.pitch, s_new.yaw);
    if (s_block < 0 && search && s_passes) find_block(s_new.pos);
    collect();
    trail();
    publish();
    s_text.store(s_new.have_view ? "ready" : "look around with the right stick for a few seconds");
}

size_t report(char *out, size_t size) {
    size_t n = 0;
#define ADD(...) do { if (n < size) { int k = snprintf(out + n, size - n, __VA_ARGS__); if (k > 0) n += (size_t)k; } } while (0)
    ADD("search: %s\nheap: passes=%lu last=%lu MB objects=%d\n", step(), (unsigned long)s_passes,
        (unsigned long)(s_pass_bytes >> 20), s_objs);
    ADD("box: found=%d off=0x%x ptr=%d\nview: found=%d off=0x%x ptr=%d candidates=%d\nblock: off=%d\n", s_have_box, s_box.off,
        s_box.ptr, s_have_rot, s_rot.off, s_rot.ptr, s_cands, s_block);
    for (Type &t : T) {
        t.objects = 0;
        for (int i = 0; i < s_objs; i++) t.objects += &T[s_obj[i].type] == &t;
        ADD("type %s: name=0x%lx info=0x%lx vtable=0x%lx objects=%d\n", t.name, (unsigned long)(t.str ? t.str - s_base : 0),
            (unsigned long)(t.info ? t.info - s_base : 0), (unsigned long)(t.vtable ? t.vtable - s_base : 0), t.objects);
    }
    ADD("module: size=0x%lx unread=0x%lx locked=%d\nplain=%d %s\n", (unsigned long)s_size, (unsigned long)s_unread, s_locked, s_plain, s_why);
    if (s_plain) n = report_plain(out, n, size);
#undef ADD
    return n < size ? n : size - 1;
}

} // namespace mc::world
