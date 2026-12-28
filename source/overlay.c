/*
 * overlay.c - Draws on top of the finished game frame.
 *
 * When something must be drawn, the game's "submit and flip" is split:
 *   1. submit the game's command buffers without the trailing flip packet,
 *      followed by a fence written after all colour writes,
 *   2. wait for the fence, then draw with the CPU into the display buffer,
 *   3. submit the untouched flip packet through the original flip call.
 * Otherwise the original call is forwarded unchanged.
 *
 * The display buffer is taken from the CB_COLOR registers in the game's
 * command buffers, so this also works when it was registered before we loaded.
 * Layout reference: shadPS4 (tiling, flip packet), PS4-Ambilight (base-console
 * tiling confirmed on hardware).
 */
#include <stdio.h>
#include <string.h>
#include "vanta.h"

#define FLIP_PACKET_DW   64
#define FLIP_PACKET_HDR  0xC03E1000u
#define MAX_DCBS         16
#define MAX_TILES        (480 * 272)        /* 3840 x 2176 */
#define FENCE_TIMEOUT_US 250000
#define MAX_TIMEOUTS     3
#define FLIP_QUEUE_FULL  ((int32_t)0x80D11081)

typedef struct { uint32_t base, pitch, slice, view, info, attrib; } color_regs_t;

static overlay_env_t s_env;
static uint32_t      s_tiles[MAX_TILES];
static uint32_t      s_tiles_pitch, s_tiles_height;
static uint32_t      s_fence;
static int           s_timeouts;
static uint64_t      s_tiles_limit, s_last_limit, s_last_bytes;
static uint32_t      s_flip_slot;
static struct { uint64_t base, bytes, limit; } s_ok[8];
static int           s_ok_next;

/* Display buffers as registered by the game, by index */
#define MAX_DISPLAY 16
static canvas_t s_display[MAX_DISPLAY];
static uint64_t s_display_bytes[MAX_DISPLAY];
static int      s_registered;

/* Target found in this frame's earlier submits */
static canvas_t s_noted;
static uint64_t s_noted_bytes;

/* Diagnostics, written on the game's submit thread, read loosely by the worker */
static struct {
    uint32_t     flips, presents, wanted, submits, max_count, last_dw, last_hdr, last_magic;
    color_regs_t seen[24];
    int          seen_count;
} s_diag;

static void diag_target(const color_regs_t *r) {
    if (!r->base || !r->info)
        return;
    for (int i = 0; i < s_diag.seen_count; i++)
        if (s_diag.seen[i].base == r->base && s_diag.seen[i].info == r->info &&
            s_diag.seen[i].attrib == r->attrib && s_diag.seen[i].pitch == r->pitch)
            return;
    if (s_diag.seen_count < 24)
        s_diag.seen[s_diag.seen_count++] = *r;
}

size_t overlay_report(char *out, size_t size) {
    size_t n = 0;
#define ADD(...) do { if (n < size) { int k = snprintf(out + n, size - n, __VA_ARGS__); \
                      if (k > 0) n += (size_t)k; } } while (0)
    ADD("flips=%u cpu_flips=%u drawn_frames_wanted=%u submits_without_flip=%u timeouts=%d\n",
        s_diag.flips, s_diag.presents, s_diag.wanted, s_diag.submits, s_timeouts);
    ADD("registered=%d accessible=0x%lx of 0x%lx\n", s_registered,
        (unsigned long)s_last_limit, (unsigned long)s_last_bytes);
    for (int i = 0; i < MAX_DISPLAY; i++)
        if (s_display[i].base)
            ADD("display %d: %p %dx%d pitch=%u %s%s%s\n", i, (void *)s_display[i].base,
                s_display[i].width, s_display[i].height, s_display[i].pitch,
                s_display[i].tiles ? "tiled" : "linear", s_display[i].bgr ? " bgr" : " rgb",
                s_display[i].ten_bit ? " 10bit" : "");
    ADD("flip buffers: max=%u last_dwords=%u header=%08x magic=%08x\n",
        s_diag.max_count, s_diag.last_dw, s_diag.last_hdr, s_diag.last_magic);
    for (int i = 0; i < s_diag.seen_count; i++) {
        const color_regs_t *r = &s_diag.seen[i];
        uint32_t pitch = ((r->pitch & 0x7FF) + 1) * 8;
        ADD("target %d: base=%08x00 pitch=%u rows=%u format=%u swap=%u tile=%u info=%08x attrib=%08x\n",
            i, r->base, pitch, (uint32_t)(((uint64_t)(r->slice & 0x3FFFFF) + 1) * 64 / pitch),
            (r->info >> 2) & 0x1F, (r->info >> 11) & 3, r->attrib & 0x1F, r->info, r->attrib);
    }
#undef ADD
    return n < size ? n : size - 1;
}

void overlay_init(const overlay_env_t *env) {
    s_env = *env;
    s_fence = s_flip_slot = s_tiles_pitch = 0;
    s_ok_next = s_timeouts = 0;
    memset(s_ok, 0, sizeof(s_ok));
    memset(&s_noted, 0, sizeof(s_noted));
}

const char *overlay_status_text(int status) {
    switch (status) {
        case OVL_NO_HOOK:        return "flip function not found";
        case OVL_SEARCHING:      return "waiting for a frame";
        case OVL_ACTIVE:         return "active";
        case OVL_NO_FLIP_PACKET: return "no flip packet";
        case OVL_NO_TARGET:      return "display buffer not found";
        case OVL_NO_ACCESS:      return "display buffer not writable";
        case OVL_SUBMIT_FAILED:  return "GPU submit failed";
        case OVL_TIMEOUT:        return "GPU wait timed out";
        case OVL_NO_DRIVER:      return "GPU driver not found";
        case OVL_NO_MEMORY:      return "no GPU memory left";
        default:                 return "unknown";
    }
}

/* Display 2D thin, 32bpp, 8 pipes (P8_32x32_16x16), 16 banks, 128x64 macro tile. */
uint32_t tile_offset(uint32_t x, uint32_t y, uint32_t pitch) {
    uint32_t tx = x >> 3, ty = y >> 3;
    uint32_t pipe = ((tx ^ ty ^ (tx >> 1)) & 1) |
                    (((tx >> 1) ^ (ty >> 1)) & 1) << 1 |
                    (((tx >> 2) ^ (ty >> 2)) & 1) << 2;
    uint32_t bx = x >> 6, by = y >> 3;
    uint32_t bank = ((bx ^ (by >> 3)) & 1) |
                    (((bx >> 1) ^ (by >> 2) ^ (by >> 3)) & 1) << 1 |
                    (((bx >> 2) ^ (by >> 1)) & 1) << 2 |
                    (((bx >> 3) ^ by) & 1) << 3;
    uint32_t macro = (y / 64) * (pitch / 128) + x / 128;
    return pipe << 8 | bank << 11 | macro << 15;
}

/* Tiles outside the accessible part are marked and skipped by put(). */
static void tiles_build(uint32_t pitch, uint32_t height, uint64_t limit) {
    if (s_tiles_pitch == pitch && s_tiles_height == height && s_tiles_limit == limit)
        return;
    uint32_t cols = pitch / 8, rows = (height + 7) / 8;
    for (uint32_t r = 0; r < rows; r++)
        for (uint32_t c = 0; c < cols; c++) {
            uint32_t o = tile_offset(c * 8, r * 8, pitch);
            s_tiles[r * cols + c] = (uint64_t)o + 256 <= limit ? o : NO_TILE;
        }
    s_tiles_pitch = pitch;
    s_tiles_height = height;
    s_tiles_limit = limit;
}

static int ui_scale(uint32_t width) { return width >= 3200 ? 4 : width >= 1800 ? 2 : 1; }

/* sceVideoOut pixel formats, as seen on consoles by PS4-Ambilight */
static int format_decode(uint32_t f, uint8_t *bgr, uint8_t *ten_bit) {
    switch (f) {
        case 0x80000000u: *bgr = 1; *ten_bit = 0; return 1;                    /* A8R8G8B8    */
        case 0x80002200u: *bgr = 0; *ten_bit = 0; return 1;                    /* A8B8G8R8    */
        case 0x88000000u: case 0x88060000u: case 0x88740000u:
                          *bgr = 1; *ten_bit = 1; return 1;                    /* A2R10G10B10 */
        default:          return 0;
    }
}

void overlay_register(int start, void *const *addrs, int num, const display_attr_t *a) {
    canvas_t c;
    memset(&c, 0, sizeof(c));
    if (!addrs || !a || num <= 0 || !format_decode(a->format, &c.bgr, &c.ten_bit) ||
        a->pitch < a->width || a->pitch > 3840 || a->width < 640 || a->height < 360 ||
        a->height > 2176 || a->tiling > 1)
        return;
    if (a->tiling == 0) {
        if (a->pitch % 128)
            return;
        c.tiles = s_tiles;
        c.tiles_per_row = (int)(a->pitch / 8);
    }
    c.width = (int)a->width;
    c.height = (int)a->height;
    c.pitch = a->pitch;
    c.scale = ui_scale(a->width);
    for (int i = 0; i < num; i++) {
        int slot = start + i;
        if (slot < 0 || slot >= MAX_DISPLAY || !addrs[i] || (c.tiles && ((uint64_t)addrs[i] & 0x7FFF)))
            continue;
        c.base = (uint8_t *)addrs[i];
        s_display_bytes[slot] = (uint64_t)a->pitch * (c.tiles ? (a->height + 63) / 64 * 64 : a->height) * 4;
        s_display[slot] = c;
        s_registered++;
    }
    s_ok_next = 0;
    memset(s_ok, 0, sizeof(s_ok)); /* addresses may be reused with other mappings */
}

/* Fill a canvas when these registers describe a plausible display buffer. */
static int regs_to_canvas(const color_regs_t *r, canvas_t *c, uint64_t *bytes) {
    uint32_t pitch = ((r->pitch & 0x7FF) + 1) * 8;
    uint32_t rows  = (uint32_t)(((uint64_t)(r->slice & 0x3FFFFF) + 1) * 64 / pitch);
    uint32_t fmt = (r->info >> 2) & 0x1F, swap = (r->info >> 11) & 3;
    uint32_t mode = r->attrib & 0x1F, samples = (r->attrib >> 12) & 0x1F;

    if (!r->base || (fmt != 10 && fmt != 9) || swap > 1 || samples)
        return 0;
    if (pitch < 1280 || pitch > 3840 || rows < 720 || rows > 2176)
        return 0;
    memset(c, 0, sizeof(*c));
    if (mode == 10) {                                   /* display, 2D tiled */
        if (pitch % 128 || (r->base & 0x7F))            /* 32 KiB aligned, no swizzle */
            return 0;
        c->tiles_per_row = (int)(pitch / 8);
        c->tiles = s_tiles;
    } else if (mode != 8) {                             /* display, linear   */
        return 0;
    }
    c->base    = (uint8_t *)((uint64_t)r->base << 8);
    c->pitch   = pitch;
    c->width   = (int)pitch;
    c->height  = (int)(pitch * 9 / 16 < rows ? pitch * 9 / 16 : rows);
    c->ten_bit = fmt == 9;
    c->bgr     = swap == 1;
    c->scale   = ui_scale(pitch);
    *bytes = (uint64_t)pitch * rows * 4;
    return 1;
}

/* Keep the last display-like colour target bound in this command stream. */
static void scan_commands(const uint32_t *p, uint32_t dw, color_regs_t rt[8],
                          canvas_t *out, uint64_t *bytes, int depth) {
    uint32_t i = 0;
    while (i < dw) {
        uint32_t h = p[i];
        if (h >> 30 == 2) { i++; continue; }
        if (h >> 30 != 3)
            return;
        uint32_t n = ((h >> 16) & 0x3FFF) + 1, op = (h >> 8) & 0xFF;
        if (n > dw - i - 1)
            return;
        const uint32_t *b = p + i + 1;
        if (op == 0x69 && n >= 2) {                     /* SET_CONTEXT_REG */
            uint32_t reg = b[0] & 0xFFFF, touched = 0;
            for (uint32_t k = 1; k < n; k++, reg++) {
                if (reg < 0x318 || reg >= 0x318 + 8 * 15)
                    continue;
                uint32_t slot = (reg - 0x318) / 15, field = (reg - 0x318) % 15;
                if (field < 6) {
                    ((uint32_t *)&rt[slot])[field] = b[k];
                    touched |= 1u << slot;
                }
            }
            for (int s = 0; touched && s < 8; s++) {
                if (touched >> s & 1)
                    diag_target(&rt[s]);
                canvas_t c;
                uint64_t size;
                if ((touched >> s & 1) && regs_to_canvas(&rt[s], &c, &size)) {
                    *out = c;
                    *bytes = size;
                }
            }
        } else if (op == 0x3F && n == 3 && depth < 2) { /* INDIRECT_BUFFER */
            uint64_t addr = (uint64_t)(b[1] & 0xFFFF) << 32 | (b[0] & ~3u);
            uint32_t len = b[2] & 0xFFFFF;
            if (addr && len && is_cpu_readable(addr, (uint64_t)len * 4))
                scan_commands((const uint32_t *)addr, len, rt, out, bytes, depth + 1);
        }
        i += n + 1;
    }
}

/* Make the target writable and adapt the canvas to what really is mapped: a
 * display buffer can end before its padded size. */
static int prepare_target(canvas_t *c, uint64_t bytes) {
    uint64_t base = (uint64_t)c->base, limit = 0;
    for (int i = 0; i < 8; i++)
        if (s_ok[i].base == base && s_ok[i].bytes == bytes)
            limit = s_ok[i].limit;
    if (!limit) {
        limit = make_cpu_accessible(base, bytes);
        s_ok[s_ok_next % 8].base = base;
        s_ok[s_ok_next % 8].bytes = bytes;
        s_ok[s_ok_next++ % 8].limit = limit;
    }
    s_last_limit = limit;
    s_last_bytes = bytes;
    if (limit < bytes / 2)
        return 0;
    if (c->tiles) {
        tiles_build(c->pitch, (uint32_t)c->height, limit);
    } else {
        uint64_t rows = limit / ((uint64_t)c->pitch * 4);
        if ((uint64_t)c->height > rows)
            c->height = (int)rows;
    }
    return 1;
}

/* Registered buffers first, then whatever the command stream showed. */
static int find_target(uint32_t index, canvas_t *c, uint64_t *bytes) {
    if (index < MAX_DISPLAY && s_display[index].base) {
        *c = s_display[index];
        *bytes = s_display_bytes[index];
        return 1;
    }
    *c = s_noted;
    *bytes = s_noted_bytes;
    return c->base != NULL;
}

#define CMD_SLOTS 16
/* 0x000 fence values | 0x100 fence commands | 0x1000 flip packets */
static uint32_t *fence_commands(volatile uint32_t **label, uint32_t *value) {
    if (++s_fence == 0)
        s_fence = 1;
    uint32_t slot = s_fence % CMD_SLOTS;
    *label = (volatile uint32_t *)s_env.gpu_mem + slot * 2;
    *value = s_fence;
    uint32_t *cmd = (uint32_t *)((uint8_t *)s_env.gpu_mem + 0x100 + slot * 0x40);
    uint64_t la = (uint64_t)*label;
    cmd[0] = 0xC0044700u;                               /* EVENT_WRITE_EOP */
    cmd[1] = 0x14u | 5u << 8;                           /* flush + invalidate CB/DB */
    cmd[2] = (uint32_t)la;
    cmd[3] = (uint32_t)(la >> 32 & 0xFFFF) | 1u << 29;  /* write 32-bit value */
    cmd[4] = *value;
    cmd[5] = 0;
    cmd[6] = 0xC0001000u;                               /* NOP */
    cmd[7] = 0;
    __builtin_ia32_sfence();
    return cmd;
}

/* Wait until the frame is finished, then draw everything on it. */
static void wait_and_draw(vanta_state_t *st, const canvas_t *canvas,
                          volatile uint32_t *label, uint32_t value) {
    uint64_t start = s_env.now_us();
    int done;
    while (!(done = (*label == value)) && s_env.now_us() - start < FENCE_TIMEOUT_US)
        s_env.sleep_us(50);
    if (!done) {
        /* A long load can cause one of these, so only give up on the third. */
        if (++s_timeouts >= MAX_TIMEOUTS)
            atomic_store(&st->overlay_status, OVL_TIMEOUT);
        return;
    }
    snap_lock(st);
    esp_render(st, canvas);
    snap_unlock(st);
    hud_render(st, canvas);
    if (st->menu_open)
        gui_render(st, canvas);
    __builtin_ia32_sfence();
    atomic_store(&st->last_draw_us, s_env.now_us());
    atomic_store(&st->overlay_status, OVL_ACTIVE);
}

void overlay_codes(char *out, size_t size) {
    int tile = -1;
    if (s_diag.seen_count)
        tile = (int)(s_diag.seen[s_diag.seen_count - 1].attrib & 0x1F);
    snprintf(out, size, "R%d F%u C%u S%u T%d/%d", s_registered, s_diag.flips, s_diag.presents,
             s_diag.submits, s_diag.seen_count, tile);
}

int overlay_wanted(const vanta_state_t *st) {
    if (!atomic_load(&st->running) || !s_env.gpu_mem)
        return 0;
    int status = atomic_load(&st->overlay_status);
    if (status == OVL_TIMEOUT || status == OVL_SUBMIT_FAILED)
        return 0; /* never retry after a GPU-side failure */
    if (st->menu_open || st->value[M_STATUSHUD])
        return 1;
    return module_active(st, M_ESP_PLAYER) || module_active(st, M_ESP_HOSTILE) ||
           module_active(st, M_ESP_PASSIVE) || module_active(st, M_ESP_ITEM) ||
           module_active(st, M_ESP_CHEST) || module_active(st, M_COORDS) ||
           module_active(st, M_BREADCRUMB);
}

void overlay_note_submit(vanta_state_t *st, uint32_t count, void **dcb, uint32_t *dcb_size) {
    s_diag.submits++;
    if (!overlay_wanted(st) || s_registered || !dcb || !dcb_size)
        return;
    color_regs_t rt[8];
    memset(rt, 0, sizeof(rt));
    for (uint32_t i = 0; i < count && i < MAX_DCBS; i++)
        if (dcb[i] && is_cpu_readable((uint64_t)dcb[i], dcb_size[i]))
            scan_commands(dcb[i], dcb_size[i] / 4, rt, &s_noted, &s_noted_bytes, 0);
}

void overlay_present(vanta_state_t *st, uint32_t index) {
    canvas_t canvas;
    uint64_t bytes;
    s_diag.presents++;
    int found = find_target(index, &canvas, &bytes);
    memset(&s_noted, 0, sizeof(s_noted));
    if (!overlay_wanted(st))
        return;
    s_diag.wanted++;
    if (!found) {
        atomic_store(&st->overlay_status, OVL_NO_TARGET);
        return;
    }
    if (!prepare_target(&canvas, bytes)) {
        atomic_store(&st->overlay_status, OVL_NO_ACCESS);
        return;
    }
    volatile uint32_t *label;
    uint32_t value, size = 32;
    void *cmd = fence_commands(&label, &value);
    if (s_env.submit(1, &cmd, &size, NULL, NULL) != 0) {
        atomic_store(&st->overlay_status, OVL_SUBMIT_FAILED);
        return;
    }
    wait_and_draw(st, &canvas, label, value);
}

int32_t overlay_flip(vanta_state_t *st, int use_wl, uint32_t wl, uint32_t count,
                     void **dcb, uint32_t *dcb_size, void **ccb, uint32_t *ccb_size,
                     uint32_t vo, uint32_t index, uint32_t mode, int64_t arg) {
#define FLIP(n, d, ds, c, cs) (use_wl ? s_env.flip_wl(wl, n, d, ds, c, cs, vo, index, mode, arg) \
                                      : s_env.flip(n, d, ds, c, cs, vo, index, mode, arg))
#define PASS(why) do { atomic_store(&st->overlay_status, why); \
                       return FLIP(count, dcb, dcb_size, ccb, ccb_size); } while (0)

    canvas_t canvas;
    uint64_t bytes;
    int found = find_target(index, &canvas, &bytes);
    memset(&s_noted, 0, sizeof(s_noted));
    s_diag.flips++;
    if (!overlay_wanted(st))
        return FLIP(count, dcb, dcb_size, ccb, ccb_size);
    s_diag.wanted++;
    if (count > s_diag.max_count)
        s_diag.max_count = count;
    if (!count || count >= MAX_DCBS || !dcb || !dcb_size)
        PASS(OVL_NO_FLIP_PACKET);

    uint32_t *last = dcb[count - 1];
    uint32_t last_dw = dcb_size[count - 1] / 4;
    s_diag.last_dw = last_dw;
    if (last && last_dw >= FLIP_PACKET_DW) {
        s_diag.last_hdr = last[last_dw - FLIP_PACKET_DW];
        s_diag.last_magic = last[last_dw - FLIP_PACKET_DW + 1];
    }
    if (!last || last_dw < FLIP_PACKET_DW || last[last_dw - FLIP_PACKET_DW] != FLIP_PACKET_HDR)
        PASS(OVL_NO_FLIP_PACKET);

    if (index >= MAX_DISPLAY || !s_display[index].base) {
        color_regs_t rt[8];
        memset(rt, 0, sizeof(rt));
        for (uint32_t i = 0; i < count; i++)
            if (dcb[i] && is_cpu_readable((uint64_t)dcb[i], dcb_size[i]))
                scan_commands(dcb[i], i == count - 1 ? last_dw - FLIP_PACKET_DW : dcb_size[i] / 4,
                              rt, &canvas, &bytes, 0);
        found = canvas.base != NULL;
    }
    if (!found)
        PASS(OVL_NO_TARGET);
    if (!prepare_target(&canvas, bytes))
        PASS(OVL_NO_ACCESS);

    volatile uint32_t *label;
    uint32_t value;
    uint32_t *cmd = fence_commands(&label, &value);

    void *d[MAX_DCBS], *c[MAX_DCBS];
    uint32_t ds[MAX_DCBS], cs[MAX_DCBS], n = count;
    for (uint32_t i = 0; i < count; i++) {
        d[i] = dcb[i];
        ds[i] = dcb_size[i];
        c[i] = ccb ? ccb[i] : NULL;
        cs[i] = ccb && ccb_size ? ccb_size[i] : 0;
    }
    ds[count - 1] -= FLIP_PACKET_DW * 4;
    if (ds[count - 1]) {
        c[n] = NULL;
        cs[n] = 0;
        n++;
    }
    d[n - 1] = cmd;
    ds[n - 1] = 32;
    int has_ccb = ccb && ccb_size;

    if (s_env.submit(n, d, ds, has_ccb ? c : NULL, has_ccb ? cs : NULL) != 0)
        PASS(OVL_SUBMIT_FAILED);

    wait_and_draw(st, &canvas, label, value);

    /* The driver patches this copy in place, so every flip gets its own slot. */
    uint32_t *flip = (uint32_t *)((uint8_t *)s_env.gpu_mem + 0x1000 + (s_flip_slot++ % CMD_SLOTS) * 0x100);
    void *fd[1] = { flip };
    uint32_t fs[1] = { FLIP_PACKET_DW * 4 };
    int32_t ret = 0;
    for (int tries = 0; tries < 100; tries++) {
        memcpy(flip, last + last_dw - FLIP_PACKET_DW, FLIP_PACKET_DW * 4);
        __builtin_ia32_sfence();
        ret = FLIP(1, fd, fs, NULL, NULL);
        if (ret != FLIP_QUEUE_FULL)
            break;
        s_env.sleep_us(1000);
    }
    return ret;
#undef PASS
#undef FLIP
}
