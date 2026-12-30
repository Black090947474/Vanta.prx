// Part of world.cpp: finding entities without type names.

struct Shape { uint64_t addr, seen, moved; Vec3 at; bool sized; int16_t score; uint64_t owner, vt; uint32_t off; };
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
struct Vote { uint64_t obj, vt; uint32_t off; int cell; };
static Vote     s_vote[1024];
static int      s_votes;
static constexpr int CHEST_TYPE = 3;
static constexpr const char *CHEST_PATH = MC_DIR "mc_chest.bin";
struct ChestFile { uint32_t magic, off; uint64_t rva, size; };

// Learned from the own player: how far behind a table of functions an object keeps the pointer to its
// hitbox. Every other entity is built the same way, so this finds them all, and tells when they are gone.
static constexpr int MAX_LINKS = 4;
static uint32_t s_link[MAX_LINKS];
static int      s_links;
static uint8_t  s_reject[4096];                      // tables that never led to a hitbox
static int      s_owned;

// Learning a chest, second pass: does the candidate's class hold block positions everywhere?
struct Check { uint64_t vt; uint32_t off; int cell, total, ok; };
static Check    s_check[32];
static int      s_checks;
// Voting: who holds the position of a seen block. Walking: whoever follows the player is not a chest.
enum class Learn { Off, Voting, Walking, Checking };
static Learn    s_learn = Learn::Off;
static Vec3     s_learn_at;
static uint64_t s_learn_time;
struct Wrong { uint64_t vt; uint32_t off; };
static Wrong    s_wrong[16];                         // learned before, and the player asked again
static int      s_wrongs;

// The game's own name of an entity ("minecraft:zombie"), found once at the own player.
static int64_t  s_name_rel;  static bool s_have_name;

const char *chest_hint() {
    if (!s_plain || !g_config.esp_chest) return nullptr;
    switch (s_learn) {
    case Learn::Voting:   return "Learn chest: keep looking at the chest";
    case Learn::Walking:  return "Learn chest: now walk 5 blocks away from it";
    case Learn::Checking: return "Learn chest: almost done";
    default:              return T[CHEST_TYPE].vtable ? nullptr : "Chests: look at one, then menu, ESP, Learn chest";
    }
}
void learn_chest() { s_learn_request.store(true); }

static void load_chest() {
    ChestFile f;
    if (plat_read_file(CHEST_PATH, &f, sizeof(f)) != (long)sizeof(f) || f.magic != 0x32484343 || f.size != s_size ||
        f.rva >= s_size || f.off >= 0x200) return;
    T[CHEST_TYPE].vtable = s_base + f.rva;
    s_block = (int)f.off;
}

static bool player_size(Vec3 s) { return near(s.x, 0.6f, 0.03f) && s.y > 1.45f && s.y < 1.85f; }

static void add_shape(uint64_t a, const Box &b, bool sized) {
    for (int i = 0; i < s_shapes; i++)
        if (s_shape[i].addr == a) { s_shape[i].sized |= sized; return; }
    if (s_shapes < MAX_SHAPES) s_shape[s_shapes++] = {a, s_now, 0, foot(b), sized, 0, 0, 0, 0};
}

static void add_owned(uint64_t a, const Box &b, uint64_t owner, uint64_t vt, uint32_t off) {
    int k = 0;
    while (k < s_shapes && s_shape[k].addr != a) k++;
    if (k == s_shapes) {
        if (s_shapes == MAX_SHAPES)                  // these matter more than boxes nobody owns
            for (k = 0; k < MAX_SHAPES && (s_shape[k].owner || s_shape[k].addr == s_self); k++) {}
        if (k == MAX_SHAPES) return;
        if (k == s_shapes) s_shapes++;
        s_shape[k] = {a, s_now, 0, foot(b), false, 0, 0, 0, 0};
    }
    if (!s_shape[k].owner) { s_shape[k].owner = owner; s_shape[k].vt = vt; s_shape[k].off = off; }
}

static bool square(const Box &b) { return fabsf((b.hi.x - b.lo.x) - (b.hi.z - b.lo.z)) < 0.07f; }
static bool centred(const Box &b) { return fabsf(b.lo.x + b.hi.x) < 0.02f && fabsf(b.lo.z + b.hi.z) < 0.02f; }

static bool scan_owners(uint64_t a, size_t n) {
    bool hit = false;
    for (size_t i = 0; i + 8 <= n; i += 8) {
        uint64_t v, p;
        memcpy(&v, s_buf + i, 8);
        if (!in_module(v) || (v & 7)) continue;
        uint8_t &bad = s_reject[(v >> 3 ^ v >> 15) & 4095];
        if (bad >= 40) continue;
        bool found = false;
        for (int k = 0; k < s_links; k++) {
            if (i + s_link[k] + 8 <= n) memcpy(&p, s_buf + i + s_link[k], 8);
            else if (!rd(a + i + s_link[k], p)) continue;
            Box b;
            if (p < 0x10000 || (p & 3) || in_module(p) || !mem_read(p, &b, sizeof(b)) || !sane(b) || !square(b) || centred(b)) continue;
            add_owned(p, b, a + i, v, s_link[k]);
            found = true;
        }
        if (found) { bad = 0; hit = true; }
        else bad++;
    }
    return hit;
}

static void learn_link() {
    const uint64_t slot = s_view_base + 0x1000;
    s_links = 0;
    memset(s_reject, 0, sizeof(s_reject));
    for (uint64_t o = (slot - 8) & ~7ull; o + 0x1000 > slot && s_links < MAX_LINKS; o -= 8) {
        uint64_t vt, fn;
        if (!rd(o, vt)) break;
        if (in_module(vt) && !(vt & 7) && rd(vt, fn) && in_module(fn)) s_link[s_links++] = (uint32_t)(slot - o);
    }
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
        int tables = 0;
        for (uint64_t o = (at - 8) & ~7ull; o + 0x200 > at && s_votes < 1024 && tables < 4; o -= 8) {
            uint64_t vt, fn;
            if (!rd(o, vt)) break;
            if (in_module(vt) && !(vt & 7) && rd(vt, fn) && in_module(fn)) { s_vote[s_votes++] = {o, vt, (uint32_t)(at - o), c}; tables++; }
        }
    }
}

static bool scan_plain(uint64_t a, size_t n, size_t avail) {
    bool hit = scan_boxes(a, n, avail);
    if (s_links) hit |= scan_owners(a, n);
    if (s_self && !s_have_rot)
        for (size_t i = 0; i + 8 <= n; i += 8) {
            uint64_t v;
            memcpy(&v, s_buf + i, 8);
            if (v != s_self || s_slots >= MAX_SLOTS || ours(a + i, &s_self, 8) || ours(a + i, s_shape, sizeof(s_shape))) continue;
            bool have = false;
            for (int k = 0; k < s_slots; k++) have |= s_slot[k] == a + i;
            if (!have && !ours(a + i, s_slot, sizeof(s_slot)) && !ours(a + i, s_buf, sizeof(s_buf))) s_slot[s_slots++] = a + i;
        }
    if (s_learn == Learn::Voting) scan_chest(a, avail);
    for (size_t i = 0; s_learn == Learn::Checking && i + 8 <= n; i += 8) {
        uint64_t v;
        memcpy(&v, s_buf + i, 8);
        if (!in_module(v)) continue;
        for (int k = 0; k < s_checks; k++) {
            int32_t p[3];
            if (s_check[k].vt != v || ours(a + i, s_check, sizeof(s_check)) || ours(a + i, s_vote, sizeof(s_vote)) ||
                !mem_read(a + i + s_check[k].off, p, sizeof(p))) continue;
            s_check[k].total++;
            s_check[k].ok += block_near(p, s_new.pos, 400);
        }
    }
    return hit;
}

static void start_learning() {
    if (!s_new.have_view) { plat_notify("Kyas MC: ESP has to be ready first.\nWalk, then look around"); return; }
    const float r = 0.01745329252f, sy = sinf(s_new.yaw * r), cy = cosf(s_new.yaw * r), sp = sinf(s_new.pitch * r), cp = cosf(s_new.pitch * r);
    s_cells = 0;
    for (float t = 0.5f; t < 6.0f && s_cells < 32; t += 0.05f) {
        const int32_t c[3] = {ifloor(s_new.eye.x - sy * cp * t), ifloor(s_new.eye.y - sp * t), ifloor(s_new.eye.z + cy * cp * t)};
        // The blocks the player stands in: plenty of objects keep his own position.
        if ((float)c[0] < s_new.pos.x + 0.35f && (float)c[0] + 1 > s_new.pos.x - 0.35f && (float)c[2] < s_new.pos.z + 0.35f &&
            (float)c[2] + 1 > s_new.pos.z - 0.35f && (float)c[1] < s_new.pos.y + 2 && (float)c[1] + 1 > s_new.pos.y) continue;
        if (s_cells && !memcmp(s_cell[s_cells - 1], c, 12)) continue;
        memcpy(s_cell[s_cells++], c, 12);
    }
    if (!s_cells) { plat_notify("Kyas MC: look at a chest\nthat is one or two blocks away"); return; }

    // Asked again: either this chest is known already, or the last answer was wrong.
    if (T[CHEST_TYPE].vtable) {
        for (int i = 0; i < s_objs; i++) {
            int32_t p[3];
            if (s_obj[i].type != CHEST_TYPE || !alive(s_obj[i]) || !mem_read(s_obj[i].addr + (uint32_t)s_block, p, 12)) continue;
            for (int c = 0; c < s_cells; c++)
                if (!memcmp(p, s_cell[c], 12)) { plat_notify("Kyas MC: this chest is known already"); return; }
        }
        s_wrong[s_wrongs++ % 16] = {T[CHEST_TYPE].vtable, (uint32_t)s_block};
        T[CHEST_TYPE].vtable = 0;
        s_block = -1;
    }
    s_votes = s_checks = 0;
    s_learn_from = s_passes;
    s_learn_at = s_new.pos;
    s_learn = Learn::Voting;
    plat_notify("Kyas MC: keep looking at the chest,\nabout half a minute");
}

static void learn_failed() {
    s_learn = Learn::Off;
    plat_notify("Kyas MC: no chest found there.\nStand close, look at it and try again");
}

static void start_checking() {
    for (int c = 0; c < s_cells; c++)
        for (int i = 0; i < s_votes && s_checks < 32; i++) {
            const Vote &v = s_vote[i];
            uint64_t vt;
            int32_t p[3];
            if (v.cell != c || !rd(v.obj, vt) || vt != v.vt || !mem_read(v.obj + v.off, p, 12) || memcmp(p, s_cell[c], 12)) continue;
            bool skip = false;
            for (int k = 0; k < s_checks; k++) skip |= s_check[k].vt == v.vt && s_check[k].off == v.off;
            for (int k = 0; k < s_wrongs && k < 16; k++) skip |= s_wrong[k].vt == v.vt && s_wrong[k].off == v.off;
            if (!skip) s_check[s_checks++] = {v.vt, v.off, c, 0, 0};
        }
    if (!s_checks) { learn_failed(); return; }
    s_learn = Learn::Checking;
    s_learn_from = s_passes;
}

static void finish_learning() {
    s_learn = Learn::Off;
    // Nearest block first. In it, a class that exists more than once, and of those the most specific.
    const Check *best = nullptr;
    for (int i = 0; i < s_checks; i++) {
        const Check &c = s_check[i];
        if (!c.ok || c.ok * 10 < c.total * 7) continue;       // this class is not about block positions
        if (!best || c.cell < best->cell) { best = &c; continue; }
        if (c.cell > best->cell) continue;
        const bool many = c.ok > 1, best_many = best->ok > 1;
        if (many != best_many ? many : c.total != best->total ? c.total < best->total : c.off < best->off) best = &c;
    }
    if (!best) { learn_failed(); return; }
    T[CHEST_TYPE].vtable = best->vt;
    s_block = (int)best->off;
    ChestFile f{0x32484343, best->off, best->vt - s_base, s_size};
    plat_write_file(CHEST_PATH, &f, sizeof(f), 0);
    plat_notify("Kyas MC: chest learned. If the wrong things\nare marked, use Learn chest again");
}

static void learn_step(uint64_t now) {
    if (s_learn == Learn::Voting && s_passes > s_learn_from + 1) {
        if (!s_votes) { learn_failed(); return; }
        s_learn = Learn::Walking;
        s_learn_time = now;
        plat_notify("Kyas MC: now walk 5 blocks away\nfrom the chest");
    } else if (s_learn == Learn::Walking) {
        const Vec3 d = s_new.pos - s_learn_at;
        if (d.x * d.x + d.z * d.z > 16) start_checking();
        else if (now - s_learn_time > 120000000) learn_failed();
    } else if (s_learn == Learn::Checking && s_passes > s_learn_from + 1) {
        finish_learning();
    }
}

// ---- Names --------------------------------------------------------------------

// The text of a string object at `a`: inside it when short, behind its pointer when long.
static bool read_id(uint64_t a, char *out, size_t size) {
    static const char lead[] = "minecraft:";
    char t[48];
    uint64_t p;
    bool ok = false;
    for (int way = 0; way < 4 && !ok; way++) {
        const uint64_t at = way == 0 ? a : way == 1 ? (rd(a, p) ? p : 0) : way == 2 ? a - 15 : a - 16;
        ok = at > 0x10000 && (mem_read(at, t, sizeof(t)) || (memset(t, 0, sizeof(t)), mem_read(at, t, 24))) && !memcmp(t, lead, 10);
    }
    if (!ok) return false;
    size_t n = 0;
    for (const char *c = t + 10; c < t + sizeof(t) && ((*c >= 'a' && *c <= 'z') || *c == '_' || (*c >= '0' && *c <= '9')) && n + 1 < size; c++) out[n++] = *c;
    out[n] = 0;
    return n > 1;
}

static void learn_name() {
    const uint64_t slot = s_view_base + 0x1000;
    char id[20];
    for (int64_t rel = -0x1000; rel < 0x2000 && !s_have_name; rel += 8)
        if (read_id(slot + (uint64_t)rel, id, sizeof(id)) && !strcmp(id, "player")) { s_name_rel = rel; s_have_name = true; }
}

static bool one_of(const char *id, const char *const *list) {
    for (; *list; list++) if (!strcmp(id, *list)) return true;
    return false;
}

static bool name_of(const Shape &p, Entity &e) {
    static const char *const passive[] = {"cow", "pig", "sheep", "chicken", "wolf", "cat", "ocelot", "horse", "donkey", "mule", "llama",
        "trader_llama", "rabbit", "villager", "villager_v2", "wandering_trader", "iron_golem", "snow_golem", "fox", "panda", "bee", "goat",
        "axolotl", "frog", "tadpole", "turtle", "parrot", "bat", "squid", "glow_squid", "dolphin", "cod", "salmon", "pufferfish",
        "tropicalfish", "mooshroom", "strider", "camel", "sniffer", "allay", "armadillo", "polar_bear", "happy_ghast", "copper_golem", nullptr};
    static const char *const things[] = {"item", "xp_orb", "arrow", "thrown_trident", "snowball", "egg", "ender_pearl", "tnt", "falling_block",
        "boat", "chest_boat", "minecart", "chest_minecart", "hopper_minecart", "armor_stand", "painting", "leash_knot", "fishing_hook", nullptr};
    char id[20];
    if (!s_have_name || !p.owner || !read_id(p.owner + p.off + (uint64_t)s_name_rel, id, sizeof(id))) return false;
    e.kind = !strcmp(id, "player") ? Kind::Player : one_of(id, passive) ? Kind::Passive : one_of(id, things) ? Kind::Item : Kind::Hostile;
    snprintf(e.name, sizeof(e.name), "%s", !strcmp(id, "villager_v2") ? "villager" : id);
    if (e.name[0] >= 'a' && e.name[0] <= 'z') e.name[0] = (char)(e.name[0] - 32);
    for (char *c = e.name; *c; c++) if (*c == '_') *c = ' ';
    return true;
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
        if (p.owner) {                               // its object is gone or uses another box now
            uint64_t v;
            if (!rd(p.owner, v) || v != p.vt || !rd(p.owner + p.off, v) || v != p.addr) p.owner = 0;
            if (!p.owner && !p.sized && p.addr != s_self) continue;
        }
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
        if (!name_of(p, e)) e.kind = kind_of(e.box.hi - e.box.lo);
        // Leftovers of entities that are gone never move again.
        if (!p.owner && e.kind != Kind::Item && (!p.moved || s_now - p.moved > 120000000)) continue;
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
    for (int i = 0; i < 7; i++) s_counts[i].store(0);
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

    if (s_new.have_view && !s_links && s_rot.ptr && s_view_base != s_self - 0x1000) { learn_link(); learn_name(); }

    if (s_learn_request.exchange(false)) start_learning();
    learn_step(now);
    collect();
    trail();
    publish();
    s_text.store(s_learn != Learn::Off ? "learning the chest" : !s_new.have_view ? "look around with the right stick, up and down too" :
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
    s_owned = 0;
    for (int i = 0; i < s_shapes; i++) s_owned += s_shape[i].owner != 0;
    ADD("links=%d (0x%x 0x%x 0x%x 0x%x) owned=%d\n", s_links, s_link[0], s_link[1], s_link[2], s_link[3], s_owned);
    ADD("name: found=%d rel=%ld  learn=%d wrong=%d votes=%d\n", s_have_name, (long)s_name_rel, (int)s_learn, s_wrongs, s_votes);
    float around[12];
    if (s_self && mem_read(s_self - 8, around, sizeof(around)))
        for (int i = 6; i < 12; i++) ADD("%s%.3f", i == 6 ? "behind own box: " : " ", (double)around[i]);
    ADD("\n");
    for (int i = 0; i < s_checks; i++)
        ADD(" chest candidate: vtable=0x%lx off=0x%x cell=%d ok=%d/%d\n", (unsigned long)(s_check[i].vt - s_base), s_check[i].off,
            s_check[i].cell, s_check[i].ok, s_check[i].total);
    ADD("chest: vtable=0x%lx off=%d votes=%d\n", (unsigned long)(T[CHEST_TYPE].vtable ? T[CHEST_TYPE].vtable - s_base : 0), s_block, s_votes);
    for (int i = 0; i < s_shapes && i < 40; i++) {
        Box b;
        if (!mem_read(s_shape[i].addr, &b, sizeof(b))) continue;
        Entity e;
        if (name_of(s_shape[i], e)) ADD(" [%s]", e.name);
        ADD(" %d: %.2f x %.2f sized=%d score=%d moved=%d owner=%d vt=0x%lx\n", i, (double)(b.hi.x - b.lo.x), (double)(b.hi.y - b.lo.y), s_shape[i].sized,
            s_shape[i].score, s_shape[i].moved != 0, s_shape[i].owner != 0, (unsigned long)(s_shape[i].vt ? s_shape[i].vt - s_base : 0));
    }
#undef ADD
    return n;
}
