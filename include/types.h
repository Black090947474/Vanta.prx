/*
 * types.h — Vanta.prx Game Type Definitions
 *
 * Math types are known. Game struct layouts are UNKNOWN — the
 * field offsets in config.h are used to access raw memory.
 * These types describe what we READ, not the actual in-memory layout.
 */

#ifndef VANTA_TYPES_H
#define VANTA_TYPES_H

#include <stdint.h>
#include <math.h>

/* ------------------------------------------------------------------ */
/*  Math primitives                                                   */
/* ------------------------------------------------------------------ */

typedef struct {
    float x, y, z;
} vec3_t;

typedef struct {
    float x, y;
} vec2_t;

/* Row-major 4x4 matrix.
 * Coordinate system: Minecraft uses Y-up, right-handed.
 * The view-projection matrix must be confirmed from the actual
 * engine — Bedrock may store column-major internally. */
typedef struct {
    float m[4][4];
} mat4_t;

/* ------------------------------------------------------------------ */
/*  Color (ARGB for PS4 framebuffer, which is typically BGRA)         */
/* ------------------------------------------------------------------ */

typedef struct {
    uint8_t b, g, r, a;
} color_t;

static inline uint32_t color_pack(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    /* BGRA pixel order for PS4 framebuffer */
    return ((uint32_t)a << 24) | ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
}

/* ------------------------------------------------------------------ */
/*  Predefined colors                                                 */
/* ------------------------------------------------------------------ */

#define CLR_WHITE       color_pack(255, 255, 255, 255)
#define CLR_BLACK       color_pack(0,   0,   0,   255)
#define CLR_RED         color_pack(255, 60,  60,  255)
#define CLR_GREEN       color_pack(60,  255, 60,  255)
#define CLR_BLUE        color_pack(60,  120, 255, 255)
#define CLR_YELLOW      color_pack(255, 255, 60,  255)
#define CLR_ORANGE      color_pack(255, 165, 0,   255)
#define CLR_PURPLE      color_pack(180, 60,  255, 255)
#define CLR_CYAN        color_pack(60,  255, 255, 255)
#define CLR_MAGENTA     color_pack(255, 60,  255, 255)
#define CLR_GRAY        color_pack(128, 128, 128, 200)
#define CLR_DARK_BG     color_pack(20,  20,  30,  180)
#define CLR_MENU_BG     color_pack(10,  10,  20,  210)
#define CLR_MENU_SEL    color_pack(80,  40,  140, 220)
#define CLR_MENU_BORDER color_pack(120, 60,  200, 255)

/* ------------------------------------------------------------------ */
/*  Entity classification                                             */
/* ------------------------------------------------------------------ */

typedef enum {
    ENT_UNKNOWN      = 0,
    ENT_PLAYER       = 1,
    ENT_HOSTILE_MOB  = 2,
    ENT_PASSIVE_MOB  = 3,
    ENT_ITEM_DROP    = 4,
    ENT_PROJECTILE   = 5,
} entity_class_t;

/*
 * Bedrock entity type IDs (from wiki, NOT memory-verified).
 * These are runtime IDs, not the string identifiers.
 * The actual IDs on PS4 must be confirmed in the binary.
 *
 * Source: Minecraft Wiki entity type enum (may differ on PS4 build)
 */
#define MCBE_TYPE_PLAYER    319  /* 0x13F */
#define MCBE_TYPE_ZOMBIE    32
#define MCBE_TYPE_SKELETON  34
#define MCBE_TYPE_CREEPER   33
#define MCBE_TYPE_SPIDER    35
#define MCBE_TYPE_ENDERMAN  38
#define MCBE_TYPE_SLIME     37
#define MCBE_TYPE_GHAST     41
#define MCBE_TYPE_BLAZE     43
#define MCBE_TYPE_WITCH     45
#define MCBE_TYPE_WITHER_SKELETON 48
#define MCBE_TYPE_COW       11
#define MCBE_TYPE_PIG       12
#define MCBE_TYPE_SHEEP     13
#define MCBE_TYPE_CHICKEN   10
#define MCBE_TYPE_WOLF      14
#define MCBE_TYPE_VILLAGER  15
#define MCBE_TYPE_ITEM      64  /* dropped item entity */

/* Classify entity type ID into our ESP categories */
static inline entity_class_t classify_entity(int32_t type_id) {
    if (type_id == MCBE_TYPE_PLAYER)
        return ENT_PLAYER;

    if (type_id == MCBE_TYPE_ITEM)
        return ENT_ITEM_DROP;

    /* hostile mobs */
    switch (type_id) {
        case MCBE_TYPE_ZOMBIE:
        case MCBE_TYPE_SKELETON:
        case MCBE_TYPE_CREEPER:
        case MCBE_TYPE_SPIDER:
        case MCBE_TYPE_ENDERMAN:
        case MCBE_TYPE_SLIME:
        case MCBE_TYPE_GHAST:
        case MCBE_TYPE_BLAZE:
        case MCBE_TYPE_WITCH:
        case MCBE_TYPE_WITHER_SKELETON:
            return ENT_HOSTILE_MOB;
        default:
            break;
    }

    /* passive mobs */
    switch (type_id) {
        case MCBE_TYPE_COW:
        case MCBE_TYPE_PIG:
        case MCBE_TYPE_SHEEP:
        case MCBE_TYPE_CHICKEN:
        case MCBE_TYPE_WOLF:
        case MCBE_TYPE_VILLAGER:
            return ENT_PASSIVE_MOB;
        default:
            break;
    }

    return ENT_UNKNOWN;
}

/* Color for each entity class */
static inline uint32_t entity_color(entity_class_t cls) {
    switch (cls) {
        case ENT_PLAYER:      return CLR_RED;
        case ENT_HOSTILE_MOB: return CLR_ORANGE;
        case ENT_PASSIVE_MOB: return CLR_GREEN;
        case ENT_ITEM_DROP:   return CLR_CYAN;
        case ENT_PROJECTILE:  return CLR_YELLOW;
        default:              return CLR_WHITE;
    }
}

/* ------------------------------------------------------------------ */
/*  Chest / block entity types                                        */
/* ------------------------------------------------------------------ */

#define BLOCK_ENT_CHEST       1
#define BLOCK_ENT_ENDER_CHEST 36
#define BLOCK_ENT_TRAPPED_CHEST 0  /* unknown — verify in binary */
#define BLOCK_ENT_BARREL      0    /* unknown — verify in binary */

/* ------------------------------------------------------------------ */
/*  Read entity — what we extract from memory                         */
/* ------------------------------------------------------------------ */

typedef struct {
    uint64_t        ptr;        /* runtime address of the entity      */
    vec3_t          pos;        /* world position                     */
    int32_t         type_id;    /* Bedrock entity type ID             */
    entity_class_t  cls;        /* our classification                 */
    float           health;     /* current HP, -1 if unknown          */
    vec3_t          box_min;    /* world AABB, only if has_box         */
    vec3_t          box_max;
    int             has_box;
    int             visible;    /* 1 unless the game says otherwise   */
    float           distance;   /* distance from local player         */
    char            name[64];   /* name tag, empty if none            */
    int             valid;      /* 1 if read succeeded                */
} read_entity_t;

typedef struct {
    vec3_t          pos;        /* block position (ints cast to float)*/
    int32_t         type;       /* block entity type enum             */
    float           distance;   /* distance from local player         */
    int             valid;
} read_block_entity_t;

/* ------------------------------------------------------------------ */
/*  Math helpers                                                      */
/* ------------------------------------------------------------------ */

static inline float vec3_dist(vec3_t a, vec3_t b) {
    float dx = a.x - b.x;
    float dy = a.y - b.y;
    float dz = a.z - b.z;
    return sqrtf(dx*dx + dy*dy + dz*dz);
}

static inline int float_sane(float f) {
    return isfinite(f) && fabsf(f) < 1e8f;
}

static inline int vec3_sane(vec3_t v) {
    return float_sane(v.x) && float_sane(v.y) && float_sane(v.z);
}

#endif /* VANTA_TYPES_H */
