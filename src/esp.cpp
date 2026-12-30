// World overlay and HUD, drawn with the opaque software renderer.
#include "mc.h"
#include <cstdio>
#include <cstring>

namespace mc::esp {

static constexpr float RAD = 0.01745329252f, NEAR = 0.1f;
static constexpr uint32_t TEXT = 0xFFF2F0F7, HEAD = 0xFF0C0B10, GREEN = 0xFF4CE070, RED = 0xFFF05050;

struct View { Vec3 eye, right, up, front; float scale; int w, h; };
struct Cam { float x, y, z; };                      // right, up, forward

static View make_view(const Snapshot &s, const canvas_t *c) {
    const float sy = sinf(s.yaw * RAD), cy = cosf(s.yaw * RAD), sp = sinf(s.pitch * RAD), cp = cosf(s.pitch * RAD);
    return {s.eye, {-cy, 0, -sy}, {-sy * sp, cp, cy * sp}, {-sy * cp, -sp, cy * cp},
            (float)c->height * 0.5f * cosf((float)g_config.fov * 0.5f * RAD) / sinf((float)g_config.fov * 0.5f * RAD), c->width, c->height};
}
static Cam to_cam(const View &v, Vec3 p) {
    const Vec3 d = p - v.eye;
    return {dot(d, v.right), dot(d, v.up), dot(d, v.front)};
}
static void to_screen(const View &v, Cam p, int &x, int &y) {
    x = (int)((float)v.w * 0.5f + p.x / p.z * v.scale);
    y = (int)((float)v.h * 0.5f - p.y / p.z * v.scale);
}
static void line(const canvas_t *c, const View &v, Vec3 a, Vec3 b, uint32_t col) {
    Cam p = to_cam(v, a), q = to_cam(v, b);
    if (p.z < NEAR && q.z < NEAR) return;
    if (p.z < NEAR || q.z < NEAR) {                  // cut off the part behind the camera
        const float t = (NEAR - p.z) / (q.z - p.z);
        const Cam m{p.x + (q.x - p.x) * t, p.y + (q.y - p.y) * t, NEAR};
        (p.z < NEAR ? p : q) = m;
    }
    int x0, y0, x1, y1;
    to_screen(v, p, x0, y0);
    to_screen(v, q, x1, y1);
    if ((x0 < 0 && x1 < 0) || (y0 < 0 && y1 < 0) || (x0 >= v.w && x1 >= v.w) || (y0 >= v.h && y1 >= v.h)) return;
    draw_line(c, x0, y0, x1, y1, col);
}
static Vec3 corner(const Box &b, int i) {
    return {i & 1 ? b.hi.x : b.lo.x, i & 2 ? b.hi.y : b.lo.y, i & 4 ? b.hi.z : b.lo.z};
}

static bool enabled(Kind k) {
    const Config &g = g_config;
    switch (k) {
    case Kind::Player:  return g.esp_player;
    case Kind::Hostile: return g.esp_hostile;
    case Kind::Passive: return g.esp_passive;
    case Kind::Item:    return g.esp_item;
    case Kind::Chest:   return g.esp_chest;
    case Kind::Storage: return g.esp_storage;
    default:            return false;
    }
}
static uint32_t color(Kind k) {
    static const uint32_t C[7] = {TEXT, 0xFFFF3C3C, 0xFFFFA500, 0xFF3CFF3C, 0xFF3CFFFF, 0xFFFFE03C, 0xFFC08040};
    return C[(int)k];
}
static const char *name(Kind k) {
    static const char *const N[7] = {"You", "Player", "Mob", "Animal", "Item", "Chest", "Storage"};
    return N[(int)k];
}

static void entity(const canvas_t *c, const View &v, const Entity &e) {
    const uint32_t col = color(e.kind);
    int x0 = 1 << 20, y0 = 1 << 20, x1 = -(1 << 20), y1 = -(1 << 20);
    bool front = true;
    for (int i = 0; i < 8; i++) {
        const Cam p = to_cam(v, corner(e.box, i));
        if (p.z < NEAR) { front = false; continue; }
        int x, y;
        to_screen(v, p, x, y);
        if (x < x0) x0 = x;
        if (x > x1) x1 = x;
        if (y < y0) y0 = y;
        if (y > y1) y1 = y;
    }
    const bool seen = front && x1 >= 0 && y1 >= 0 && x0 < v.w && y0 < v.h;
    if (g_config.boxes3d || e.kind == Kind::Chest || e.kind == Kind::Storage || !front) {
        for (int i = 0; i < 8; i++)
            for (int bit = 1; bit < 8; bit <<= 1)
                if (!(i & bit)) line(c, v, corner(e.box, i), corner(e.box, i | bit), col);
    } else if (seen) {
        draw_frame(c, x0, y0, x1 - x0 < 4 ? 4 : x1 - x0, y1 - y0 < 4 ? 4 : y1 - y0, col);
    }
    if (g_config.tracers && (front || to_cam(v, foot(e.box)).z > NEAR)) {
        int x, y;
        to_screen(v, to_cam(v, foot(e.box)), x, y);
        draw_line(c, v.w / 2, v.h - 1, x, y, col);
    }
    if (g_config.labels && seen) {
        char t[32];
        snprintf(t, sizeof(t), "%s %dm", name(e.kind), (int)(e.dist + 0.5f));
        draw_text(c, (x0 + x1 - (int)strlen(t) * char_w(c)) / 2, y0 - char_h(c) - c->scale, t, col);
    }
}

static void plate(const canvas_t *c, int x, int y, const char *t, uint32_t col) {
    draw_fill(c, x, y, (int)strlen(t) * char_w(c) + 8 * c->scale, 13 * c->scale, HEAD);
    draw_text(c, x + 4 * c->scale, y + 3 * c->scale, t, col);
}

static bool world_on() {
    const Config &g = g_config;
    return g.esp_player || g.esp_chest || g.esp_storage || g.esp_hostile || g.esp_passive || g.esp_item || g.trail || g.coords || g.radar;
}

bool wanted() {
    const Config &g = g_config;
    return g_unlocked.load() && (world_on() || g.cps_counter || g.crosshair || g.hud);
}

void draw(const canvas_t *c) {
    static Snapshot s;                               // 14 KB: too big for the game's stack
    static std::atomic_flag busy = ATOMIC_FLAG_INIT;
    if (busy.test_and_set()) return;
    const Config &g = g_config;
    world::snapshot(s);
    if (s.have_view) {
        const View v = make_view(s, c);
        for (int i = 1; g.trail && i < s.trail_count; i++) {
            const int first = s.trail_next - s.trail_count + MAX_TRAIL;
            Vec3 a = s.trail[(first + i - 1) % MAX_TRAIL], b = s.trail[(first + i) % MAX_TRAIL];
            a.y += 0.05f;
            b.y += 0.05f;
            line(c, v, a, b, GREEN);
        }
        for (int i = 0; i < s.count; i++)
            if (enabled(s.e[i].kind) && s.e[i].dist <= (float)g.range) entity(c, v, s.e[i]);
    }

    const int k = c->scale;
    int y = 8 * k;
    char t[96];
    if (g.hud) {
        plate(c, 8 * k, y, "KYAS MC", TEXT);
        y += 14 * k;
        const struct { bool on; const char *n; } list[] = {{g.clicker, "Autoclicker"}, {g.place, "Fast place"}, {g.crits, "Criticals"},
            {g.esp_player, "Player ESP"}, {g.esp_chest, "Chest ESP"}, {g.sprint, "Auto sprint"}, {g.sneak, "Auto sneak"},
            {g.jump, "Auto jump"}, {g.walk, "Auto walk"}, {g.anti_afk, "Anti AFK"}};
        for (const auto &r : list)
            if (r.on) { plate(c, 8 * k, y, r.n, GREEN); y += 14 * k; }
    }
    if (g.cps_counter) { snprintf(t, sizeof(t), "CPS %d", pad::measured_cps()); plate(c, 8 * k, y, t, TEXT); y += 14 * k; }
    if (g.coords && s.have_pos) {
        snprintf(t, sizeof(t), "X %d  Y %d  Z %d", ifloor(s.pos.x), ifloor(s.pos.y), ifloor(s.pos.z));
        plate(c, 8 * k, y, t, TEXT);
        y += 14 * k;
    }
    if (g.radar && s.have_pos) {
        float nearest = 1e9f;
        int n = 0;
        for (int i = 0; i < s.count; i++)
            if (s.e[i].kind == Kind::Player) { n++; if (s.e[i].dist < nearest) nearest = s.e[i].dist; }
        if (n) snprintf(t, sizeof(t), "Players %d  nearest %dm", n, (int)(nearest + 0.5f));
        else   snprintf(t, sizeof(t), "No players near");
        plate(c, 8 * k, y, t, n ? RED : TEXT);
        y += 14 * k;
    }
    if (world_on() && !s.have_view) {                // say what is missing instead of showing nothing
        snprintf(t, sizeof(t), "ESP: %s", world::step());
        plate(c, 8 * k, y, t, TEXT);
    }
    if (world_on() && s.have_view) {
        int shown = 0;
        for (int i = 0; i < s.count; i++) shown += enabled(s.e[i].kind) && s.e[i].dist <= (float)g.range;
        if (world::chest_unknown()) { plate(c, 8 * k, y, "Chests: look at one, then menu, ESP, Learn chest", TEXT); y += 14 * k; }
        else if (!shown && (g.esp_player || g.esp_chest || g.esp_storage || g.esp_hostile || g.esp_passive || g.esp_item))
            plate(c, 8 * k, y, "ESP ready, nothing found in range yet", TEXT);
    }
    if (g.crosshair) {
        draw_fill(c, c->width / 2 - 6 * k, c->height / 2, 12 * k, k, GREEN);
        draw_fill(c, c->width / 2, c->height / 2 - 6 * k, k, 12 * k, GREEN);
    }
    busy.clear();
}

} // namespace mc::esp

extern "C" int kyas_draw_wanted(void) { return mc::g_menu_open.load() || mc::esp::wanted(); }
extern "C" void kyas_draw(const canvas_t *c) {
    if (mc::esp::wanted()) mc::esp::draw(c);
    if (mc::g_menu_open.load()) mc::menu::draw(c);
}
