/*
 * game.c — Game Memory Reader
 *
 * Reads entities, local player, matrices from game memory.
 * Every read is validated: null checks, range checks, NaN checks.
 * Partial read = failure, never zero-fill.
 *
 * We are running in-process (injected into the game via GoldHEN),
 * so memory reads are direct pointer dereferences — no IPC needed.
 */

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include "vanta.h"

/* ------------------------------------------------------------------ */
/*  Safe memory read helpers                                          */
/* ------------------------------------------------------------------ */

/* Check if address falls within expected module range */
static int addr_in_module(const vanta_state_t* st, uint64_t addr) {
    if (!st->module.base || !st->module.size)
        return 0;
    /* Allow some slack for heap — game objects may be on heap,
     * not in the module itself. We check for obviously bad ptrs. */
    return addr > 0x10000 && addr < 0x7FFFFFFFFFFF;
}

/* Safe read of a pointer (uint64_t) from memory */
static int safe_read_ptr(const vanta_state_t* st, uint64_t addr, uint64_t* out) {
    if (!addr_in_module(st, addr))
        return 0;

    volatile uint64_t* p = (volatile uint64_t*)addr;
    uint64_t val = *p;

    if (!val || val == OFFSET_UNKNOWN)
        return 0;

    *out = val;
    return 1;
}

/* Safe read of a float from memory */
static int safe_read_float(const vanta_state_t* st, uint64_t addr, float* out) {
    if (!addr_in_module(st, addr))
        return 0;

    volatile float* p = (volatile float*)addr;
    float val = *p;

    if (!float_sane(val))
        return 0;

    *out = val;
    return 1;
}

/* Safe read of a vec3 from memory */
static int safe_read_vec3(const vanta_state_t* st, uint64_t addr, vec3_t* out) {
    if (!addr_in_module(st, addr))
        return 0;

    volatile float* p = (volatile float*)addr;
    vec3_t v;
    v.x = p[0];
    v.y = p[1];
    v.z = p[2];

    if (!vec3_sane(v))
        return 0;

    *out = v;
    return 1;
}

/* Safe read of an int32 from memory */
static int safe_read_i32(const vanta_state_t* st, uint64_t addr, int32_t* out) {
    if (!addr_in_module(st, addr))
        return 0;

    volatile int32_t* p = (volatile int32_t*)addr;
    *out = *p;
    return 1;
}

/* Safe read of a string (up to max_len) from memory */
static int safe_read_str(const vanta_state_t* st, uint64_t addr,
                         char* out, int max_len) {
    if (!addr_in_module(st, addr))
        return 0;

    const char* p = (const char*)addr;
    int i;
    for (i = 0; i < max_len - 1; i++) {
        char c = p[i];
        if (c == '\0')
            break;
        /* reject non-printable */
        if (c < 0x20 || c > 0x7E) {
            out[0] = '\0';
            return 0;
        }
        out[i] = c;
    }
    out[i] = '\0';
    return 1;
}

/* Safe read of a 4x4 matrix from memory */
static int safe_read_mat4(const vanta_state_t* st, uint64_t addr, mat4_t* out) {
    if (!addr_in_module(st, addr))
        return 0;

    volatile float* p = (volatile float*)addr;
    for (int i = 0; i < 4; i++) {
        for (int j = 0; j < 4; j++) {
            float v = p[i * 4 + j];
            if (!isfinite(v))
                return 0;
            out->m[i][j] = v;
        }
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/*  Module init                                                       */
/* ------------------------------------------------------------------ */

int game_init(vanta_state_t* st) {
    /*
     * To find the module base:
     * 1. The GoldHEN plugin runs inside the game process
     * 2. We can iterate loaded modules via sceKernelGetModuleInfo
     * 3. Find "eboot.bin" and get its base + size
     *
     * This is a runtime operation — we cannot hardcode the base.
     * The base varies per CUSA and even per boot (ASLR).
     *
     * IMPLEMENTATION NOTE:
     * On PS4, use sceKernelGetModuleInfoByName or iterate modules
     * with sceKernelGetModuleList to find the main executable.
     * The GoldHEN SDK may provide helpers for this.
     *
     * For now, we set up the structure. The actual module resolution
     * uses PS4 kernel calls that must be linked against libkernel.
     */

    /* Will be filled by the platform-specific init in main.c */
    if (!st->module.base || !st->module.size) {
        return 0;
    }

    /* Validate: module size should be reasonable for a game binary */
    if (st->module.size < 0x100000 || st->module.size > 0x200000000ULL) {
        st->module.base = 0;
        return 0;
    }

    return 1;
}

/* ------------------------------------------------------------------ */
/*  Entity reading                                                    */
/* ------------------------------------------------------------------ */

int game_read_entities(vanta_state_t* st) {
    st->entity_count = 0;

    if (!offset_valid(st->offsets.entity_list_ptr))
        return 0;

    /* Resolve entity list base pointer */
    uint64_t list_base = 0;
    if (!safe_read_ptr(st, st->module.base + st->offsets.entity_list_ptr,
                       &list_base))
        return 0;

    /* Read entity count */
    int32_t count = 0;
    if (offset_valid(st->offsets.entity_count_off)) {
        if (!safe_read_i32(st, st->module.base + st->offsets.entity_list_ptr
                           + st->offsets.entity_count_off, &count))
            return 0;
    } else {
        count = MAX_ENTITIES; /* scan up to max if count unknown */
    }

    /* Clamp */
    if (count <= 0)
        return 0;
    if (count > MAX_ENTITIES)
        count = MAX_ENTITIES;

    uint32_t stride = st->offsets.entity_stride;
    if (stride == 0) stride = 8;

    int valid_count = 0;
    for (int i = 0; i < count && valid_count < MAX_ENTITIES; i++) {
        read_entity_t* ent = &st->entities[valid_count];
        memset(ent, 0, sizeof(*ent));
        ent->valid = 0;
        ent->health = -1.0f;

        /* Read entity pointer from list */
        uint64_t ent_ptr = 0;
        if (!safe_read_ptr(st, list_base + (uint64_t)i * stride, &ent_ptr))
            continue;

        ent->ptr = ent_ptr;

        /* Read position */
        if (offset_valid(st->offsets.entity_pos)) {
            if (!safe_read_vec3(st, ent_ptr + st->offsets.entity_pos, &ent->pos))
                continue;
        } else {
            continue; /* can't do ESP without position */
        }

        /* Read type ID */
        if (offset_valid(st->offsets.entity_type_id)) {
            safe_read_i32(st, ent_ptr + st->offsets.entity_type_id,
                          &ent->type_id);
        }

        /* Classify */
        ent->cls = classify_entity(ent->type_id);

        /* Read health (optional) */
        if (offset_valid(st->offsets.entity_health)) {
            safe_read_float(st, ent_ptr + st->offsets.entity_health,
                            &ent->health);
        }

        /* Read name (optional) */
        if (offset_valid(st->offsets.entity_name)) {
            uint64_t name_ptr = 0;
            if (safe_read_ptr(st, ent_ptr + st->offsets.entity_name, &name_ptr)) {
                safe_read_str(st, name_ptr, ent->name, sizeof(ent->name));
            }
        }

        if (offset_valid(st->offsets.entity_aabb)) {
            uint64_t a = ent_ptr + st->offsets.entity_aabb;
            ent->has_box = safe_read_vec3(st, a, &ent->box_min) &&
                           safe_read_vec3(st, a + 12, &ent->box_max) &&
                           ent->box_max.x > ent->box_min.x && ent->box_max.x - ent->box_min.x < 32.0f &&
                           ent->box_max.y > ent->box_min.y && ent->box_max.y - ent->box_min.y < 32.0f &&
                           ent->box_max.z > ent->box_min.z && ent->box_max.z - ent->box_min.z < 32.0f;
        }

        ent->visible = 1;
        if (offset_valid(st->offsets.entity_visible)) {
            uint64_t a = ent_ptr + st->offsets.entity_visible;
            if (addr_in_module(st, a))
                ent->visible = *(volatile uint8_t*)a != 0;
        }

        /* Compute distance from local player */
        if (st->local_valid) {
            ent->distance = vec3_dist(st->local_pos, ent->pos);
        } else {
            ent->distance = 0.0f;
        }

        /* Skip entities too far away */
        if (st->local_valid && ent->distance > MAX_ESP_DISTANCE)
            continue;

        ent->valid = 1;
        valid_count++;
    }

    st->entity_count = valid_count;
    return valid_count;
}

/* ------------------------------------------------------------------ */
/*  Block entity reading (chests etc.)                                */
/* ------------------------------------------------------------------ */

int game_read_block_entities(vanta_state_t* st) {
    st->block_entity_count = 0;

    if (!offset_valid(st->offsets.block_entity_list_ptr))
        return 0;

    uint64_t list_base = 0;
    if (!safe_read_ptr(st, st->module.base + st->offsets.block_entity_list_ptr,
                       &list_base))
        return 0;

    /*
     * Block entity iteration is game-specific.
     * Bedrock may use a hash map, a linear array, or a spatial
     * structure for block entities. Without the actual struct
     * layout, we assume a pointer array similar to entities.
     *
     * RE RECIPE for the actual iteration:
     *   1. Find ChestBlockActor vtable
     *   2. Trace where chests are iterated (rendering or tick)
     *   3. That loop reveals the container structure
     */

    /* Placeholder iteration — needs real struct layout */
    int valid_count = 0;
    for (int i = 0; i < MAX_BLOCK_ENTITIES && valid_count < MAX_BLOCK_ENTITIES; i++) {
        read_block_entity_t* be = &st->block_entities[valid_count];
        memset(be, 0, sizeof(*be));
        be->valid = 0;

        uint64_t be_ptr = 0;
        if (!safe_read_ptr(st, list_base + (uint64_t)i * 8, &be_ptr))
            continue;

        /* Read block position (3 ints) */
        if (offset_valid(st->offsets.block_entity_pos)) {
            int32_t bx, by, bz;
            if (!safe_read_i32(st, be_ptr + st->offsets.block_entity_pos, &bx) ||
                !safe_read_i32(st, be_ptr + st->offsets.block_entity_pos + 4, &by) ||
                !safe_read_i32(st, be_ptr + st->offsets.block_entity_pos + 8, &bz))
                continue;
            be->pos.x = (float)bx + 0.5f; /* center of block */
            be->pos.y = (float)by + 0.5f;
            be->pos.z = (float)bz + 0.5f;
        } else {
            continue;
        }

        /* Read type */
        if (offset_valid(st->offsets.block_entity_type)) {
            safe_read_i32(st, be_ptr + st->offsets.block_entity_type, &be->type);
        }

        /* Only keep chests */
        if (be->type != BLOCK_ENT_CHEST &&
            be->type != BLOCK_ENT_ENDER_CHEST)
            continue;

        /* Distance check */
        if (st->local_valid) {
            be->distance = vec3_dist(st->local_pos, be->pos);
            if (be->distance > MAX_ESP_DISTANCE)
                continue;
        }

        be->valid = 1;
        valid_count++;
    }

    st->block_entity_count = valid_count;
    return valid_count;
}

/* ------------------------------------------------------------------ */
/*  Local player                                                      */
/* ------------------------------------------------------------------ */

int game_read_local_player(vanta_state_t* st) {
    st->local_valid = 0;

    if (!offset_valid(st->offsets.local_player_ptr))
        return 0;

    uint64_t lp_ptr = 0;
    if (!safe_read_ptr(st, st->module.base + st->offsets.local_player_ptr,
                       &lp_ptr))
        return 0;

    if (offset_valid(st->offsets.entity_pos)) {
        if (safe_read_vec3(st, lp_ptr + st->offsets.entity_pos,
                           &st->local_pos)) {
            st->local_valid = 1;
            return 1;
        }
    }

    return 0;
}

/* ------------------------------------------------------------------ */
/*  View matrix                                                       */
/* ------------------------------------------------------------------ */

int game_read_view_matrix(vanta_state_t* st) {
    st->matrix_valid = 0;

    if (!offset_valid(st->offsets.view_matrix_ptr))
        return 0;

    uint64_t mat_ptr = 0;
    if (!safe_read_ptr(st, st->module.base + st->offsets.view_matrix_ptr,
                       &mat_ptr))
        return 0;

    if (safe_read_mat4(st, mat_ptr, &st->view_proj)) {
        st->matrix_valid = 1;
        return 1;
    }

    return 0;
}

/* ------------------------------------------------------------------ */
/*  Patches                                                           */
/* ------------------------------------------------------------------ */

void game_patch_fall_damage(vanta_state_t* st) {
    if (!offset_valid(st->offsets.fall_distance))
        return;
    if (!offset_valid(st->offsets.local_player_ptr))
        return;

    uint64_t lp_ptr = 0;
    if (!safe_read_ptr(st, st->module.base + st->offsets.local_player_ptr,
                       &lp_ptr))
        return;

    uint64_t addr = lp_ptr + st->offsets.fall_distance;
    if (!addr_in_module(st, addr))
        return;

    volatile float* p = (volatile float*)addr;
    *p = 0.0f;
}

void game_patch_reach(vanta_state_t* st, int enable) {
    static float original;
    static int saved;

    if (!offset_valid(st->offsets.reach_ptr) || !st->module.base ||
        st->offsets.reach_ptr + sizeof(float) > st->module.size)
        return;
    uint64_t addr = st->module.base + st->offsets.reach_ptr;
    volatile float* p = (volatile float*)addr;

    if (!enable) {
        if (saved) { *p = original; saved = 0; }
        return;
    }
    if (!saved) {
        float now = *p;
        if (!(now >= 2.0f && now <= 12.0f))
            return; /* not a reach distance: wrong offset or build */
        if (!make_writable(addr, sizeof(float)))
            return;
        original = now;
        saved = 1;
    }
    *p = (float)st->value[M_REACH_DIST] / 10.0f;
}

void game_patch_daytime(vanta_state_t* st) {
    if (!offset_valid(st->offsets.day_time_ptr))
        return;

    uint64_t time_ptr = 0;
    if (!safe_read_ptr(st, st->module.base + st->offsets.day_time_ptr,
                       &time_ptr))
        return;

    if (!addr_in_module(st, time_ptr))
        return;

    /* Minecraft noon = 6000 ticks */
    volatile int32_t* p = (volatile int32_t*)time_ptr;
    *p = 6000;
}

int game_write_angles(vanta_state_t* st, float yaw, float pitch) {
    uint64_t lp = 0;
    float now_yaw, now_pitch;
    if (!st->module.base || !offset_valid(st->offsets.local_player_ptr) ||
        !offset_valid(st->offsets.player_yaw) || !offset_valid(st->offsets.player_pitch) ||
        !float_sane(yaw) || !float_sane(pitch) ||
        !safe_read_ptr(st, st->module.base + st->offsets.local_player_ptr, &lp) ||
        !safe_read_float(st, lp + st->offsets.player_yaw, &now_yaw) ||
        !safe_read_float(st, lp + st->offsets.player_pitch, &now_pitch))
        return 0;
    if (!(now_pitch >= -90.5f && now_pitch <= 90.5f))
        return 0; /* not a pitch: wrong offset */
    *(volatile float*)(lp + st->offsets.player_yaw) = yaw;
    *(volatile float*)(lp + st->offsets.player_pitch) = pitch;
    return 1;
}
