/*
 * menu.c — Toggle Menu System
 *
 * R3 to open/close, D-pad Up/Down to navigate,
 * X (Cross) to toggle features.
 *
 * Uses DualShock 4 / DualSense button masks for PS4.
 */

#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include "../include/vanta.h"

/* ------------------------------------------------------------------ */
/*  PS4 DualShock 4 / DualSense button masks                         */
/*  From orbis/pad.h (OpenOrbis SDK)                                 */
/* ------------------------------------------------------------------ */

#define PAD_BUTTON_L3        0x0002
#define PAD_BUTTON_R3        0x0004
#define PAD_BUTTON_UP        0x0010
#define PAD_BUTTON_RIGHT     0x0020
#define PAD_BUTTON_DOWN      0x0040
#define PAD_BUTTON_LEFT      0x0080
#define PAD_BUTTON_CROSS     0x4000  /* X button */
#define PAD_BUTTON_CIRCLE    0x2000
#define PAD_BUTTON_TRIANGLE  0x1000
#define PAD_BUTTON_SQUARE    0x8000

/* ------------------------------------------------------------------ */
/*  Menu item definitions                                             */
/* ------------------------------------------------------------------ */

typedef struct {
    const char* name;
    int*        flag;
    const char* desc;
} menu_item_t;

/* Build the item table from the feature struct pointers */
static menu_item_t menu_items[MENU_ITEM_COUNT];
static int menu_items_built = 0;

static void build_menu_items(vanta_state_t* st) {
    if (menu_items_built) return;

    int i = 0;
    menu_items[i++] = (menu_item_t){ "Player ESP",    &st->features.player_esp,
                                      "Boxes around players" };
    menu_items[i++] = (menu_item_t){ "Hostile ESP",   &st->features.hostile_esp,
                                      "Boxes around hostile mobs" };
    menu_items[i++] = (menu_item_t){ "Passive ESP",   &st->features.passive_esp,
                                      "Boxes around passive mobs" };
    menu_items[i++] = (menu_item_t){ "Chest ESP",     &st->features.chest_esp,
                                      "Markers on chests" };
    menu_items[i++] = (menu_item_t){ "Item ESP",      &st->features.item_esp,
                                      "Labels on dropped items" };
    menu_items[i++] = (menu_item_t){ "Coordinates",   &st->features.coord_hud,
                                      "XYZ position display" };
    menu_items[i++] = (menu_item_t){ "No Fall DMG",   &st->features.no_fall_damage,
                                      "Prevents fall damage" };
    menu_items[i++] = (menu_item_t){ "Force Day",     &st->features.force_day,
                                      "Locks time to noon" };
    menu_items_built = 1;
}

/* ------------------------------------------------------------------ */
/*  Availability + text form (used by the notification menu)          */
/* ------------------------------------------------------------------ */

/* A feature is only switchable when every offset it needs is known. */
int menu_item_available(const vanta_state_t* st, int item) {
    const vanta_offsets_t* o = &st->offsets;
    int player = offset_valid(o->local_player_ptr) && offset_valid(o->entity_pos);
#ifdef VANTA_OVERLAY
    int draw = st->fb.ready;
#else
    int draw = 0; /* boxes and text need the overlay build */
#endif
    if (!st->module.base) return 0;
    switch (item) {
        case 0: case 1: case 2: case 4:
            return draw && offset_valid(o->view_matrix_ptr) &&
                   offset_valid(o->entity_list_ptr) &&
                   offset_valid(o->entity_count_off) &&
                   offset_valid(o->entity_pos) && offset_valid(o->entity_type_id);
        case 3:
            return draw && offset_valid(o->view_matrix_ptr) &&
                   offset_valid(o->block_entity_list_ptr) &&
                   offset_valid(o->block_entity_pos) &&
                   offset_valid(o->block_entity_type);
        case 5: return draw && player;
        case 6: return offset_valid(o->local_player_ptr) && offset_valid(o->fall_distance);
        case 7: return offset_valid(o->day_time_ptr);
        default: return 0;
    }
}

int menu_signature(vanta_state_t* st) {
    build_menu_items(st);
    int sig = (st->menu.state == MENU_OPEN) ? 1 + (st->menu.cursor << 1) : 0;
    for (int i = 0; i < MENU_ITEM_COUNT; i++)
        if (*menu_items[i].flag) sig |= 1 << (8 + i);
    return sig;
}

void menu_text(vanta_state_t* st, char* out, size_t size) {
    build_menu_items(st);
    if (st->menu.state != MENU_OPEN) {
        snprintf(out, size, "Vanta menu closed");
        return;
    }
    int i = st->menu.cursor;
    snprintf(out, size, "VANTA %d/%d\n> %s: %s", i + 1, MENU_ITEM_COUNT,
             menu_items[i].name,
             !menu_item_available(st, i) ? "UNAVAILABLE" :
             *menu_items[i].flag ? "ON" : "OFF");
}

/* ------------------------------------------------------------------ */
/*  Input handling                                                    */
/* ------------------------------------------------------------------ */

void menu_update(vanta_state_t* st, uint32_t buttons) {
    build_menu_items(st);
    menu_ctx_t* m = &st->menu;

    /* R3 toggle — edge detection */
    int r3_now = (buttons & PAD_BUTTON_R3) != 0;
    if (r3_now && !m->r3_held) {
        m->state = (m->state == MENU_OPEN) ? MENU_CLOSED : MENU_OPEN;
    }
    m->r3_held = r3_now;

    if (m->state != MENU_OPEN) {
        /* keep edge state fresh so a held button does not fire on open */
        m->dpad_held = (buttons & (PAD_BUTTON_UP | PAD_BUTTON_DOWN)) != 0;
        m->cross_held = (buttons & PAD_BUTTON_CROSS) != 0;
        return;
    }

    /* D-pad navigation — edge detection */
    int dpad_now = (buttons & (PAD_BUTTON_UP | PAD_BUTTON_DOWN)) != 0;
    if (dpad_now && !m->dpad_held) {
        if (buttons & PAD_BUTTON_UP) {
            m->cursor--;
            if (m->cursor < 0)
                m->cursor = MENU_ITEM_COUNT - 1;
        }
        if (buttons & PAD_BUTTON_DOWN) {
            m->cursor++;
            if (m->cursor >= MENU_ITEM_COUNT)
                m->cursor = 0;
        }
    }
    m->dpad_held = dpad_now;

    /* X button toggle — edge detection */
    int cross_now = (buttons & PAD_BUTTON_CROSS) != 0;
    if (cross_now && !m->cross_held) {
        int* flag = menu_items[m->cursor].flag;
        if (flag && menu_item_available(st, m->cursor)) {
            *flag = !(*flag);
        }
    }
    m->cross_held = cross_now;
}

/* ------------------------------------------------------------------ */
/*  Menu rendering                                                    */
/* ------------------------------------------------------------------ */

void menu_render(vanta_state_t* st, uint32_t* fb) {
    if (st->menu.state != MENU_OPEN)
        return;
    if (!fb || !st->fb.ready)
        return;

    build_menu_items(st);

    /* Menu dimensions */
    int menu_w = 320;
    int item_h = CHAR_H + 8;
    int header_h = CHAR_H + 16;
    int menu_h = header_h + MENU_ITEM_COUNT * item_h + 8;
    int menu_x = (st->fb.width - menu_w) / 2;
    int menu_y = (st->fb.height - menu_h) / 2;

    /* Background */
    draw_filled_rect_alpha(fb, st->fb.pitch,
                           menu_x, menu_y, menu_w, menu_h,
                           CLR_MENU_BG, st->fb.width, st->fb.height);

    /* Border */
    draw_rect(fb, st->fb.pitch,
              menu_x, menu_y, menu_w, menu_h,
              CLR_MENU_BORDER, st->fb.width, st->fb.height);
    draw_rect(fb, st->fb.pitch,
              menu_x + 1, menu_y + 1, menu_w - 2, menu_h - 2,
              CLR_MENU_BORDER, st->fb.width, st->fb.height);

    /* Header */
    draw_string(fb, st->fb.pitch,
                menu_x + 10, menu_y + 8,
                "VANTA v1.0",
                CLR_PURPLE, st->fb.width, st->fb.height);

    /* Separator line */
    int sep_y = menu_y + header_h;
    for (int i = 0; i < menu_w - 4; i++) {
        draw_pixel(fb, st->fb.pitch,
                   menu_x + 2 + i, sep_y,
                   CLR_MENU_BORDER, st->fb.width, st->fb.height);
    }

    /* Items */
    int iy = sep_y + 4;
    for (int i = 0; i < MENU_ITEM_COUNT; i++) {
        menu_item_t* item = &menu_items[i];

        /* Selection highlight */
        if (i == st->menu.cursor) {
            draw_filled_rect_alpha(fb, st->fb.pitch,
                                   menu_x + 2, iy,
                                   menu_w - 4, item_h,
                                   CLR_MENU_SEL,
                                   st->fb.width, st->fb.height);
        }

        /* Feature name */
        draw_string(fb, st->fb.pitch,
                    menu_x + 10, iy + 4,
                    item->name,
                    CLR_WHITE, st->fb.width, st->fb.height);

        /* On/Off indicator */
        int is_on = item->flag ? *item->flag : 0;
        const char* status = !menu_item_available(st, i) ? "N/A" : is_on ? "ON" : "OFF";
        uint32_t status_color = is_on ? CLR_GREEN : CLR_RED;

        int status_x = menu_x + menu_w - 50;
        draw_string(fb, st->fb.pitch,
                    status_x, iy + 4,
                    status, status_color,
                    st->fb.width, st->fb.height);

        /* Description for selected item */
        if (i == st->menu.cursor && item->desc) {
            /* Show description below the menu */
            int desc_y = menu_y + menu_h + 8;
            int desc_w = (int)(strlen(item->desc)) * CHAR_W + 16;
            draw_filled_rect_alpha(fb, st->fb.pitch,
                                   menu_x, desc_y,
                                   desc_w, CHAR_H + 8,
                                   CLR_DARK_BG,
                                   st->fb.width, st->fb.height);
            draw_string(fb, st->fb.pitch,
                        menu_x + 8, desc_y + 4,
                        item->desc, CLR_GRAY,
                        st->fb.width, st->fb.height);
        }

        iy += item_h;
    }

    /* Controls hint */
    int hint_y = menu_y + menu_h + CHAR_H + 20;
    draw_string(fb, st->fb.pitch,
                menu_x, hint_y,
                "UP/DN: Navigate  X: Toggle  R3: Close",
                CLR_GRAY, st->fb.width, st->fb.height);
}
