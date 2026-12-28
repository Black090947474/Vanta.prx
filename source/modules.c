/* modules.c - feature table, availability, menu navigation */
#include <stdio.h>
#include <string.h>
#include "vanta.h"

#define PAD_R3    0x0004u
#define PAD_UP    0x0010u
#define PAD_RIGHT 0x0020u
#define PAD_DOWN  0x0040u
#define PAD_LEFT  0x0080u
#define PAD_L1    0x0400u
#define PAD_R1    0x0800u
#define PAD_CROSS 0x4000u
#define PAD_R2    0x0200u
#define PAD_CLICK (PAD_CROSS | PAD_R2)
#define PTR_SPEED 520.0f    /* UI units per second at full tilt */
#define DEAD_ZONE 0.16f
#define PAD_REPEATS (PAD_UP | PAD_DOWN | PAD_LEFT | PAD_RIGHT | PAD_L1 | PAD_R1)

const char *const g_panel_names[PANEL_COUNT] = {
    "Combat", "Chat", "Movement", "Extras", "Player", "ESP", "Render", "Color", "World",
    "Xray Blocks", "Hub"
};

const int8_t g_layout[6][3] = {
    { PANEL_COMBAT, PANEL_CHAT, -1 }, { PANEL_MOVEMENT, PANEL_EXTRAS, -1 },
    { PANEL_PLAYER, PANEL_ESP, -1 },  { PANEL_RENDER, PANEL_COLOR, -1 },
    { PANEL_WORLD, PANEL_XRAY, -1 },  { PANEL_HUB, -1, -1 }
};

#define TOG(id, p, n, d)                 [id] = { n, d, p, KIND_TOGGLE, 0, 0, 1, 1 }
#define TOGON(id, p, n, d)               [id] = { n, d, p, KIND_TOGGLE, 1, 0, 1, 1 }
#define NUM(id, p, n, d, k, def, lo, hi, st) [id] = { n, d, p, k, def, lo, hi, st }

const module_def_t g_modules[M_COUNT] = {
    TOG(M_KILLAURA, PANEL_COMBAT, "Kill Aura", "aims at and attacks the nearest target"),
    NUM(M_AURA_RANGE, PANEL_COMBAT, "Aura Range", "target distance in blocks", KIND_TENTHS, 35, 10, 70, 5),
    TOG(M_AIMBOT, PANEL_COMBAT, "Click Aimbot", "aims at the nearest target while R2 is held"),
    TOG(M_CRITICALS, PANEL_COMBAT, "Criticals", "jumps while R2 is held so hits land falling"),
    TOG(M_AUTOCLICK, PANEL_COMBAT, "Autoclick R2", "clicks while R2 is held"),
    NUM(M_CPS, PANEL_COMBAT, "CPS", "clicks per second", KIND_INT, 10, CPS_MIN, CPS_MAX, 1),
    TOG(M_REACH, PANEL_COMBAT, "Reach", "overrides the attack distance"),
    NUM(M_REACH_DIST, PANEL_COMBAT, "Reach Dist", "attack distance in blocks", KIND_TENTHS, REACH_MIN, REACH_MIN, REACH_MAX, 5),
    TOG(M_ANTIKNOCKBACK, PANEL_COMBAT, "Anti Knockback", "ignores knockback"),
    TOG(M_AUTODISCONNECT, PANEL_COMBAT, "Auto Disconnect", "leaves at low health"),
    TOG(M_PROJECTILES, PANEL_COMBAT, "Projectiles", "shows the flight path"),
    TOG(M_AUTOARMOR, PANEL_COMBAT, "Auto Armor", "equips the best armor"),
    TOG(M_AUTOSOUP, PANEL_COMBAT, "Auto Soup", "eats soup at low health"),

    TOG(M_ANTICENSOR, PANEL_CHAT, "Anti Censor", "bypasses the chat filter"),
    TOG(M_DOLANSPEAK, PANEL_CHAT, "Dolan Speak", "garbles your messages"),
    TOG(M_AUTOACCEPT, PANEL_CHAT, "Auto Accept", "accepts teleport requests"),

    TOG(M_NOFALL, PANEL_MOVEMENT, "NoFall", "resets the fall distance"),
    TOG(M_SPRINT, PANEL_MOVEMENT, "Sprint", "holds L3 while you walk forward"),
    TOG(M_FLIGHT, PANEL_MOVEMENT, "Flight", "fly in survival"),
    TOG(M_DOLPHIN, PANEL_MOVEMENT, "Dolphin", "swims up automatically"),
    TOG(M_GLIDE, PANEL_MOVEMENT, "Glide", "falls slowly"),
    TOG(M_SNEAK, PANEL_MOVEMENT, "Sneak", "holds the sneak button (O)"),
    TOG(M_SPIDER, PANEL_MOVEMENT, "Spider", "climbs walls"),
    TOG(M_FASTLADDER, PANEL_MOVEMENT, "Fast Ladder", "climbs ladders faster"),
    TOG(M_STEP, PANEL_MOVEMENT, "Step", "walks up full blocks"),
    TOG(M_NOSLOWDOWN, PANEL_MOVEMENT, "No Slowdown", "no slowdown while using items"),

    TOG(M_AUTOBUILD, PANEL_EXTRAS, "Auto Build", "places a pattern"),
    TOG(M_INVHELPER, PANEL_EXTRAS, "Inventory Helper", "sorts the inventory"),
    TOG(M_JUMPPREDICT, PANEL_EXTRAS, "Jump Prediction", "shows where you land"),
    TOG(M_BOWAIMBOT, PANEL_EXTRAS, "Bow Aimbot", "aims with arrow drop while L2 is held"),
    TOG(M_AUTOPOTION, PANEL_EXTRAS, "Auto Potion", "drinks potions at low health"),

    TOG(M_AUTOTOOL, PANEL_PLAYER, "Auto Tool", "switches to the best tool"),
    TOG(M_RESPAWN, PANEL_PLAYER, "Respawn", "respawns instantly"),
    TOG(M_SPEEDMINE, PANEL_PLAYER, "Speedmine", "mines faster"),
    TOG(M_AUTOFISH, PANEL_PLAYER, "Auto Fish", "reels in and recasts"),
    TOG(M_DERP, PANEL_PLAYER, "Derp", "spins your head for others"),
    TOG(M_FREECAM, PANEL_PLAYER, "Freecam", "detaches the camera"),
    TOG(M_FASTPLACE, PANEL_PLAYER, "Fast Place", "clicks L2 while it is held, uses CPS"),
    TOG(M_TIMER, PANEL_PLAYER, "Timer", "changes the game speed"),

    TOG(M_ESP_PLAYER, PANEL_ESP, "Player ESP", "boxes around players"),
    TOG(M_ESP_HOSTILE, PANEL_ESP, "Hostile ESP", "boxes around hostile mobs"),
    TOG(M_ESP_PASSIVE, PANEL_ESP, "Passive ESP", "boxes around passive mobs"),
    TOG(M_ESP_ITEM, PANEL_ESP, "Item ESP", "boxes around dropped items"),
    TOG(M_ESP_CHEST, PANEL_ESP, "Chest ESP", "markers on chests"),
    TOG(M_HITBOX, PANEL_ESP, "Hitboxes", "3D boxes for enabled ESP"),
    TOGON(M_THROUGHWALLS, PANEL_ESP, "Through Walls", "off: only visible targets"),

    TOG(M_BRIGHT, PANEL_RENDER, "Bright", "full brightness"),
    TOG(M_TRACER, PANEL_RENDER, "Tracer", "lines to enabled ESP targets"),
    TOG(M_BREADCRUMB, PANEL_RENDER, "Breadcrumb", "draws the path you walked"),
    TOG(M_NAMETAGS, PANEL_RENDER, "Nametags", "names and distance on ESP targets"),
    TOG(M_WIREFRAME, PANEL_RENDER, "Wireframe", "renders the world as lines"),
    TOG(M_STATUSHUD, PANEL_RENDER, "Status HUD", "lists active features on screen"),
    TOG(M_COORDS, PANEL_RENDER, "Coordinates", "shows your position"),

    NUM(M_RED, PANEL_COLOR, "Red", "menu color", KIND_INT, 124, 0, 255, 5),
    NUM(M_GREEN, PANEL_COLOR, "Green", "menu color", KIND_INT, 77, 0, 255, 5),
    NUM(M_BLUE, PANEL_COLOR, "Blue", "menu color", KIND_INT, 204, 0, 255, 5),
    NUM(M_RANDOM, PANEL_COLOR, "Random", "picks a random color", KIND_ACTION, 0, 0, 0, 0),
    NUM(M_RESET, PANEL_COLOR, "Reset", "restores the default color", KIND_ACTION, 0, 0, 0, 0),

    TOG(M_XRAY, PANEL_WORLD, "Xray", "hides everything but selected blocks"),
    TOG(M_AUTOSIGN, PANEL_WORLD, "Auto Sign", "fills in signs"),
    TOG(M_NUKER, PANEL_WORLD, "Nuker", "breaks blocks around you"),
    TOG(M_AUTOFARM, PANEL_WORLD, "Auto Farm", "harvests and replants"),
    TOG(M_CHESTSTEALER, PANEL_WORLD, "Chest Stealer", "takes everything from a chest"),
    TOG(M_VEHICLE1HIT, PANEL_WORLD, "Vehicle 1-Hit", "breaks vehicles in one hit"),
    TOG(M_MCFRIENDS, PANEL_WORLD, "Click Friends", "marks a player as friend"),
    TOG(M_CHESTXPLODER, PANEL_WORLD, "Chest Xploder", "breaks chests around you"),
    TOG(M_FORCEDAY, PANEL_WORLD, "Force Day", "locks the time to noon"),

    TOGON(M_X_DIAMOND, PANEL_XRAY, "Diamond", "show in Xray"),
    TOGON(M_X_EMERALD, PANEL_XRAY, "Emerald", "show in Xray"),
    TOG(M_X_GOLD, PANEL_XRAY, "Gold", "show in Xray"),
    TOG(M_X_IRON, PANEL_XRAY, "Iron", "show in Xray"),
    TOG(M_X_REDSTONE, PANEL_XRAY, "Redstone", "show in Xray"),
    TOG(M_X_LAPIS, PANEL_XRAY, "Lapis", "show in Xray"),
    TOG(M_X_COPPER, PANEL_XRAY, "Copper", "show in Xray"),
    TOG(M_X_COAL, PANEL_XRAY, "Coal", "show in Xray"),
    TOGON(M_X_DEBRIS, PANEL_XRAY, "Ancient Debris", "show in Xray"),

    TOGON(M_SHOW_COMBAT, PANEL_HUB, "Combat", "show this panel"),
    TOGON(M_SHOW_CHAT, PANEL_HUB, "Chat", "show this panel"),
    TOGON(M_SHOW_MOVEMENT, PANEL_HUB, "Movement", "show this panel"),
    TOGON(M_SHOW_EXTRAS, PANEL_HUB, "Extras", "show this panel"),
    TOGON(M_SHOW_PLAYER, PANEL_HUB, "Player", "show this panel"),
    TOGON(M_SHOW_ESP, PANEL_HUB, "ESP", "show this panel"),
    TOGON(M_SHOW_RENDER, PANEL_HUB, "Render", "show this panel"),
    TOGON(M_SHOW_COLOR, PANEL_HUB, "Color", "show this panel"),
    TOGON(M_SHOW_WORLD, PANEL_HUB, "World", "show this panel"),
    TOGON(M_SHOW_XRAY, PANEL_HUB, "Xray Blocks", "show this panel"),
    TOG(M_TEAMMODE, PANEL_HUB, "Team Mode", "ignores your own team"),
    TOG(M_MODPRIORITY, PANEL_HUB, "Mod Priority", "orders features that aim"),
};

void modules_defaults(vanta_state_t *st) {
    for (int i = 0; i < M_COUNT; i++)
        st->value[i] = g_modules[i].def;
    st->cursor = M_AUTOCLICK;
    st->drag = -1;
    atomic_store(&st->ui_w, 960);
    atomic_store(&st->ui_h, 540);
}

int panel_visible(const vanta_state_t *st, int panel) {
    return panel == PANEL_HUB || st->value[M_SHOW_COMBAT + panel];
}

int module_available(const vanta_state_t *st, int id) {
    const vanta_offsets_t *o = &st->offsets;
    int panel = g_modules[id].panel;

    if (panel == PANEL_COLOR || (panel == PANEL_HUB && id < M_TEAMMODE) || id == M_STATUSHUD)
        return 1;

    int me    = st->module.base && offset_valid(o->local_player_ptr) && offset_valid(o->entity_pos);
    int ents  = me && offset_valid(o->entity_list_ptr) && offset_valid(o->entity_count_off) &&
                offset_valid(o->entity_type_id);
    int view  = st->module.base && offset_valid(o->view_matrix_ptr);
    int angle = ents && offset_valid(o->player_yaw) && offset_valid(o->player_pitch);
    int pad   = atomic_load(&st->pad_hooked);

    switch (id) {
        case M_AUTOCLICK: case M_FASTPLACE: case M_CPS: case M_CRITICALS: case M_SPRINT: case M_SNEAK:
            return pad;
        case M_KILLAURA: case M_AURA_RANGE: case M_AIMBOT: case M_BOWAIMBOT:
            return pad && angle;
        case M_ESP_PLAYER: case M_ESP_HOSTILE: case M_ESP_PASSIVE: case M_ESP_ITEM:
        case M_TRACER: case M_NAMETAGS:
            return ents && view;
        case M_HITBOX:       return ents && view && offset_valid(o->entity_aabb);
        case M_THROUGHWALLS: return ents && view && offset_valid(o->entity_visible);
        case M_ESP_CHEST:
            return me && view && offset_valid(o->block_entity_list_ptr) &&
                   offset_valid(o->block_entity_pos) && offset_valid(o->block_entity_type);
        case M_BREADCRUMB:   return me && view;
        case M_COORDS:       return me;
        case M_REACH: case M_REACH_DIST:
            return st->module.base && offset_valid(o->reach_ptr);
        case M_NOFALL:
            if (st->module.base && offset_valid(o->local_player_ptr) && offset_valid(o->fall_distance))
                return 1;
            break;
        case M_FORCEDAY:
            if (st->module.base && offset_valid(o->day_time_ptr))
                return 1;
            break;
        default:
            break;
    }
    /* Everything else only exists as a verified patch from vanta.ini. */
    int found = 0;
    for (int i = 0; i < st->patch_count; i++) {
        if (st->patches[i].module != id)
            continue;
        if (!st->patches[i].valid)
            return 0;
        found = 1;
    }
    return found;
}

int module_active(const vanta_state_t *st, int id) {
    return g_modules[id].kind == KIND_TOGGLE && st->value[id] && module_available(st, id);
}

void module_format(const vanta_state_t *st, int id, char *out, size_t size) {
    int v = st->value[id];
    switch (g_modules[id].kind) {
        case KIND_INT:    snprintf(out, size, "%d", v); break;
        case KIND_TENTHS: snprintf(out, size, "%d.%d", v / 10, v % 10); break;
        case KIND_ACTION: snprintf(out, size, "press X"); break;
        default:          snprintf(out, size, "%s", v ? "ON" : "OFF"); break;
    }
}

uint32_t theme_accent(const vanta_state_t *st) {
    return 0xFF000000u | (uint32_t)st->value[M_RED] << 16 |
           (uint32_t)st->value[M_GREEN] << 8 | (uint32_t)st->value[M_BLUE];
}

void menu_text(vanta_state_t *st, char *out, size_t size) {
    if (!st->menu_open) {
        snprintf(out, size, "Vanta menu closed");
        return;
    }
    char v[16];
    int id = st->cursor, ok = module_available(st, id);
    module_format(st, id, v, sizeof(v));
    char codes[64];
    overlay_codes(codes, sizeof(codes));
    snprintf(out, size, "%s > %s: %s\nPanel off: %s\nM%d %s", g_panel_names[g_modules[id].panel],
             g_modules[id].name, ok ? v : "LOCKED",
             overlay_status_text(atomic_load(&st->overlay_status)),
             atomic_load(&st->modules_seen), codes);
}

/* ---- Navigation ---------------------------------------------------- */

static int column_items(const vanta_state_t *st, int col, int *out) {
    int n = 0;
    for (int k = 0; k < 3 && g_layout[col][k] >= 0; k++) {
        if (!panel_visible(st, g_layout[col][k]))
            continue;
        for (int id = 0; id < M_COUNT; id++)
            if (g_modules[id].panel == g_layout[col][k])
                out[n++] = id;
    }
    return n;
}

static void navigate(vanta_state_t *st, int dx, int dy) {
    int list[M_COUNT], n = 0, col = 0, pos = 0;
    for (col = 0; col < 6; col++) {
        n = column_items(st, col, list);
        for (pos = 0; pos < n && list[pos] != st->cursor; pos++) {}
        if (pos < n)
            break;
    }
    if (col == 6) {
        st->cursor = M_SHOW_COMBAT;
        return;
    }
    if (dy) {
        /* As notifications, stepping through locked entries is only noise. */
        for (int i = 0; i < n; i++) {
            pos = (pos + dy + n) % n;
            if (!st->text_only || module_available(st, list[pos]))
                break;
        }
        st->cursor = list[pos];
        return;
    }
    for (int i = 0; i < 6; i++) {
        col = (col + dx + 6) % 6;
        n = column_items(st, col, list);
        if (!n)
            continue;
        if (!st->text_only) {
            st->cursor = list[pos < n ? pos : n - 1];
            return;
        }
        for (int k = 0; k < n; k++)
            if (module_available(st, list[k])) {
                st->cursor = list[k];
                return;
            }
    }
}

static void activate(vanta_state_t *st, int id, uint64_t now) {
    if (g_modules[id].kind == KIND_TOGGLE) {
        st->value[id] = !st->value[id];
    } else if (id == M_RESET) {
        for (int i = M_RED; i <= M_BLUE; i++)
            st->value[i] = g_modules[i].def;
    } else if (id == M_RANDOM) {
        uint64_t r = now * 0x9E3779B97F4A7C15ull;
        for (int i = M_RED; i <= M_BLUE; i++, r = (r ^ r >> 29) * 0xBF58476D1CE4E5B9ull)
            st->value[i] = 40 + (int)(r >> 40) % 216;
    }
}

/* ---- Geometry -------------------------------------------------------- */

/* Top-left corner of a module row, 0 when its panel is hidden. */
int menu_row_pos(const vanta_state_t *st, int id, ui_pos_t *out) {
    int x = (atomic_load(&st->ui_w) - UI_TOTAL_W) / 2;
    for (int col = 0; col < 6; col++, x += UI_COL_W + UI_GAP) {
        int y = atomic_load(&st->ui_h) / 12;
        for (int k = 0; k < 3 && g_layout[col][k] >= 0; k++) {
            int panel = g_layout[col][k];
            if (!panel_visible(st, panel))
                continue;
            y += UI_HEAD;
            for (int i = 0; i < M_COUNT; i++) {
                if (g_modules[i].panel != panel)
                    continue;
                if (i == id) {
                    *out = (ui_pos_t){ x, y };
                    return 1;
                }
                y += UI_ROW;
            }
            y += UI_GAP;
        }
    }
    return 0;
}

int menu_hit(const vanta_state_t *st, float x, float y) {
    for (int id = 0; id < M_COUNT; id++) {
        ui_pos_t p;
        if (menu_row_pos(st, id, &p) && x >= (float)p.x && x < (float)(p.x + UI_COL_W) &&
            y >= (float)p.y && y < (float)(p.y + UI_ROW))
            return id;
    }
    return -1;
}

/* Put the crosshair on the current module. */
static void pointer_snap(vanta_state_t *st) {
    ui_pos_t p;
    if (!menu_row_pos(st, st->cursor, &p)) {
        st->cursor = M_SHOW_COMBAT;
        menu_row_pos(st, st->cursor, &p);
    }
    st->ptr_x = (float)p.x + UI_COL_W / 2.0f;
    st->ptr_y = (float)p.y + UI_ROW / 2.0f;
    st->snap_w = atomic_load(&st->ui_w);
    st->snap_h = atomic_load(&st->ui_h);
    st->hover = 1;
}

static float axis(uint8_t v) {
    float f = ((float)v - 128.0f) / 127.0f;
    float m = f < 0 ? -f : f;
    if (m < DEAD_ZONE)
        return 0.0f;
    m = (m - DEAD_ZONE) / (1.0f - DEAD_ZONE);
    if (m > 1.0f) m = 1.0f;
    m *= m;                     /* slow near the centre for precise aiming */
    return f < 0 ? -m : m;
}

static float bigger(float a, float b) {
    return (a < 0 ? -a : a) >= (b < 0 ? -b : b) ? a : b;
}

static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

/* Either stick moves the crosshair. */
static void pointer_move(vanta_state_t *st, const pad_input_t *in, uint64_t now) {
    float dt = (float)(now - st->ptr_time) / 1000000.0f;
    st->ptr_time = now;
    if (dt > 0.05f) dt = 0.05f;
    float dx = bigger(axis(in->lx), axis(in->rx)), dy = bigger(axis(in->ly), axis(in->ry));
    if (dx == 0.0f && dy == 0.0f)
        return;
    st->ptr_x = clampf(st->ptr_x + dx * PTR_SPEED * dt, 0.0f, (float)(atomic_load(&st->ui_w) - 1));
    st->ptr_y = clampf(st->ptr_y + dy * PTR_SPEED * dt, 0.0f, (float)(atomic_load(&st->ui_h) - 1));
}

static int is_slider(int id) {
    return g_modules[id].kind == KIND_INT || g_modules[id].kind == KIND_TENTHS;
}

static int slider_drag(vanta_state_t *st, int id) {
    const module_def_t *m = &g_modules[id];
    ui_pos_t p;
    if (!menu_row_pos(st, id, &p))
        return 0;
    float f = clampf((st->ptr_x - (float)p.x - 2.0f) / (float)(UI_COL_W - 4), 0.0f, 1.0f);
    int steps = (int)(f * (float)(m->max - m->min) / (float)m->step + 0.5f);
    int v = m->min + steps * m->step;
    if (v > m->max) v = m->max;
    if (v == st->value[id])
        return 0;
    st->value[id] = v;
    return 1;
}

/* R3 opens and closes. The crosshair selects, X or R2 clicks. D-pad and L1/R1
 * still work, which is what the notification fallback relies on. */
void menu_update(vanta_state_t *st, const pad_input_t *in, uint64_t now) {
    const uint32_t buttons = in->buttons;
    uint32_t pressed = buttons & ~st->prev_buttons, held = buttons & PAD_REPEATS;
    if (held && (held & ~st->prev_buttons)) {
        st->repeat_at = now + 400000;
    } else if (held && held == (st->prev_buttons & PAD_REPEATS) && now >= st->repeat_at) {
        pressed |= held;
        st->repeat_at = now + 70000;
    }
    st->prev_buttons = buttons;

    if (pressed & PAD_R3) {
        st->menu_open = !st->menu_open;
        st->drag = -1;
        st->ptr_time = st->opened_us = now;
        if (st->menu_open)
            pointer_snap(st);
        atomic_fetch_add(&st->revision, 1);
        return;
    }
    if (!st->menu_open)
        return;

    int changed = 0;
    if (st->snap_w != atomic_load(&st->ui_w) || st->snap_h != atomic_load(&st->ui_h))
        pointer_snap(st);               /* the real screen size became known */
    if (!st->text_only)                 /* an invisible crosshair would only confuse */
        pointer_move(st, in, now);
    else
        st->ptr_time = now;

    if (!(buttons & PAD_CLICK))
        st->drag = -1;
    if (st->drag >= 0) {
        if (slider_drag(st, st->drag))
            atomic_fetch_add(&st->revision, 1);
        return;
    }

    if (pressed & (PAD_UP | PAD_DOWN | PAD_LEFT | PAD_RIGHT)) {
        navigate(st, (pressed & PAD_RIGHT) ? 1 : (pressed & PAD_LEFT) ? -1 : 0,
                 (pressed & PAD_DOWN) ? 1 : (pressed & PAD_UP) ? -1 : 0);
        pointer_snap(st);
        atomic_fetch_add(&st->revision, 1);
        return;
    }

    int id = st->text_only ? st->cursor : menu_hit(st, st->ptr_x, st->ptr_y);
    st->hover = id >= 0;
    if (id < 0)
        return;
    if (id != st->cursor) {
        st->cursor = id;
        changed = 1;
    }
    if (pressed & PAD_CLICK) {
        changed = 1;
        if (module_available(st, id)) {
            if (is_slider(id)) {
                if (!st->text_only) {
                    st->drag = id;
                    slider_drag(st, id);
                }
            } else {
                activate(st, id, now);
            }
        }
    } else if (pressed & (PAD_L1 | PAD_R1)) {
        const module_def_t *m = &g_modules[id];
        changed = 1;
        if (module_available(st, id) && is_slider(id)) {
            int v = st->value[id] + ((pressed & PAD_R1) ? m->step : -m->step);
            st->value[id] = v < m->min ? m->min : v > m->max ? m->max : v;
        }
    }
    if (changed)
        atomic_fetch_add(&st->revision, 1);
}
