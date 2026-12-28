/* vanta.h - shared state and module APIs */
#ifndef VANTA_H
#define VANTA_H

#include <stddef.h>
#include <stdint.h>
#include <stdatomic.h>
#include "config.h"
#include "types.h"

#define VANTA_VERSION_TEXT "Vanta 2.6"

#define MAX_ENTITIES        512
#define MAX_BLOCK_ENTITIES  256
#define MAX_ESP_DISTANCE    200.0f
#define MAX_CRUMBS          512

#define CPS_MIN    1
#define CPS_MAX    20
#define REACH_MIN  30   /* tenths of a block */
#define REACH_MAX  70

/* ---- Panels and modules (table in modules.c) ---------------------- */

enum {
    PANEL_COMBAT, PANEL_CHAT, PANEL_MOVEMENT, PANEL_EXTRAS, PANEL_PLAYER, PANEL_ESP,
    PANEL_RENDER, PANEL_COLOR, PANEL_WORLD, PANEL_XRAY, PANEL_HUB, PANEL_COUNT
};

enum {
    /* Combat */
    M_KILLAURA, M_AURA_RANGE, M_AIMBOT, M_CRITICALS, M_AUTOCLICK, M_CPS, M_REACH, M_REACH_DIST,
    M_ANTIKNOCKBACK, M_AUTODISCONNECT, M_PROJECTILES, M_AUTOARMOR, M_AUTOSOUP,
    /* Chat */
    M_ANTICENSOR, M_DOLANSPEAK, M_AUTOACCEPT,
    /* Movement */
    M_NOFALL, M_SPRINT, M_FLIGHT, M_DOLPHIN, M_GLIDE, M_SNEAK, M_SPIDER, M_FASTLADDER, M_STEP,
    M_NOSLOWDOWN,
    /* Extras */
    M_AUTOBUILD, M_INVHELPER, M_JUMPPREDICT, M_BOWAIMBOT, M_AUTOPOTION,
    /* Player */
    M_AUTOTOOL, M_RESPAWN, M_SPEEDMINE, M_AUTOFISH, M_DERP, M_FREECAM, M_FASTPLACE, M_TIMER,
    /* ESP */
    M_ESP_PLAYER, M_ESP_HOSTILE, M_ESP_PASSIVE, M_ESP_ITEM, M_ESP_CHEST, M_HITBOX, M_THROUGHWALLS,
    /* Render */
    M_BRIGHT, M_TRACER, M_BREADCRUMB, M_NAMETAGS, M_WIREFRAME, M_STATUSHUD, M_COORDS,
    /* Color */
    M_RED, M_GREEN, M_BLUE, M_RANDOM, M_RESET,
    /* World */
    M_XRAY, M_AUTOSIGN, M_NUKER, M_AUTOFARM, M_CHESTSTEALER, M_VEHICLE1HIT, M_MCFRIENDS,
    M_CHESTXPLODER, M_FORCEDAY,
    /* Xray blocks */
    M_X_DIAMOND, M_X_EMERALD, M_X_GOLD, M_X_IRON, M_X_REDSTONE, M_X_LAPIS, M_X_COPPER, M_X_COAL,
    M_X_DEBRIS,
    /* Hub */
    M_SHOW_COMBAT, M_SHOW_CHAT, M_SHOW_MOVEMENT, M_SHOW_EXTRAS, M_SHOW_PLAYER, M_SHOW_ESP,
    M_SHOW_RENDER, M_SHOW_COLOR, M_SHOW_WORLD, M_SHOW_XRAY, M_TEAMMODE, M_MODPRIORITY,
    M_COUNT
};

typedef enum { KIND_TOGGLE, KIND_INT, KIND_TENTHS, KIND_ACTION } module_kind_t;

typedef struct {
    const char   *name;
    const char   *desc;
    uint8_t       panel;
    uint8_t       kind;
    int16_t       def, min, max, step;
} module_def_t;

extern const module_def_t g_modules[M_COUNT];
extern const char *const  g_panel_names[PANEL_COUNT];

/* ---- Byte patches loaded from vanta.ini --------------------------- */

#define PATCH_MAX_BYTES 16
#define PATCH_MAX       64

typedef struct {
    int      module;
    uint64_t rva;
    uint8_t  expect[PATCH_MAX_BYTES], bytes[PATCH_MAX_BYTES];
    uint8_t  len;
    uint8_t  valid;     /* expected bytes were found in the running game */
    uint8_t  applied;
} patch_t;

/* ---- Controller sample ---------------------------------------------- */

typedef struct {
    uint32_t buttons;
    uint8_t  lx, ly, rx, ry;    /* 128 = centred */
} pad_input_t;

/* ---- Menu geometry in UI units (gui.c draws it, modules.c hit-tests it) */

#define UI_COL_W   130
#define UI_GAP     10
#define UI_HEAD    15
#define UI_ROW     13
#define UI_TOTAL_W (6 * UI_COL_W + 5 * UI_GAP)

typedef struct { int x, y; } ui_pos_t;

#define NO_TILE 0xFFFFFFFFu

/* ---- Drawing target ------------------------------------------------ */

typedef struct {
    uint8_t        *base;
    int             width, height;
    uint32_t        pitch;       /* pixels, linear targets only           */
    const uint32_t *tiles;       /* byte offset per 8x8 tile, or NULL     */
    int             tiles_per_row;
    uint8_t         ten_bit;     /* 2:10:10:10 instead of 8:8:8:8         */
    uint8_t         bgr;         /* blue in the low bits                  */
    int             scale;       /* font / UI scale                       */
} canvas_t;

/* ---- Overlay state (overlay.c) ------------------------------------- */

typedef enum {
    OVL_NO_HOOK, OVL_SEARCHING, OVL_ACTIVE, OVL_NO_FLIP_PACKET, OVL_NO_TARGET,
    OVL_NO_ACCESS, OVL_SUBMIT_FAILED, OVL_TIMEOUT, OVL_NO_DRIVER, OVL_NO_MEMORY
} overlay_status_t;

/* ---- Global state --------------------------------------------------- */

typedef struct {
    atomic_int      running;
    atomic_int      modules_seen; /* modules the kernel reported, for diagnostics */
    atomic_int      pad_hooked;
    atomic_int      overlay_status;
    atomic_ullong   last_draw_us;
    atomic_int      aura_fire;       /* aim logic asks for attack clicks  */
    atomic_uint     raw_buttons;
    atomic_flag     snap_lock;       /* guards the per-frame game data    */

    vanta_module_t  module;
    vanta_offsets_t offsets;
    patch_t         patches[PATCH_MAX];
    int             patch_count;

    int             value[M_COUNT];
    int             menu_open;
    int             cursor;          /* module id last pointed at         */
    int             hover;           /* the crosshair is on `cursor`      */
    int             drag;            /* slider being dragged, or -1       */
    float           ptr_x, ptr_y;    /* crosshair, in UI units            */
    uint64_t        ptr_time;
    uint64_t        opened_us;       /* when the menu was opened          */
    atomic_int      ui_w, ui_h;      /* screen size in UI units           */
    int             text_only;       /* menu is shown as notifications    */
    int             snap_w, snap_h;  /* size the crosshair was placed for */
    uint32_t        prev_buttons;
    uint64_t        repeat_at;
    atomic_int      revision;
    uint64_t        click_r2_start, click_l2_start;

    vec3_t          local_pos;
    int             local_valid;
    mat4_t          view_proj;
    int             matrix_valid;
    read_entity_t       entities[MAX_ENTITIES];
    int                 entity_count;
    read_block_entity_t block_entities[MAX_BLOCK_ENTITIES];
    int                 block_entity_count;
    vec3_t          crumbs[MAX_CRUMBS];
    int             crumb_count, crumb_next;
} vanta_state_t;

extern vanta_state_t g_vanta;

/* scanner.c */
uint64_t aob_scan(uint64_t base, uint64_t size, const char *pattern);
int      mem_contains(const void *mem, size_t size, const char *text);

/* main.c (platform) */
int make_writable(uint64_t addr, uint64_t size);   /* data: RW    */
int make_code_writable(uint64_t addr, uint64_t size);
/* Adds CPU read/write where missing. Returns how many bytes from addr are usable. */
uint64_t make_cpu_accessible(uint64_t addr, uint64_t size);
int is_cpu_readable(uint64_t addr, uint64_t size);

/* game.c */
int  game_init(vanta_state_t *st);
int  game_read_entities(vanta_state_t *st);
int  game_read_block_entities(vanta_state_t *st);
int  game_read_local_player(vanta_state_t *st);
int  game_read_view_matrix(vanta_state_t *st);
void game_patch_fall_damage(vanta_state_t *st);
void game_patch_reach(vanta_state_t *st, int enable);
void game_patch_daytime(vanta_state_t *st);
int  game_write_angles(vanta_state_t *st, float yaw, float pitch);

/* aim.c */
void aim_angles(vec3_t from, vec3_t to, float drop, float *yaw, float *pitch);
void aim_tick(vanta_state_t *st);

/* ini.c - returns 1 ok, 0 malformed, -1 made for another game build */
int  ini_parse(vanta_state_t *st, char *text);
void patches_sync(vanta_state_t *st, int force_off);

/* modules.c */
void     modules_defaults(vanta_state_t *st);
int      module_available(const vanta_state_t *st, int id);
int      module_active(const vanta_state_t *st, int id);  /* available and on */
int      panel_visible(const vanta_state_t *st, int panel);
void     module_format(const vanta_state_t *st, int id, char *out, size_t size);
void     menu_text(vanta_state_t *st, char *out, size_t size);
void     menu_update(vanta_state_t *st, const pad_input_t *in, uint64_t now_us);
int      menu_row_pos(const vanta_state_t *st, int id, ui_pos_t *out);
int      menu_hit(const vanta_state_t *st, float x, float y);
uint32_t theme_accent(const vanta_state_t *st);
extern const int8_t g_layout[6][3];                        /* panels per column */

/* pad.c */
typedef struct {
    uint32_t clear, set;
    int      zero_r2, zero_l2, full_r2, center_sticks;
} pad_verdict_t;
int           autoclick_phase(int held, int cps, uint64_t now_us, uint64_t *start_us);
pad_verdict_t pad_evaluate(vanta_state_t *st, const pad_input_t *in, uint64_t now_us);
int           import_find(uint64_t base, uint64_t size, uint64_t target,
                          uint64_t **slots, int count, int max);

/* render.c - colours are 0xAARRGGBB, drawing is opaque */
extern const uint8_t font_data[95][7];
int  char_w(const canvas_t *c);
int  char_h(const canvas_t *c);
void draw_fill(const canvas_t *c, int x, int y, int w, int h, uint32_t color);
void draw_frame(const canvas_t *c, int x, int y, int w, int h, uint32_t color);
void draw_line(const canvas_t *c, int x0, int y0, int x1, int y1, uint32_t color);
void draw_text(const canvas_t *c, int x, int y, const char *s, uint32_t color);

/* gui.c / esp.c */
void gui_render(vanta_state_t *st, const canvas_t *c);
void hud_render(vanta_state_t *st, const canvas_t *c);
int  world_to_screen(const mat4_t *vp, vec3_t world, int w, int h, vec2_t *out);
void esp_render(vanta_state_t *st, const canvas_t *c);

/* overlay.c */
typedef int32_t (*gnm_submit_fn)(uint32_t, void **, uint32_t *, void **, uint32_t *);
typedef int32_t (*gnm_flip_fn)(uint32_t, void **, uint32_t *, void **, uint32_t *,
                               uint32_t, uint32_t, uint32_t, int64_t);
typedef int32_t (*gnm_flip_wl_fn)(uint32_t, uint32_t, void **, uint32_t *, void **, uint32_t *,
                                  uint32_t, uint32_t, uint32_t, int64_t);
typedef struct {
    gnm_submit_fn  submit;
    gnm_flip_fn    flip;
    gnm_flip_wl_fn flip_wl;
    void         (*sleep_us)(uint32_t);
    uint64_t     (*now_us)(void);
    void          *gpu_mem;      /* CPU+GPU visible, OVERLAY_MEM bytes     */
} overlay_env_t;
#define OVERLAY_MEM 0x4000

/* What the game told libSceVideoOut about a display buffer */
typedef struct { uint32_t format, tiling, width, height, pitch; } display_attr_t;
void    overlay_register(int start, void *const *addrs, int num, const display_attr_t *attr);
/* For flips that carry no command buffers: draw now, the caller flips after. */
void    overlay_present(vanta_state_t *st, uint32_t index);
void    overlay_codes(char *out, size_t size);
void    overlay_init(const overlay_env_t *env);
int     overlay_wanted(const vanta_state_t *st);
int32_t overlay_flip(vanta_state_t *st, int use_wl, uint32_t wl, uint32_t count,
                     void **dcb, uint32_t *dcb_size, void **ccb, uint32_t *ccb_size,
                     uint32_t vo, uint32_t index, uint32_t mode, int64_t arg);
uint32_t tile_offset(uint32_t x, uint32_t y, uint32_t pitch);
const char *overlay_status_text(int status);
/* Command buffers submitted without a flip can hold the display target too. */
void overlay_note_submit(vanta_state_t *st, uint32_t count, void **dcb, uint32_t *dcb_size);
/* Human-readable diagnostics, returns the length written. */
size_t overlay_report(char *out, size_t size);

static inline void snap_lock(vanta_state_t *st) {
    while (atomic_flag_test_and_set_explicit(&st->snap_lock, memory_order_acquire))
        __builtin_ia32_pause();
}
static inline void snap_unlock(vanta_state_t *st) {
    atomic_flag_clear_explicit(&st->snap_lock, memory_order_release);
}

#endif
