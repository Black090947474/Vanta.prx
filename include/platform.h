// C interface between the PS4 layer (platform.c, overlay.c, render.c) and the C++ code.
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NO_TILE 0xFFFFFFFFu

// Drawing target: linear or tiled 32bpp display buffer.
typedef struct {
    uint8_t        *base;
    int             width, height;
    uint32_t        pitch;
    const uint32_t *tiles;
    int             tiles_per_row;
    uint8_t         ten_bit, bgr;
    int             scale;
} canvas_t;

int  char_w(const canvas_t *c);
int  char_h(const canvas_t *c);
void draw_fill(const canvas_t *c, int x, int y, int w, int h, uint32_t argb);
void draw_frame(const canvas_t *c, int x, int y, int w, int h, uint32_t argb);
void draw_text(const canvas_t *c, int x, int y, const char *s, uint32_t argb);
void draw_line(const canvas_t *c, int x0, int y0, int x1, int y1, uint32_t argb);
extern const uint8_t font_data[95][7];

typedef struct { uint64_t addr, size; } mem_region_t;

// Validated reads. Returns 0 and leaves nothing usable when any byte is unmapped.
int  mem_read(uint64_t addr, void *out, size_t size);
void mem_cache_reset(void);              // forget which pages were readable
int  mem_regions(mem_region_t *out, int max);  // data regions of the main module

void mem_module(uint64_t *base, uint64_t *size);
int  mem_next_heap(uint64_t from, mem_region_t *out);
void mem_self(uint64_t *lo, uint64_t *hi);
int  mem_write32(uint64_t addr, uint32_t value);
int  mem_swap64(uint64_t addr, uint64_t expect, uint64_t value);   // 1 when it held `expect` and now holds `value`
int  mem_read_live(uint64_t addr, void *out, size_t size);         // like mem_read without its cache: any thread
uint64_t plat_game_base(void);
int  mem_segments(mem_region_t *out, int max);
int  mem_read_code(uint64_t addr, void *out, size_t size);

int      plat_resolve_module(int allow_fallback);
void     plat_title(char id[17], char version[7]);
int      plat_psn_signed_in(int user, int *raw);
int      plat_hook_registration(void);   // display buffers, early in boot
void     plat_install(void);             // everything else; call until it is done
void     plat_remove(void);
int      plat_pad_hooked(void);
uint64_t plat_last_draw_us(void);
const char *plat_overlay_status(void);
size_t   plat_report(char *out, size_t size);
void     plat_set_running(int on);
void     plat_set_pad(int handle);
uint64_t plat_now_us(void);
void     plat_notify(const char *text);
int      plat_write_file(const char *path, const void *data, size_t size, int append);
long     plat_read_file(const char *path, void *data, size_t size);

// Implemented in C++, called from the game's own threads.
struct OrbisPadData;
void kyas_pad_filter(void *orbis_pad_data, int count);
int  kyas_draw_wanted(void);
void kyas_draw(const canvas_t *c);

#ifdef __cplusplus
}
#endif
