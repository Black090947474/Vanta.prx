/*
 * menu.c - Menu model, input handling and rendering.
 * R3 opens/closes, D-pad up/down selects, X toggles, left/right changes values.
 */
#include <stdio.h>
#include <string.h>
#include "vanta.h"

#define PAD_R3    0x0004u
#define PAD_UP    0x0010u
#define PAD_RIGHT 0x0020u
#define PAD_DOWN  0x0040u
#define PAD_LEFT  0x0080u
#define PAD_CROSS 0x4000u

typedef enum { ITEM_TOGGLE, ITEM_INT, ITEM_TENTHS } item_kind_t;

typedef struct {
    const char *name;
    const char *desc;
    size_t      field;          /* int inside vanta_features_t */
    item_kind_t kind;
    int         min, max, step; /* value items only */
} menu_item_t;

#define F(x) offsetof(vanta_features_t, x)

static const menu_item_t items[MENU_ITEM_COUNT] = {
    [MI_AUTOCLICK]  = { "Autoclick R2",  "Clicks while R2 is held",     F(autoclick),     ITEM_TOGGLE, 0, 0, 0 },
    [MI_AUTOPLACE]  = { "Autoclick L2",  "Clicks while L2 is held",     F(autoplace),     ITEM_TOGGLE, 0, 0, 0 },
    [MI_CPS]        = { "CPS",           "Left/Right: clicks per sec",  F(cps),           ITEM_INT, CPS_MIN, CPS_MAX, 1 },
    [MI_PLAYER]     = { "Player ESP",    "Boxes around players",        F(player_esp),    ITEM_TOGGLE, 0, 0, 0 },
    [MI_HOSTILE]    = { "Hostile ESP",   "Boxes around hostile mobs",   F(hostile_esp),   ITEM_TOGGLE, 0, 0, 0 },
    [MI_PASSIVE]    = { "Passive ESP",   "Boxes around passive mobs",   F(passive_esp),   ITEM_TOGGLE, 0, 0, 0 },
    [MI_ITEM]       = { "Item ESP",      "Boxes around dropped items",  F(item_esp),      ITEM_TOGGLE, 0, 0, 0 },
    [MI_CHEST]      = { "Chest ESP",     "Markers on chests",           F(chest_esp),     ITEM_TOGGLE, 0, 0, 0 },
    [MI_HITBOX]     = { "Hitboxes",      "3D boxes for enabled ESP",    F(hitboxes),      ITEM_TOGGLE, 0, 0, 0 },
    [MI_WALLHACK]   = { "Through Walls", "Off: only visible targets",   F(through_walls), ITEM_TOGGLE, 0, 0, 0 },
    [MI_TRACER]     = { "Tracers",       "Lines to enabled ESP",        F(tracers),       ITEM_TOGGLE, 0, 0, 0 },
    [MI_COORDS]     = { "Coordinates",   "XYZ position display",        F(coord_hud),     ITEM_TOGGLE, 0, 0, 0 },
    [MI_REACH]      = { "Reach",         "Overrides attack reach",      F(reach),         ITEM_TOGGLE, 0, 0, 0 },
    [MI_REACH_DIST] = { "Reach Blocks",  "Left/Right: distance",        F(reach_tenths),  ITEM_TENTHS, REACH_MIN, REACH_MAX, 5 },
    [MI_NOFALL]     = { "No Fall DMG",   "Resets fall distance",        F(no_fall_damage),ITEM_TOGGLE, 0, 0, 0 },
    [MI_DAY]        = { "Force Day",     "Locks time to noon",          F(force_day),     ITEM_TOGGLE, 0, 0, 0 },
};

static int *item_value(vanta_state_t *st, int i) {
    return (int *)((char *)&st->features + items[i].field);
}

/* An item is usable only when everything it depends on is known. */
int menu_item_available(const vanta_state_t *st, int item) {
    const vanta_offsets_t *o = &st->offsets;

    if (item == MI_AUTOCLICK || item == MI_AUTOPLACE || item == MI_CPS)
        return atomic_load(&st->pad_hooked);
    if (!st->module.base)
        return 0;

#ifdef VANTA_OVERLAY
    int draw = st->fb.ready;
#else
    int draw = 0; /* drawing needs the overlay build */
#endif
    int view = draw && offset_valid(o->view_matrix_ptr);
    int ents = view && offset_valid(o->entity_list_ptr) && offset_valid(o->entity_count_off) &&
               offset_valid(o->entity_pos) && offset_valid(o->entity_type_id);

    switch (item) {
        case MI_PLAYER: case MI_HOSTILE: case MI_PASSIVE: case MI_ITEM: case MI_TRACER:
            return ents;
        case MI_HITBOX:   return ents && offset_valid(o->entity_aabb);
        case MI_WALLHACK: return ents && offset_valid(o->entity_visible);
        case MI_CHEST:
            return view && offset_valid(o->block_entity_list_ptr) &&
                   offset_valid(o->block_entity_pos) && offset_valid(o->block_entity_type);
        case MI_COORDS:
            return draw && offset_valid(o->local_player_ptr) && offset_valid(o->entity_pos);
        case MI_REACH: case MI_REACH_DIST:
            return offset_valid(o->reach_ptr);
        case MI_NOFALL:
            return offset_valid(o->local_player_ptr) && offset_valid(o->fall_distance);
        case MI_DAY:
            return offset_valid(o->day_time_ptr);
        default:
            return 0;
    }
}

static void item_format(vanta_state_t *st, int i, char *out, size_t size) {
    int v = *item_value(st, i);
    if (!menu_item_available(st, i))         snprintf(out, size, "N/A");
    else if (items[i].kind == ITEM_INT)      snprintf(out, size, "%d", v);
    else if (items[i].kind == ITEM_TENTHS)   snprintf(out, size, "%d.%d", v / 10, v % 10);
    else                                     snprintf(out, size, "%s", v ? "ON" : "OFF");
}

void menu_text(vanta_state_t *st, char *out, size_t size) {
    if (st->menu.state != MENU_OPEN) {
        snprintf(out, size, "Vanta menu closed");
        return;
    }
    char val[16];
    int i = st->menu.cursor;
    item_format(st, i, val, sizeof(val));
    snprintf(out, size, "VANTA %d/%d\n> %s: %s\n%s", i + 1, MENU_ITEM_COUNT, items[i].name, val,
             menu_item_available(st, i) ? items[i].desc : "Not available in this build");
}

void menu_update(vanta_state_t *st, uint32_t buttons) {
    menu_ctx_t *m = &st->menu;
    uint32_t pressed = buttons & ~m->prev_buttons;
    m->prev_buttons = buttons;

    if (pressed & PAD_R3) {
        m->state = (m->state == MENU_OPEN) ? MENU_CLOSED : MENU_OPEN;
        atomic_fetch_add(&m->revision, 1);
        return;
    }
    if (m->state != MENU_OPEN)
        return;

    int changed = 0;
    if (pressed & PAD_UP) {
        m->cursor = (m->cursor + MENU_ITEM_COUNT - 1) % MENU_ITEM_COUNT;
        changed = 1;
    } else if (pressed & PAD_DOWN) {
        m->cursor = (m->cursor + 1) % MENU_ITEM_COUNT;
        changed = 1;
    } else if (pressed & (PAD_CROSS | PAD_LEFT | PAD_RIGHT)) {
        const menu_item_t *it = &items[m->cursor];
        int *v = item_value(st, m->cursor);
        changed = 1; /* also repeats the "not available" message */
        if (menu_item_available(st, m->cursor)) {
            if (it->kind == ITEM_TOGGLE) {
                if (pressed & PAD_CROSS) *v = !*v;
            } else if (pressed & (PAD_LEFT | PAD_RIGHT)) {
                int n = *v + ((pressed & PAD_RIGHT) ? it->step : -it->step);
                *v = n < it->min ? it->min : n > it->max ? it->max : n;
            }
        }
    }
    if (changed)
        atomic_fetch_add(&m->revision, 1);
}

void menu_render(vanta_state_t *st, uint32_t *fb) {
    if (st->menu.state != MENU_OPEN || !fb || !st->fb.ready)
        return;

    const int sw = st->fb.width, sh = st->fb.height, pitch = st->fb.pitch;
    const int item_h = CHAR_H + 8, head_h = CHAR_H + 16;
    const int w = 340, h = head_h + MENU_ITEM_COUNT * item_h + 8;
    const int x = (sw - w) / 2, y = (sh - h) / 2;

    draw_filled_rect_alpha(fb, pitch, x, y, w, h, CLR_MENU_BG, sw, sh);
    draw_rect(fb, pitch, x, y, w, h, CLR_MENU_BORDER, sw, sh);
    draw_rect(fb, pitch, x, y, w, head_h, CLR_MENU_BORDER, sw, sh);
    draw_string(fb, pitch, x + 10, y + 8, "VANTA", CLR_PURPLE, sw, sh);

    for (int i = 0; i < MENU_ITEM_COUNT; i++) {
        int iy = y + head_h + 4 + i * item_h;
        char val[16];
        item_format(st, i, val, sizeof(val));
        if (i == st->menu.cursor)
            draw_filled_rect_alpha(fb, pitch, x + 2, iy, w - 4, item_h, CLR_MENU_SEL, sw, sh);
        draw_string(fb, pitch, x + 10, iy + 4, items[i].name, CLR_WHITE, sw, sh);
        uint32_t c = !menu_item_available(st, i) ? CLR_GRAY :
                     (items[i].kind != ITEM_TOGGLE || *item_value(st, i)) ? CLR_GREEN : CLR_RED;
        draw_string(fb, pitch, x + w - 10 - (int)strlen(val) * CHAR_W, iy + 4, val, c, sw, sh);
    }
    draw_string(fb, pitch, x, y + h + 8, items[st->menu.cursor].desc, CLR_WHITE, sw, sh);
}
