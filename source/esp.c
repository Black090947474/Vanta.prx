/* esp.c - world overlay: boxes, hitboxes, tracers, chests, breadcrumbs, position */
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "vanta.h"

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

static int project(const vanta_state_t *st, const canvas_t *c, vec3_t p, vec2_t *out) {
    return st->matrix_valid && world_to_screen(&st->view_proj, p, c->width, c->height, out);
}

static void line3d(const vanta_state_t *st, const canvas_t *c, vec3_t a, vec3_t b, uint32_t col) {
    vec2_t p, q;
    if (project(st, c, a, &p) && project(st, c, b, &q))
        draw_line(c, (int)p.x, (int)p.y, (int)q.x, (int)q.y, col);
}

static void box3d(const vanta_state_t *st, const canvas_t *c, vec3_t lo, vec3_t hi, uint32_t col) {
    vec3_t v[8];
    for (int i = 0; i < 8; i++)
        v[i] = (vec3_t){ i & 1 ? hi.x : lo.x, i & 2 ? hi.y : lo.y, i & 4 ? hi.z : lo.z };
    for (int i = 0; i < 8; i++)
        for (int bit = 1; bit < 8; bit <<= 1)
            if (!(i & bit))
                line3d(st, c, v[i], v[i | bit], col);
}

static void entity(const vanta_state_t *st, const canvas_t *c, const read_entity_t *e) {
    uint32_t col = entity_color(e->cls);
    vec2_t foot, head;
    vec3_t top = e->pos;
    top.y += e->cls == ENT_ITEM_DROP ? 0.4f : 1.8f;
    if (!project(st, c, e->pos, &foot) || !project(st, c, top, &head))
        return;
    int h = (int)fabsf(foot.y - head.y);
    if (h < 4) h = 4;
    int w = h / 2, x = (int)head.x - w / 2, y = (int)head.y;

    if (module_active(st, M_HITBOX) && e->has_box)
        box3d(st, c, e->box_min, e->box_max, col);
    else if (h <= c->height)
        draw_frame(c, x, y, w, h, col);
    if (module_active(st, M_TRACER))
        draw_line(c, c->width / 2, c->height - 1, (int)foot.x, (int)foot.y, col);
    if (module_active(st, M_NAMETAGS)) {
        static const char *const k_names[] = { "?", "Player", "Hostile", "Passive", "Item", "Projectile" };
        char t[96];
        snprintf(t, sizeof(t), "%s %dm", e->name[0] ? e->name : k_names[e->cls], (int)e->distance);
        draw_text(c, x, y - char_h(c) - 2, t, CLR_WHITE);
    }
}

void esp_render(vanta_state_t *st, const canvas_t *c) {
    int only_visible = module_available(st, M_THROUGHWALLS) && !st->value[M_THROUGHWALLS];
    int on[6] = { 0, module_active(st, M_ESP_PLAYER), module_active(st, M_ESP_HOSTILE),
                  module_active(st, M_ESP_PASSIVE), module_active(st, M_ESP_ITEM), 0 };

    if (on[1] || on[2] || on[3] || on[4])
        for (int i = 0; i < st->entity_count; i++) {
            const read_entity_t *e = &st->entities[i];
            if (e->valid && on[e->cls] && (e->visible || !only_visible))
                entity(st, c, e);
        }
    if (module_active(st, M_ESP_CHEST))
        for (int i = 0; i < st->block_entity_count; i++) {
            vec3_t p = st->block_entities[i].pos;
            if (st->block_entities[i].valid)
                box3d(st, c, (vec3_t){ p.x - .5f, p.y - .5f, p.z - .5f },
                      (vec3_t){ p.x + .5f, p.y + .5f, p.z + .5f }, CLR_YELLOW);
        }
    if (module_active(st, M_BREADCRUMB))
        for (int i = 1; i < st->crumb_count; i++) {
            int first = st->crumb_next - st->crumb_count + MAX_CRUMBS;
            line3d(st, c, st->crumbs[(first + i - 1) % MAX_CRUMBS],
                   st->crumbs[(first + i) % MAX_CRUMBS], theme_accent(st));
        }
    if (module_active(st, M_COORDS) && st->local_valid) {
        char t[64];
        snprintf(t, sizeof(t), "X %d  Y %d  Z %d", (int)floorf(st->local_pos.x),
                 (int)floorf(st->local_pos.y), (int)floorf(st->local_pos.z));
        int s = c->scale;
        draw_fill(c, 8 * s, c->height - 19 * s, (int)strlen(t) * char_w(c) + 6 * s, 11 * s, CLR_BLACK);
        draw_text(c, 11 * s, c->height - 17 * s, t, CLR_WHITE);
    }
}
