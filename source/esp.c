/*
 * esp.c — ESP Rendering Logic
 *
 * World-to-screen projection, entity box drawing, distance labels.
 * Coordinates: Minecraft uses Y-up, right-handed.
 */

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "../include/vanta.h"

/* ------------------------------------------------------------------ */
/*  World-to-screen projection                                        */
/* ------------------------------------------------------------------ */

/*
 * Project a 3D world position to 2D screen coordinates.
 *
 * Uses the view-projection matrix. The matrix layout (row-major vs
 * column-major) must be confirmed from the actual engine — if the
 * projection is mirrored or garbage, try transposing.
 *
 * Returns 1 if the point is in front of the camera and on-screen.
 */
int world_to_screen(const mat4_t* vp, vec3_t world,
                    int screen_w, int screen_h, vec2_t* out) {
    if (!vp || !out)
        return 0;

    /* Clip-space transform: pos_clip = VP * pos_world */
    float x = vp->m[0][0] * world.x + vp->m[0][1] * world.y +
              vp->m[0][2] * world.z + vp->m[0][3];
    float y = vp->m[1][0] * world.x + vp->m[1][1] * world.y +
              vp->m[1][2] * world.z + vp->m[1][3];
    float w = vp->m[3][0] * world.x + vp->m[3][1] * world.y +
              vp->m[3][2] * world.z + vp->m[3][3];

    /* Behind camera — reject */
    if (w < 0.001f)
        return 0;

    /* NDC */
    float ndc_x = x / w;
    float ndc_y = y / w;

    /* NDC to screen */
    out->x = (1.0f + ndc_x) * 0.5f * (float)screen_w;
    out->y = (1.0f - ndc_y) * 0.5f * (float)screen_h;

    /* On-screen check (with generous margin for partially visible) */
    if (out->x < -200.0f || out->x > (float)screen_w + 200.0f)
        return 0;
    if (out->y < -200.0f || out->y > (float)screen_h + 200.0f)
        return 0;

    return 1;
}

/* ------------------------------------------------------------------ */
/*  ESP box around an entity                                          */
/* ------------------------------------------------------------------ */

/*
 * Draw a 2D bounding box around an entity.
 * Box height scales with distance (farther = smaller).
 * Color depends on entity class.
 */
static void esp_draw_entity_box(vanta_state_t* st, uint32_t* fb,
                                 const read_entity_t* ent) {
    if (!st->matrix_valid)
        return;

    /* Project entity position (feet) */
    vec2_t screen_pos;
    if (!world_to_screen(&st->view_proj, ent->pos,
                         st->fb.width, st->fb.height, &screen_pos))
        return;

    /* Project position + height (head) for box sizing
     * Minecraft player height ~ 1.8 blocks
     * Mobs vary; use 1.8 as default for now */
    float height = 1.8f;
    if (ent->cls == ENT_ITEM_DROP)
        height = 0.4f;

    vec3_t head_pos = ent->pos;
    head_pos.y += height;

    vec2_t screen_head;
    if (!world_to_screen(&st->view_proj, head_pos,
                         st->fb.width, st->fb.height, &screen_head))
        return;

    /* Calculate box dimensions */
    float box_h = fabsf(screen_pos.y - screen_head.y);
    if (box_h < 4.0f) box_h = 4.0f;
    if (box_h > (float)st->fb.height) return; /* degenerate */

    float box_w = box_h * 0.5f;

    int bx = (int)(screen_head.x - box_w * 0.5f);
    int by = (int)screen_head.y;
    int bw = (int)box_w;
    int bh = (int)box_h;

    /* Clamp to reasonable */
    if (bw < 4) bw = 4;
    if (bh < 4) bh = 4;
    if (bw > 600) return;
    if (bh > 1000) return;

    uint32_t color = entity_color(ent->cls);

    /* Draw box outline */
    draw_rect(fb, st->fb.pitch, bx, by, bw, bh,
              color, st->fb.width, st->fb.height);

    /* Draw second outline for thickness */
    draw_rect(fb, st->fb.pitch, bx - 1, by - 1, bw + 2, bh + 2,
              color, st->fb.width, st->fb.height);

    /* Name tag above box */
    char label[80];
    if (ent->name[0]) {
        snprintf(label, sizeof(label), "%s", ent->name);
    } else {
        switch (ent->cls) {
            case ENT_PLAYER:      snprintf(label, sizeof(label), "Player"); break;
            case ENT_HOSTILE_MOB: snprintf(label, sizeof(label), "Hostile"); break;
            case ENT_PASSIVE_MOB: snprintf(label, sizeof(label), "Passive"); break;
            case ENT_ITEM_DROP:   snprintf(label, sizeof(label), "Item"); break;
            default:              snprintf(label, sizeof(label), "???"); break;
        }
    }

    draw_string(fb, st->fb.pitch, bx, by - CHAR_H - 2,
                label, color, st->fb.width, st->fb.height);

    /* Distance below box */
    snprintf(label, sizeof(label), "%.0fm", ent->distance);
    draw_string(fb, st->fb.pitch, bx, by + bh + 2,
                label, CLR_WHITE, st->fb.width, st->fb.height);

    /* Health bar (if known) */
    if (ent->health > 0.0f && ent->cls != ENT_ITEM_DROP) {
        float max_hp = 20.0f; /* Minecraft default max HP */
        float hp_pct = ent->health / max_hp;
        if (hp_pct > 1.0f) hp_pct = 1.0f;

        int bar_x = bx - 4;
        int bar_h = (int)((float)bh * hp_pct);
        int bar_y = by + bh - bar_h;

        /* Background */
        draw_filled_rect(fb, st->fb.pitch, bar_x - 1, by,
                         3, bh, CLR_BLACK, st->fb.width, st->fb.height);
        /* Fill */
        uint32_t hp_color = hp_pct > 0.5f ? CLR_GREEN :
                            hp_pct > 0.25f ? CLR_YELLOW : CLR_RED;
        draw_filled_rect(fb, st->fb.pitch, bar_x, bar_y,
                         2, bar_h, hp_color, st->fb.width, st->fb.height);
    }
}

/* All 12 edges of the entity's world AABB. */
static void esp_draw_hitbox(vanta_state_t* st, uint32_t* fb,
                            const read_entity_t* ent) {
    if (!st->matrix_valid)
        return;
    vec2_t p[8];
    int ok[8];
    for (int i = 0; i < 8; i++) {
        vec3_t c = { (i & 1) ? ent->box_max.x : ent->box_min.x,
                     (i & 2) ? ent->box_max.y : ent->box_min.y,
                     (i & 4) ? ent->box_max.z : ent->box_min.z };
        ok[i] = world_to_screen(&st->view_proj, c, st->fb.width, st->fb.height, &p[i]);
    }
    for (int i = 0; i < 8; i++)
        for (int bit = 1; bit < 8; bit <<= 1) {
            int j = i | bit;
            if (j != i && ok[i] && ok[j])
                draw_line(fb, st->fb.pitch, (int)p[i].x, (int)p[i].y, (int)p[j].x, (int)p[j].y,
                          entity_color(ent->cls), st->fb.width, st->fb.height);
        }
}

static void esp_draw_tracer(vanta_state_t* st, uint32_t* fb,
                            const read_entity_t* ent) {
    vec2_t p;
    if (!st->matrix_valid ||
        !world_to_screen(&st->view_proj, ent->pos, st->fb.width, st->fb.height, &p))
        return;
    draw_line(fb, st->fb.pitch, st->fb.width / 2, st->fb.height - 1, (int)p.x, (int)p.y,
              entity_color(ent->cls), st->fb.width, st->fb.height);
}

/* ------------------------------------------------------------------ */
/*  Chest ESP                                                         */
/* ------------------------------------------------------------------ */

static void esp_draw_chest(vanta_state_t* st, uint32_t* fb,
                            const read_block_entity_t* be) {
    if (!st->matrix_valid)
        return;

    vec2_t screen_pos;
    if (!world_to_screen(&st->view_proj, be->pos,
                         st->fb.width, st->fb.height, &screen_pos))
        return;

    int sx = (int)screen_pos.x;
    int sy = (int)screen_pos.y;

    /* Draw a small diamond marker */
    uint32_t color = CLR_YELLOW;
    int sz = 6;
    draw_line(fb, st->fb.pitch, sx, sy - sz, sx + sz, sy,
              color, st->fb.width, st->fb.height);
    draw_line(fb, st->fb.pitch, sx + sz, sy, sx, sy + sz,
              color, st->fb.width, st->fb.height);
    draw_line(fb, st->fb.pitch, sx, sy + sz, sx - sz, sy,
              color, st->fb.width, st->fb.height);
    draw_line(fb, st->fb.pitch, sx - sz, sy, sx, sy - sz,
              color, st->fb.width, st->fb.height);

    /* Label */
    const char* label = be->type == BLOCK_ENT_ENDER_CHEST ?
                        "EChest" : "Chest";
    draw_string(fb, st->fb.pitch, sx - 15, sy - sz - CHAR_H - 2,
                label, color, st->fb.width, st->fb.height);

    /* Distance */
    char dist[16];
    snprintf(dist, sizeof(dist), "%.0fm", be->distance);
    draw_string(fb, st->fb.pitch, sx - 10, sy + sz + 2,
                dist, CLR_WHITE, st->fb.width, st->fb.height);
}

/* ------------------------------------------------------------------ */
/*  Coordinate HUD                                                    */
/* ------------------------------------------------------------------ */

static void esp_draw_coords(vanta_state_t* st, uint32_t* fb) {
    if (!st->local_valid)
        return;

    char buf[64];
    snprintf(buf, sizeof(buf), "X: %.1f  Y: %.1f  Z: %.1f",
             st->local_pos.x, st->local_pos.y, st->local_pos.z);

    /* Bottom-left of screen */
    int x = 10;
    int y = st->fb.height - CHAR_H - 10;

    /* Background */
    int text_w = (int)(strlen(buf)) * CHAR_W + 8;
    draw_filled_rect_alpha(fb, st->fb.pitch, x - 4, y - 4,
                           text_w, CHAR_H + 8,
                           CLR_DARK_BG, st->fb.width, st->fb.height);

    draw_string(fb, st->fb.pitch, x, y, buf,
                CLR_WHITE, st->fb.width, st->fb.height);
}

/* ------------------------------------------------------------------ */
/*  Feature status indicator                                          */
/* ------------------------------------------------------------------ */

static void esp_draw_watermark(vanta_state_t* st, uint32_t* fb) {
    const char* buf = "VANTA";

    /* Background */
    int text_w = (int)(strlen(buf)) * CHAR_W + 8;
    draw_filled_rect_alpha(fb, st->fb.pitch, 6, 6,
                           text_w, CHAR_H + 8,
                           CLR_DARK_BG, st->fb.width, st->fb.height);

    draw_string(fb, st->fb.pitch, 10, 10, buf,
                CLR_PURPLE, st->fb.width, st->fb.height);
}

/* ------------------------------------------------------------------ */
/*  Main ESP render pass                                              */
/* ------------------------------------------------------------------ */

void esp_render(vanta_state_t* st, uint32_t* fb) {
    if (!fb || !st->fb.ready)
        return;

    /* Watermark always visible */
    esp_draw_watermark(st, fb);

    /* Coordinate HUD */
    if (st->features.coord_hud) {
        esp_draw_coords(st, fb);
    }

    /* Entity ESP */
    for (int i = 0; i < st->entity_count; i++) {
        const read_entity_t* ent = &st->entities[i];
        const vanta_features_t* f = &st->features;
        int on = (ent->cls == ENT_PLAYER      && f->player_esp)  ||
                 (ent->cls == ENT_HOSTILE_MOB && f->hostile_esp) ||
                 (ent->cls == ENT_PASSIVE_MOB && f->passive_esp) ||
                 (ent->cls == ENT_ITEM_DROP   && f->item_esp);
        if (!ent->valid || !on || (!f->through_walls && !ent->visible))
            continue;
        if (f->hitboxes && ent->has_box)
            esp_draw_hitbox(st, fb, ent);
        else
            esp_draw_entity_box(st, fb, ent);
        if (f->tracers)
            esp_draw_tracer(st, fb, ent);
    }

    /* Chest ESP */
    if (st->features.chest_esp) {
        for (int i = 0; i < st->block_entity_count; i++) {
            const read_block_entity_t* be = &st->block_entities[i];
            if (!be->valid)
                continue;
            esp_draw_chest(st, fb, be);
        }
    }
}
