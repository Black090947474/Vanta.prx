/*
 * config.h — Vanta.prx Offset Configuration
 *
 * GROUND TRUTH: Every value here is build-dependent.
 * Source:   UNKNOWN — requires reverse engineering of Minecraft Bedrock PS4 eboot.bin
 * Build:   Minecraft Bedrock Edition (PS4) — version unconfirmed
 * Address: All values are RVA (relative to module base) unless noted otherwise.
 *
 * OFFSET_UNKNOWN (0xDEADBEEF) is a sentinel. Any feature that reads an
 * UNKNOWN offset is gated at runtime and will not activate. The sentinel
 * is chosen so that an accidental dereference faults immediately.
 *
 * Each unknown has an RE RECIPE — the shortest path to find the real
 * value from a fresh eboot.bin in IDA/Ghidra.
 */

#ifndef VANTA_CONFIG_H
#define VANTA_CONFIG_H

#include <stdint.h>

/* ------------------------------------------------------------------ */
/*  Sentinel                                                          */
/* ------------------------------------------------------------------ */
#define OFFSET_UNKNOWN  0xDEADBEEFu

static inline int offset_valid(uint64_t off) {
    return off != (uint64_t)OFFSET_UNKNOWN;
}

/* ------------------------------------------------------------------ */
/*  Module identity — filled at runtime by scanner                    */
/* ------------------------------------------------------------------ */
typedef struct {
    uint64_t    base;           /* runtime base address of eboot.bin       */
    uint64_t    size;           /* image size (from ELF program headers)   */
    uint32_t    build_hash;     /* CRC32 of .text, 0 = not computed yet   */
} vanta_module_t;

/* ------------------------------------------------------------------ */
/*  Game offsets — one struct, one place, every value annotated        */
/* ------------------------------------------------------------------ */
typedef struct {
    /* --- Entity system -------------------------------------------- */

    /* OFF_ENTITY_LIST_PTR — pointer to the entity list / actor list
     * RE RECIPE:
     *   1. String search "minecraft:player" -> xref all
     *   2. Follow into the entity registry / EntityManager
     *   3. Find the function that iterates actors (large loop with
     *      vtable dispatch) — the base pointer loaded before the
     *      loop is the entity list
     *   4. Trace that pointer to its global / singleton
     */
    uint64_t entity_list_ptr;

    /* OFF_ENTITY_COUNT — count or capacity next to the list pointer
     * RE RECIPE: Usually at entity_list_ptr + 0x8 or + 0x10;
     *   confirm in the same iteration loop from the recipe above
     */
    uint64_t entity_count_off;

    /* OFF_ENTITY_STRIDE — size of one entity pointer slot
     * RE RECIPE: Disassemble the iteration loop; stride is the
     *   add/lea increment per iteration (commonly 0x8 for a pointer
     *   array, or struct size for inline storage)
     */
    uint32_t entity_stride;

    /* --- Per-entity fields (offsets from entity base) ------------- */

    /* OFF_ENTITY_POS — float[3] xyz position
     * RE RECIPE:
     *   1. In entity vtable, find getPosition / GetPosition
     *   2. The returned pointer's offset from `this` is the value
     *   3. Or: search "%.2f %.2f %.2f" (coordinate debug print)
     *      -> xref -> trace the three floats back to entity base
     */
    uint32_t entity_pos;

    /* OFF_ENTITY_TYPE_ID — int32 entity type identifier
     * RE RECIPE:
     *   1. String "minecraft:creeper" -> xref
     *   2. Find where the type string maps to an integer ID
     *   3. That integer's offset from entity base is the value
     *   4. Cross-check: Bedrock entity IDs: player=0x13F (319),
     *      creeper=0x21 (33), zombie=0x20 (32), skeleton=0x22 (34)
     */
    uint32_t entity_type_id;

    /* OFF_ENTITY_NAME — pointer to name string (char*)
     * RE RECIPE:
     *   1. Search for the nametag rendering function
     *   2. Trace the string pointer back to entity
     *   3. Or: search "getNameTag" string -> xref
     */
    uint32_t entity_name;

    /* OFF_ENTITY_HEALTH — float current HP
     * RE RECIPE:
     *   1. Search "minecraft:health" or "Health" attribute
     *   2. Find getAttribute -> returns float at offset
     *   3. Or: hook damage function, trace HP read
     */
    uint32_t entity_health;

    /* OFF_ENTITY_FLAGS — bitfield (alive, on-ground, etc.)
     * RE RECIPE:
     *   1. Find isAlive / isDead virtual function
     *   2. It reads a flags field -> that offset
     *   3. Bit 0 often = alive, bit 1 = on-ground (verify)
     */
    uint32_t entity_flags;

    /* OFF_ENTITY_AABB - float[6]: min xyz, max xyz (assumed inline; confirm)
     * RE RECIPE:
     *   1. In ReClass, open the local player near entity_pos
     *   2. Find 6 floats that move with you, where max-min is about
     *      0.6 / 1.8 / 0.6 for a standing player
     *   3. If the entity holds a pointer to them, adjust game.c
     */
    uint32_t entity_aabb;

    /* OFF_ENTITY_VISIBLE - uint8, nonzero while not hidden behind blocks
     * It is unknown whether this build stores such a flag at all.
     * RE RECIPE:
     *   1. Compare entity memory with a mob in view vs. behind a wall
     *   2. Keep bytes that flip every time, reject distance/angle flags
     */
    uint32_t entity_visible;

    /* --- Local player --------------------------------------------- */

    /* OFF_LOCAL_PLAYER — pointer to the local player entity
     * RE RECIPE:
     *   1. String "LocalPlayer" -> xref all
     *   2. Find the singleton getter / ClientInstance field
     *   3. Or: trace from the main game loop where input is
     *      dispatched to the controlled entity
     */
    uint64_t local_player_ptr;

    /* OFF_PLAYER_YAW / OFF_PLAYER_PITCH - float degrees in the local player
     * RE RECIPE:
     *   1. In ReClass, turn in place: yaw changes, position does not
     *   2. Look straight down: pitch reads 90, straight up -90
     *   3. Several copies exist; use the pair that turns the camera when written
     */
    uint32_t player_yaw;
    uint32_t player_pitch;

    /* --- Camera / view matrix ------------------------------------- */

    /* OFF_VIEW_MATRIX — float[4][4] view-projection matrix
     * RE RECIPE:
     *   1. Search for GNM draw calls (sceGnmDrawIndex, etc.)
     *   2. Trace matrix constant buffer uploads
     *   3. Find the 4x4 MVP matrix written per frame
     *   4. Or: search "projectionMatrix" / "viewMatrix" strings
     *   5. The matrix is usually in the LevelRenderer or Camera
     */
    uint64_t view_matrix_ptr;

    /* --- Block entities (chests, etc.) ----------------------------- */

    /* OFF_BLOCK_ENTITY_LIST — pointer to block entity registry
     * RE RECIPE:
     *   1. String "minecraft:chest" -> xref
     *   2. Find BlockEntityRegistry or the tile entity list
     *   3. Trace to the global/level pointer
     *   4. Or: "ChestBlockActor" string -> xref -> find list
     */
    uint64_t block_entity_list_ptr;

    /* OFF_BLOCK_ENTITY_POS — int32[3] block position (x, y, z)
     * RE RECIPE:
     *   1. In BlockActor vtable, find getPosition
     *   2. Returns BlockPos (3 ints) at offset from base
     */
    uint32_t block_entity_pos;

    /* OFF_BLOCK_ENTITY_TYPE — block entity type enum
     * RE RECIPE:
     *   1. In BlockActor vtable, find getType
     *   2. Returns enum at offset
     *   3. Chest = 1, EnderChest = 36 (verify on build)
     */
    uint32_t block_entity_type;

    /* --- Fall damage ----------------------------------------------- */

    /* OFF_FALL_DISTANCE — float fall distance tracker
     * RE RECIPE:
     *   1. Search "fall" or "fallDistance" string
     *   2. Find causeFallDamage function
     *   3. Trace the float it reads -> offset from entity
     *   4. Patching: NOP the damage call, or write 0.0f each frame
     */
    uint32_t fall_distance;

    /* --- Reach ----------------------------------------------------- */

    /* OFF_REACH - RVA of the float used as attack pick range
     * RE RECIPE:
     *   1. Xref the attack/pick raycast and follow its max distance
     *   2. If it is loaded from a constant, that constant's RVA is the
     *      value; confirm no unrelated code reads the same constant
     */
    uint64_t reach_ptr;

    /* --- Day/night cycle ------------------------------------------ */

    /* OFF_DAY_TIME — int32 or float, current world time (ticks)
     * RE RECIPE:
     *   1. String "daylight_cycle" or "doDaylightCycle" -> xref
     *   2. Find the Level::setTimeOfDay or similar
     *   3. Trace the time variable -> offset from Level pointer
     *   4. Force daytime by writing 6000 (noon) each tick
     */
    uint64_t day_time_ptr;

} vanta_offsets_t;

/* ------------------------------------------------------------------ */
/*  Default config — everything unknown                               */
/* ------------------------------------------------------------------ */
static inline vanta_offsets_t vanta_offsets_default(void) {
    vanta_offsets_t o;

    o.entity_list_ptr     = OFFSET_UNKNOWN;
    o.entity_count_off    = OFFSET_UNKNOWN;
    o.entity_stride       = 0x8;  /* assumption: pointer array */

    o.entity_pos          = OFFSET_UNKNOWN;
    o.entity_type_id      = OFFSET_UNKNOWN;
    o.entity_name         = OFFSET_UNKNOWN;
    o.entity_health       = OFFSET_UNKNOWN;
    o.entity_flags        = OFFSET_UNKNOWN;
    o.entity_aabb         = OFFSET_UNKNOWN;
    o.entity_visible      = OFFSET_UNKNOWN;
    o.reach_ptr           = OFFSET_UNKNOWN;

    o.local_player_ptr    = OFFSET_UNKNOWN;
    o.player_yaw          = OFFSET_UNKNOWN;
    o.player_pitch        = OFFSET_UNKNOWN;
    o.view_matrix_ptr     = OFFSET_UNKNOWN;

    o.block_entity_list_ptr = OFFSET_UNKNOWN;
    o.block_entity_pos    = OFFSET_UNKNOWN;
    o.block_entity_type   = OFFSET_UNKNOWN;

    o.fall_distance       = OFFSET_UNKNOWN;
    o.day_time_ptr        = OFFSET_UNKNOWN;

    return o;
}

#endif /* VANTA_CONFIG_H */
