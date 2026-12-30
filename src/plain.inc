// Part of world.cpp: finding entities without type names.

struct Shape { uint64_t addr, seen, moved; Vec3 at; bool sized; int16_t score; };
static constexpr int MAX_SHAPES = 1500, MAX_SLOTS = 48;
static Shape    s_shape[MAX_SHAPES];
static int      s_shapes;
static uint64_t s_now, s_self, s_view_base;          // own hitbox, object holding the view
static uint64_t s_slot[MAX_SLOTS];                   // places that point to the own hitbox
static int      s_slots;
static uint64_t s_slots_since;                       // heap pass count when the search for them began
static int64_t  s_rel;  static bool s_have_rel;      // from such a place to the view, once known

static std::atomic<bool> s_learn_request{false};
static int32_t  s_cell[32][3];                       // blocks on the line of sight
static int      s_cells;
static uint64_t s_learn_from;
struct Vote { uint64_t vt; uint32_t off; int cell; };
static Vote     s_vote[256];
static int      s_votes;
static constexpr int CHEST_TYPE = 3;
static constexpr const char *CHEST_PATH = MC_DIR "mc_chest.bin";
struct ChestFile { uint32_t magic, off; uint64_t rva, size; };

void learn_chest() { s_learn_request.store(true); }

static void load_chest() {
    ChestFile f;
    if (plat_read_file(CHEST_PATH, &f, sizeof(f)) != (long)sizeof(f) || f.magic != 0x31484343 || f.size != s_size ||
        f.rva >= s_size || f.off >= 0x200) return;
    T[CHEST_TYPE].vtable = s_base + f.rva;
    s_block = (int)f.off;
}

static bool player_size(Vec3 s) { return near(s.x, 0.6f, 0.03f) && s.y > 1.45f && s.y < 1.85f; }

static void add_shape(uint64_t a, const Box &b, bool sized) {
    for (int i = 0; i < s_shapes; i++)
        if (s_shape[i].addr == a) { s_shape[i].sized |= sized; return; }
    if (s_shapes < MAX_SHAPES) s_shape[s_shapes++] = {a, s_now, 0, foot(b), sized, 0};
}

// Six floats: a box as wide as deep. Entities have their width and height right behind it.
static bool scan_boxes(uint64_t a, size_t n, size_t avail) {
    bool hit = false;
    for (size_t i = 0; i < n && i + 24 <= avail; i += 4) {
        float f[8];
        memcpy(f, s_buf + i, 24);
        const float w = f[3] - f[0], h = f[4] - f[1], d = f[5] - f[2];
        if (!(h > 0.1f && h < 20 && w > 0.1f && w < 20) || !(fabsf(w - d) < 0.07f)) continue;
        const Box b{{f[0], f[1], f[2]}, {f[3], f[4], f[5]}};
        if (!sane(b) || (fabsf(f[0] + f[3]) < 0.02f && fabsf(f[2] + f[5]) < 0.02f)) continue;    // a model's own bounds
        bool sized = false;
        if (i + 32 <= avail) {
            memcpy(f + 6, s_buf + i + 24, 8);
            sized = near(f[6], w, 0.07f) && near(f[7], h, 0.02f);
        }
        if (!sized && !standing_player(b)) continue;
        add_shape(a + i, b, sized);
        hit = true;
    }
    return hit;
}

// An object with a table of functions, and one of the seen blocks as a position in it.
static void scan_chest(uint64_t a, size_t n) {
    for (size_t i = 0; i + 12 <= n; i += 4) {
        int32_t p[3];
        memcpy(p, s_buf + i, 12);
        int c = 0;
        while (c < s_cells && (p[0] != s_cell[c][0] || p[1] != s_cell[c][1] || p[2] != s_cell[c][2])) c++;
        if (c == s_cells) continue;
        const uint64_t at = a + i;
        for (uint64_t o = (at - 8) & ~7ull; o + 0x200 > at && s_votes < 256; o -= 8) {
            uint64_t vt, fn;
            if (!rd(o, vt)) break;
            if (in_module(vt) && !(vt & 7) && rd(vt, fn) && in_module(fn)) { s_vote[s_votes++] = {vt, (uint32_t)(at - o), c}; break; }
        }
    }
}

static bool scan_plain(uint64_t a, size_t n, size_t avail) {
    const bool hit = scan_boxes(a, n, avail);
    if (s_self && !s_have_rot)
        for (size_t i = 0; i + 8 <= n; i += 8) {
            uint64_t v;
            memcpy(&v, s_buf + i, 8);
            if (v != s_self || s_slots >= MAX_SLOTS || ours(a + i, &s_self, 8) || ours(a + i, s_shape, sizeof(s_shape))) continue;
            bool have = false;
            for (int k = 0; k < s_slots; k++) have |= s_slot[k] == a + i;
            if (!have && !ours(a + i, s_slot, sizeof(s_slot)) && !ours(a + i, s_buf, sizeof(s_buf))) s_slot[s_slots++] = a + i;
        }
    if (s_learning) scan_chest(a, avail);
    return hit;
}

static void start_learning() {
    if (!s_new.have_view) { plat_notify("Kyas MC: ESP has to be ready first.\nWalk, then look around"); return; }
    const float r = 0.01745329252f, sy = sinf(s_new.yaw * r), cy = cosf(s_new.yaw * r), sp = sinf(s_new.pitch * r), cp = cosf(s_new.pitch * r);
    s_cells = 0;
    for (float t = 0.3f; t < 6.0f && s_cells < 32; t += 0.05f) {
        const int32_t c[3] = {ifloor(s_new.eye.x - sy * cp * t), ifloor(s_new.eye.y - sp * t), ifloor(s_new.eye.z + cy * cp * t)};
        if (s_cells && !memcmp(s_cell[s_cells - 1], c, 12)) continue;
        memcpy(s_cell[s_cells++], c, 12);
    }
    s_votes = 0;
    s_learn_from = s_passes;
    s_learning = true;
    plat_notify("Kyas MC: learning this chest,\ngive it half a minute");
}

static void finish_learning() {
    s_learning = false;
    // Nearest block first: what lies behind the chest is not what the player looks at.
    const Vote *best = nullptr;
    for (int i = 0; i < s_votes; i++)
        if (!best || s_vote[i].cell < best->cell || (s_vote[i].cell == best->cell && s_vote[i].off < best->off)) best = &s_vote[i];
    if (!best) { plat_notify("Kyas MC: no chest found there.\nStand close, look at it and try again"); return; }
    T[CHEST_TYPE].vtable = best->vt;
    s_block = (int)best->off;
    ChestFile f{0x31484343, best->off, best->vt - s_base, s_size};
    plat_write_file(CHEST_PATH, &f, sizeof(f), 0);
    plat_notify("Kyas MC: chest learned.\nThe others appear step by step");
}

static void update_shapes(uint64_t now) {
    static uint64_t next, push_since, rest_since;
    if (now < next) return;
    next = now + 100000;
    const Sticks s = pad::sticks();
    const int dx = s.lx - 128, dy = s.ly - 128, d2 = dx * dx + dy * dy;
    if (d2 < 90 * 90 || !push_since) push_since = now;
    if (d2 > 15 * 15 || !rest_since || g_menu_open.load()) rest_since = now;
    int n = 0;
    for (int i = 0; i < s_shapes; i++) {
        Shape p = s_shape[i];
        Box b;
        if (!mem_read(p.addr, &b, sizeof(b)) || !sane(b) || fabsf((b.hi.x - b.lo.x) - (b.hi.z - b.lo.z)) > 0.07f) continue;
        const Vec3 at = foot(b), m = at - p.at;
        const bool walked = m.x * m.x + m.z * m.z > 0.02f * 0.02f;
        if (length(m) > 0.001f) p.moved = now;
        p.at = at;
        if (player_size(b.hi - b.lo)) {
            if (now - push_since > 300000 && p.score < 100) p.score = (int16_t)(p.score + (walked ? 1 : -1));
            if (now - rest_since > 800000 && walked) p.score = (int16_t)(p.score - 2);
            if (p.score < -20) p.score = -20;
        }
        s_shape[n++] = p;
    }
    s_shapes = n;
}

static Kind kind_of(Vec3 s) {
    if (player_size(s)) return Kind::Player;
    if (s.x < 0.3f && s.y < 0.3f) return Kind::Item;
    if ((near(s.x, 0.9f, 0.05f) && s.y < 1.45f) || (near(s.x, 0.6f, 0.05f) && s.y < 1.0f) || s.x > 1.3f) return Kind::Passive;
    return Kind::Hostile;
}

static void put_plain(int n[7]) {
    for (int i = 0; i < s_shapes && s_new.count < MAX_ENTITIES; i++) {
        const Shape &p = s_shape[i];
        Entity e;
        if (p.addr == s_self || !mem_read(p.addr, &e.box, sizeof(Box)) || !sane(e.box)) continue;
        e.kind = kind_of(e.box.hi - e.box.lo);
        // Leftovers of entities that are gone never move again.
        if (e.kind != Kind::Item && (!p.moved || s_now - p.moved > 120000000)) continue;
        e.dist = length(foot(e.box) - s_new.pos);
        if (e.dist > 400 || e.dist < 1.0f || duplicate(e)) continue;
        n[(int)e.kind]++;
        s_new.e[s_new.count++] = e;
    }
}

static void forget_self() {
    s_self = 0;
    s_slots = 0;
    s_have_rot = false;
    s_cand_for = 0;
    s_cands = 0;
    if (s_new.have_pos) { s_new = {}; publish(); }
}

static void tick_plain(uint64_t now) {
    s_now = now;
    update_shapes(now);
    Box me;
    if (s_self && (!mem_read(s_self, &me, sizeof(me)) || !sane(me) || !near(me.hi.x - me.lo.x, 0.6f, 0.05f))) forget_self();

    // The best walker. A rival replaces it only while the view is still unknown.
    static uint64_t next_choice;
    if (!s_have_rot && now >= next_choice) {
        next_choice = now + 500000;
        const Shape *best = nullptr;
        for (int i = 0; i < s_shapes; i++)
            if (s_shape[i].score >= 8 && (!best || s_shape[i].score > best->score)) best = &s_shape[i];
        const Shape *cur = nullptr;
        for (int i = 0; i < s_shapes; i++) if (s_shape[i].addr == s_self) cur = &s_shape[i];
        const bool dead_end = s_self && !s_slots && s_passes > s_slots_since + 2;      // nothing points there: a copy
        if (dead_end) for (int i = 0; i < s_shapes; i++) if (s_shape[i].addr == s_self) s_shape[i].score = -20;
        if (best && (!cur || dead_end || cur->score < best->score - 15) && best->addr != s_self) {
            forget_self();
            s_self = best->addr;
            s_slots_since = s_passes;
        }
    }
    if (!s_self || !mem_read(s_self, &me, sizeof(me))) {
        s_text.store(s_passes ? "walk around with the left stick for a few seconds" : "searching the game's memory");
        return;
    }
    s_new.have_pos = true;
    s_new.pos = foot(me);
    s_new.eye = {s_new.pos.x, s_new.pos.y + (me.hi.y - me.lo.y) * 0.9f, s_new.pos.z};

    if (!s_have_rot && s_slots) {
        for (int i = 0; s_have_rel && i < s_slots && !s_have_rot; i++) {               // known from the last world
            float p, w;
            const uint64_t base = s_slot[i] - 0x1000;
            const Ref f{(uint32_t)(0x1000 + s_rel), true};
            if (read_rot(base, f, p, w) && fabsf(w) > 1e-4f && fabsf(w) < 100000) { s_rot = f; s_view_base = base; s_have_rot = true; }
        }
        if (!s_have_rot && s_passes > s_slots_since + 1) {
            uint64_t base[MAX_SLOTS + 1];
            for (int i = 0; i < s_slots; i++) base[i] = s_slot[i] - 0x1000;
            base[s_slots] = s_self - 0x1000;                                           // older games keep it all in one object
            const uint64_t found = find_view(base, s_slots + 1, s_self, now);
            if (found) {
                s_view_base = found;
                if (s_rot.ptr && found != base[s_slots]) { s_rel = (int64_t)s_rot.off - 0x1000; s_have_rel = true; }
            }
        }
    } else if (!s_have_rot && s_passes > s_slots_since + 1) {
        const uint64_t base = s_self - 0x1000;
        const uint64_t found = find_view(&base, 1, s_self, now);
        if (found) s_view_base = found;
    }
    s_new.have_view = s_have_rot && read_rot(s_view_base, s_rot, s_new.pitch, s_new.yaw);
    if (s_have_rot && !s_new.have_view) { forget_self(); return; }

    if (s_learn_request.exchange(false)) start_learning();
    if (s_learning && s_passes > s_learn_from + 1) finish_learning();
    collect();
    trail();
    publish();
    s_text.store(s_learning ? "learning the chest" : !s_new.have_view ? "look around with the right stick, up and down too" :
                 g_config.esp_chest && !T[CHEST_TYPE].vtable ? "ready. For chests use Learn chest" : "ready");
}

static size_t report_plain(char *out, size_t n, size_t size) {
#define ADD(...) do { if (n < size) { int k = snprintf(out + n, size - n, __VA_ARGS__); if (k > 0) n += (size_t)k; } } while (0)
    int sized = 0, players = 0, best = -99;
    for (int i = 0; i < s_shapes; i++) {
        sized += s_shape[i].sized;
        Box b;
        if (mem_read(s_shape[i].addr, &b, sizeof(b)) && player_size(b.hi - b.lo)) { players++; if (s_shape[i].score > best) best = s_shape[i].score; }
    }
    ADD("shapes=%d sized=%d player_size=%d best_score=%d self=0x%lx slots=%d rel=%ld/%d\n", s_shapes, sized, players, best,
        (unsigned long)s_self, s_slots, (long)s_rel, s_have_rel);
    ADD("chest: vtable=0x%lx off=%d votes=%d\n", (unsigned long)(T[CHEST_TYPE].vtable ? T[CHEST_TYPE].vtable - s_base : 0), s_block, s_votes);
    for (int i = 0; i < s_shapes && i < 40; i++) {
        Box b;
        if (!mem_read(s_shape[i].addr, &b, sizeof(b))) continue;
        ADD(" %d: %.2f x %.2f sized=%d score=%d moved=%d\n", i, (double)(b.hi.x - b.lo.x), (double)(b.hi.y - b.lo.y), s_shape[i].sized,
            s_shape[i].score, s_shape[i].moved != 0);
    }
#undef ADD
    return n;
}
