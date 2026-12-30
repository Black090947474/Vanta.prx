/* render.c - opaque software drawing into linear or tiled 32bpp surfaces.
 * Opaque only: display memory is uncached, so reading it back for blending
 * would be far too slow. */
#include "platform.h"

int char_w(const canvas_t *c) { return 6 * c->scale; }
int char_h(const canvas_t *c) { return 8 * c->scale; }

static uint32_t pack(const canvas_t *c, uint32_t argb) {
    uint32_t r = (argb >> 16) & 0xFF, g = (argb >> 8) & 0xFF, b = argb & 0xFF;
    uint32_t lo = c->bgr ? b : r, hi = c->bgr ? r : b;
    if (c->ten_bit)
        return (3u << 30) | ((hi << 2 | hi >> 6) << 20) | ((g << 2 | g >> 6) << 10) | (lo << 2 | lo >> 6);
    return 0xFF000000u | hi << 16 | g << 8 | lo;
}

/* Position inside an 8x8 display micro tile, 32bpp: x0 x1 y0 x2 y1 y2 */
static inline uint32_t micro(uint32_t x, uint32_t y) {
    return (x & 3) | (y & 1) << 2 | (x & 4) << 1 | (y & 6) << 3;
}

static inline void put(const canvas_t *c, int x, int y, uint32_t v) {
    if (c->tiles) {
        uint32_t tile = c->tiles[(y >> 3) * c->tiles_per_row + (x >> 3)];
        if (tile != NO_TILE)
            *(volatile uint32_t *)(c->base + tile + micro((uint32_t)x, (uint32_t)y) * 4) = v;
    } else
        ((volatile uint32_t *)c->base)[(uint32_t)y * c->pitch + (uint32_t)x] = v;
}

static void fill_packed(const canvas_t *c, int x, int y, int w, int h, uint32_t v) {
    int x1 = x + w, y1 = y + h;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x1 > c->width)  x1 = c->width;
    if (y1 > c->height) y1 = c->height;
    for (int j = y; j < y1; j++)
        for (int i = x; i < x1; i++)
            put(c, i, j, v);
}

void draw_fill(const canvas_t *c, int x, int y, int w, int h, uint32_t color) {
    fill_packed(c, x, y, w, h, pack(c, color));
}

void draw_frame(const canvas_t *c, int x, int y, int w, int h, uint32_t color) {
    int t = c->scale > 1 ? c->scale / 2 : 1;
    draw_fill(c, x, y, w, t, color);
    draw_fill(c, x, y + h - t, w, t, color);
    draw_fill(c, x, y + t, t, h - 2 * t, color);
    draw_fill(c, x + w - t, y + t, t, h - 2 * t, color);
}

void draw_text(const canvas_t *c, int x, int y, const char *s, uint32_t color) {
    uint32_t v = pack(c, color);
    for (; *s && x < c->width; s++, x += char_w(c)) {
        if (*s < 0x20 || *s > 0x7E)
            continue;
        const uint8_t *g = font_data[*s - 0x20];
        for (int r = 0; r < 7; r++)
            for (int b = 0; b < 5; b++)
                if (g[r] & (0x10 >> b))
                    fill_packed(c, x + b * c->scale, y + r * c->scale, c->scale, c->scale, v);
    }
}

void draw_line(const canvas_t *c, int x0, int y0, int x1, int y1, uint32_t color) {
    /* Far off-screen points would only burn time here. */
    if (x0 < -8192 || x0 > 16384 || x1 < -8192 || x1 > 16384 ||
        y0 < -8192 || y0 > 16384 || y1 < -8192 || y1 > 16384)
        return;
    uint32_t v = pack(c, color);
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, dy = y1 > y0 ? y1 - y0 : y0 - y1;
    int sx = x1 > x0 ? 1 : -1, sy = y1 > y0 ? 1 : -1, err = dx - dy;
    for (;;) {
        fill_packed(c, x0, y0, c->scale, c->scale, v);
        if (x0 == x1 && y0 == y1)
            return;
        int e2 = 2 * err;
        if (e2 > -dy) { err -= dy; x0 += sx; }
        if (e2 <  dx) { err += dx; y0 += sy; }
    }
}
