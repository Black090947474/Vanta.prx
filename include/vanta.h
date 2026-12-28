/*
 * vanta.h — Vanta.prx Main Plugin Header
 *
 * Central state, feature toggles, and forward declarations.
 */

#ifndef VANTA_H
#define VANTA_H

#include <stddef.h>
#include <stdint.h>
#include <stdatomic.h>
#include "config.h"
#include "types.h"

/* ------------------------------------------------------------------ */
/*  Version                                                           */
/* ------------------------------------------------------------------ */

#define VANTA_VERSION_MAJOR  1
#define VANTA_VERSION_MINOR  0
#define VANTA_VERSION_PATCH  0
#define VANTA_VERSION_U32    ((VANTA_VERSION_MAJOR << 16) | \
                              (VANTA_VERSION_MINOR << 8)  | \
                              VANTA_VERSION_PATCH)

/* ------------------------------------------------------------------ */
/*  Screen constants (1080p default, updated at runtime)              */
/* ------------------------------------------------------------------ */

#define SCREEN_W_DEFAULT  1920
#define SCREEN_H_DEFAULT  1080

/* ------------------------------------------------------------------ */
/*  Limits                                                            */
/* ------------------------------------------------------------------ */

/* Glyph cell of the 5x7 font at 2x scale */
#define CHAR_W  12
#define CHAR_H  16

#define MAX_ENTITIES        512
#define MAX_BLOCK_ENTITIES  256
#define MAX_ESP_DISTANCE    200.0f

/* ------------------------------------------------------------------ */
/*  Feature flags                                                     */
/* ------------------------------------------------------------------ */

#define CPS_MIN    1
#define CPS_MAX    20   /* each half-click must span a 60 Hz input poll */
#define REACH_MIN  30   /* tenths of a block */
#define REACH_MAX  70

typedef struct {
    int autoclick;          /* pulse R2 while held                    */
    int autoplace;          /* pulse L2 while held                    */
    int cps;                /* CPS_MIN..CPS_MAX                       */
    int player_esp;
    int hostile_esp;
    int passive_esp;
    int item_esp;
    int chest_esp;
    int hitboxes;           /* real 3D AABB instead of the 2D box     */
    int through_walls;      /* 0 = only entities flagged visible      */
    int tracers;
    int coord_hud;
    int reach;
    int reach_tenths;       /* REACH_MIN..REACH_MAX                   */
    int no_fall_damage;
    int force_day;
} vanta_features_t;

/* ------------------------------------------------------------------ */
/*  Menu state                                                        */
/* ------------------------------------------------------------------ */

typedef enum {
    MENU_CLOSED = 0,
    MENU_OPEN   = 1,
} menu_state_t;

enum {
    MI_AUTOCLICK, MI_AUTOPLACE, MI_CPS,
    MI_PLAYER, MI_HOSTILE, MI_PASSIVE, MI_ITEM, MI_CHEST,
    MI_HITBOX, MI_WALLHACK, MI_TRACER, MI_COORDS,
    MI_REACH, MI_REACH_DIST, MI_NOFALL, MI_DAY,
    MENU_ITEM_COUNT
};

typedef struct {
    menu_state_t state;
    int          cursor;
    uint32_t     prev_buttons;  /* edge detection                     */
    atomic_int   revision;      /* bumped on every visible change     */
} menu_ctx_t;

/* ------------------------------------------------------------------ */
/*  Framebuffer state                                                 */
/* ------------------------------------------------------------------ */

#define FB_MAX_BUFFERS  3

typedef struct {
    void*       buffers[FB_MAX_BUFFERS];   /* captured buffer addrs  */
    int         buffer_count;
    int         width;
    int         height;
    int         pitch;         /* bytes per row                       */
    int         current_index; /* buffer about to be flipped          */
    int         ready;         /* 1 if at least one buffer captured   */
} framebuffer_t;

/* ------------------------------------------------------------------ */
/*  Global plugin state                                               */
/* ------------------------------------------------------------------ */

typedef struct {
    /* lifecycle */
    atomic_int      running;        /* 0 = stopped, 1 = active      */
    atomic_int      initialized;    /* 1 after first successful init */

    atomic_int      pad_hooked;     /* game input really passes us  */
    uint64_t        click_r2_start; /* autoclick phase origin       */
    uint64_t        click_l2_start;

    /* module info */
    vanta_module_t  module;

    /* offsets */
    vanta_offsets_t offsets;

    /* features */
    vanta_features_t features;

    /* menu */
    menu_ctx_t      menu;

    /* framebuffer */
    framebuffer_t   fb;

    /* per-frame snapshot */
    vec3_t          local_pos;      /* local player position         */
    int             local_valid;    /* 1 if local_pos is good        */
    mat4_t          view_proj;      /* cached view-projection matrix */
    int             matrix_valid;   /* 1 if view_proj is good        */

    /* entity snapshot (filled once per frame, consumed by ESP) */
    read_entity_t       entities[MAX_ENTITIES];
    int                 entity_count;
    read_block_entity_t block_entities[MAX_BLOCK_ENTITIES];
    int                 block_entity_count;

} vanta_state_t;

/* ------------------------------------------------------------------ */
/*  Globals (defined in main.c)                                       */
/* ------------------------------------------------------------------ */

extern vanta_state_t g_vanta;

/* ------------------------------------------------------------------ */
/*  Module API — scanner.c                                            */
/* ------------------------------------------------------------------ */

/*
 * Scan module memory for a byte pattern.
 * Pattern format: "48 8B ?? 10 E8 ?? ?? ?? ??"
 *   - Two hex chars = exact byte match
 *   - "??" = wildcard (matches any byte)
 * Returns: address of first match, or 0 on failure.
 */
uint64_t aob_scan(uint64_t base, uint64_t size,
                  const char* pattern);

/* ------------------------------------------------------------------ */
/*  Module API — game.c                                               */
/* ------------------------------------------------------------------ */

/* Try to resolve module base and validate identity */
int  game_init(vanta_state_t* st);

/* Read all entities into snapshot arrays. Returns entity count. */
int  game_read_entities(vanta_state_t* st);

/* Read block entities (chests etc.). Returns count. */
int  game_read_block_entities(vanta_state_t* st);

/* Read the local player position. Returns 1 on success. */
int  game_read_local_player(vanta_state_t* st);

/* Read the view-projection matrix. Returns 1 on success. */
int  game_read_view_matrix(vanta_state_t* st);

/* Apply no-fall-damage (zero fall distance). */
void game_patch_fall_damage(vanta_state_t* st);

/* Platform hook (main.c): make a range writable. Returns 1 on success. */
int  make_writable(uint64_t addr, uint64_t size);

/* Apply or undo the reach override. */
void game_patch_reach(vanta_state_t* st, int enable);

/* Force daytime (write noon to world time). */
void game_patch_daytime(vanta_state_t* st);

/* ------------------------------------------------------------------ */
/*  Module API — render.c                                             */
/* ------------------------------------------------------------------ */

/* Framebuffer drawing primitives. All operate on a uint32_t* buffer. */
void draw_pixel(uint32_t* fb, int pitch, int x, int y,
                uint32_t color, int w, int h);
void draw_line(uint32_t* fb, int pitch, int x0, int y0,
               int x1, int y1, uint32_t color, int w, int h);
void draw_rect(uint32_t* fb, int pitch, int x, int y,
               int rw, int rh, uint32_t color, int sw, int sh);
void draw_filled_rect(uint32_t* fb, int pitch, int x, int y,
                      int rw, int rh, uint32_t color,
                      int sw, int sh);
void draw_char(uint32_t* fb, int pitch, int x, int y,
               char c, uint32_t color, int sw, int sh);
void draw_string(uint32_t* fb, int pitch, int x, int y,
                 const char* str, uint32_t color, int sw, int sh);

/* Alpha-blended filled rect */
void draw_filled_rect_alpha(uint32_t* fb, int pitch,
                            int x, int y, int rw, int rh,
                            uint32_t color, int sw, int sh);

/* ------------------------------------------------------------------ */
/*  Module API — esp.c                                                */
/* ------------------------------------------------------------------ */

/* Project world position to screen. Returns 1 if on-screen. */
int  world_to_screen(const mat4_t* vp, vec3_t world,
                     int screen_w, int screen_h,
                     vec2_t* out);

/* Render all ESP overlays for the current frame. */
void esp_render(vanta_state_t* st, uint32_t* fb);

/* ------------------------------------------------------------------ */
/*  Module API — menu.c                                               */
/* ------------------------------------------------------------------ */

/* Process input and update menu state. */
void menu_update(vanta_state_t* st, uint32_t buttons);

/* 1 if every offset (and the renderer) the item needs is available. */
int  menu_item_available(const vanta_state_t* st, int item);

/* Current menu line as text for a system notification. */
void menu_text(vanta_state_t* st, char* out, size_t size);

/* Render the menu overlay. */
void menu_render(vanta_state_t* st, uint32_t* fb);

/* ------------------------------------------------------------------ */
/*  Module API - pad.c                                                */
/* ------------------------------------------------------------------ */

typedef struct {
    uint32_t clear;     /* button bits to hide from the game */
    int      zero_r2;   /* also zero the analog trigger      */
    int      zero_l2;
} pad_verdict_t;

int           autoclick_phase(int held, int cps, uint64_t now_us, uint64_t* start_us);
pad_verdict_t pad_evaluate(vanta_state_t* st, uint32_t raw, uint64_t now_us);
int           import_find(uint64_t base, uint64_t size, uint64_t target,
                          uint64_t** slots, int count, int max);

#endif /* VANTA_H */
