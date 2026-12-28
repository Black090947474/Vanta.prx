/* gui.c - panel menu and status HUD */
#include <stdio.h>
#include <string.h>
#include "vanta.h"

#define COL_BG     0xFF14131Au
#define COL_ROW    0xFF25232Eu
#define COL_HEAD   0xFF0C0B10u
#define COL_TEXT   0xFFF2F0F7u
#define COL_LOCKED 0xFF77727Fu
#define COL_EDGE   0xFFFFFFFFu

/* Dark text on bright accents */
static uint32_t text_on(uint32_t bg) {
    uint32_t l = ((bg >> 16 & 0xFF) * 3 + (bg >> 8 & 0xFF) * 6 + (bg & 0xFF)) / 10;
    return l > 140 ? 0xFF101010u : COL_TEXT;
}

/* White cross with a dark outline and an open centre */
static void crosshair(const canvas_t *c, int x, int y) {
    const int s = c->scale;
    for (int pass = 0; pass < 2; pass++) {
        const int o = pass ? 0 : s;     /* outline first */
        const uint32_t col = pass ? 0xFFFFFFFFu : 0xFF000000u;
        draw_fill(c, x - 9 * s - o, y - s - o, 7 * s + 2 * o, 2 * s + 2 * o, col);
        draw_fill(c, x + 2 * s - o, y - s - o, 7 * s + 2 * o, 2 * s + 2 * o, col);
        draw_fill(c, x - s - o, y - 9 * s - o, 2 * s + 2 * o, 7 * s + 2 * o, col);
        draw_fill(c, x - s - o, y + 2 * s - o, 2 * s + 2 * o, 7 * s + 2 * o, col);
    }
}

void gui_render(vanta_state_t *st, const canvas_t *c) {
    const int s = c->scale, cw = char_w(c), row = UI_ROW * s, head = UI_HEAD * s;
    const int w = UI_COL_W * s, gap = UI_GAP * s;
    atomic_store(&st->ui_w, c->width / s);
    atomic_store(&st->ui_h, c->height / s);
    const uint32_t accent = theme_accent(st);
    int x = (c->width / s - UI_TOTAL_W) / 2 * s;
    const int top = c->height / s / 12 * s;

    for (int col = 0; col < 6; col++, x += w + gap) {
        int y = top;
        for (int k = 0; k < 3 && g_layout[col][k] >= 0; k++) {
            int panel = g_layout[col][k];
            if (!panel_visible(st, panel))
                continue;
            draw_fill(c, x, y, w, head, COL_HEAD);
            draw_fill(c, x, y + head - s, w, s, accent);
            draw_text(c, x + 4 * s, y + 4 * s, g_panel_names[panel], COL_TEXT);
            y += head;
            for (int id = 0; id < M_COUNT; id++) {
                const module_def_t *m = &g_modules[id];
                if (m->panel != panel)
                    continue;
                int on = module_active(st, id), usable = module_available(st, id);
                uint32_t bg = on ? accent : COL_ROW;
                uint32_t fg = !usable ? COL_LOCKED : on ? text_on(bg) : COL_TEXT;
                draw_fill(c, x, y, w, row, COL_BG);
                draw_fill(c, x + s, y, w - 2 * s, row - s, bg);
                draw_text(c, x + 5 * s, y + 3 * s, m->name, fg);
                if (m->kind == KIND_INT || m->kind == KIND_TENTHS) {
                    char v[8];
                    module_format(st, id, v, sizeof(v));
                    int span = m->max - m->min, len = (w - 4 * s) * (st->value[id] - m->min) / span;
                    if (usable)
                        draw_fill(c, x + 2 * s, y + row - 3 * s, len, 2 * s, accent);
                    draw_text(c, x + w - 5 * s - (int)strlen(v) * cw, y + 3 * s, v, fg);
                }
                if (id == st->cursor && st->hover)
                    draw_frame(c, x, y - s / 2, w, row, COL_EDGE);
                y += row;
            }
            y += gap;
        }
    }

    char line[128];
    if (!st->hover)
        snprintf(line, sizeof(line), "Point the crosshair at a feature");
    else
        snprintf(line, sizeof(line), "%s: %s", g_modules[st->cursor].name,
             module_available(st, st->cursor) ? g_modules[st->cursor].desc
                                              : "locked, needs data for your game version");
    const char *help = "Stick: aim   X or R2: click   hold on a slider to drag   R3: close";
    int hx = (c->width - 6 * w - 5 * gap) / 2, hy = c->height - 34 * s;
    int hw = 6 * w + 5 * gap;
    draw_fill(c, hx, hy, hw, 26 * s, COL_HEAD);
    draw_text(c, hx + 4 * s, hy + 4 * s, line, COL_TEXT);
    draw_text(c, hx + 4 * s, hy + 15 * s, help, COL_LOCKED);
    crosshair(c, (int)(st->ptr_x * (float)s), (int)(st->ptr_y * (float)s));
}

void hud_render(vanta_state_t *st, const canvas_t *c) {
    if (!st->value[M_STATUSHUD] || st->menu_open)
        return;
    const int s = c->scale, h = 11 * s;
    int y = 8 * s;
    const uint32_t accent = theme_accent(st);
    draw_fill(c, 8 * s, y, (int)strlen(VANTA_VERSION_TEXT) * char_w(c) + 6 * s, h, accent);
    draw_text(c, 11 * s, y + 2 * s, VANTA_VERSION_TEXT, text_on(accent));
    y += h;
    for (int id = 0; id < M_COUNT; id++) {
        const module_def_t *m = &g_modules[id];
        if (m->kind != KIND_TOGGLE || m->panel == PANEL_HUB || m->panel == PANEL_XRAY ||
            id == M_STATUSHUD || id == M_THROUGHWALLS || !module_active(st, id))
            continue;
        draw_fill(c, 8 * s, y, (int)strlen(m->name) * char_w(c) + 6 * s, h, COL_HEAD);
        draw_text(c, 11 * s, y + 2 * s, m->name, COL_TEXT);
        y += h;
    }
}
