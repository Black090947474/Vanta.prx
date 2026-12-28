/*
 * ini.c - build-specific data from /data/GoldHEN/vanta.ini
 *
 *   size=0x5A3C000                        eboot image size, must match exactly
 *   offset.local_player_ptr=0x1234        any field of vanta_offsets_t
 *   patch.Flight=0x1234:7405:9090         RVA : expected bytes : new bytes
 *
 * A patch is only usable when the expected bytes are in the running game.
 */
#include <string.h>
#include "vanta.h"

#define OFF(f) { #f, offsetof(vanta_offsets_t, f), sizeof(((vanta_offsets_t *)0)->f) }
static const struct { const char *name; size_t at, size; } k_offsets[] = {
    OFF(entity_list_ptr), OFF(entity_count_off), OFF(entity_stride), OFF(entity_pos),
    OFF(entity_type_id), OFF(entity_name), OFF(entity_health), OFF(entity_flags),
    OFF(entity_aabb), OFF(entity_visible), OFF(local_player_ptr), OFF(player_yaw),
    OFF(player_pitch), OFF(view_matrix_ptr), OFF(block_entity_list_ptr), OFF(block_entity_pos),
    OFF(block_entity_type), OFF(fall_distance), OFF(reach_ptr), OFF(day_time_ptr),
};

static int hex(char c) {
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 :
           c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

static int parse_u64(const char **p, uint64_t *out) {
    const char *s = *p;
    uint64_t v = 0;
    int digits = 0;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X'))
        s += 2;
    for (; hex(*s) >= 0 && digits < 16; s++, digits++)
        v = v << 4 | (uint64_t)hex(*s);
    *p = s;
    *out = v;
    return digits > 0 && hex(*s) < 0;
}

static int parse_bytes(const char **p, uint8_t *out) {
    int n = 0;
    while (hex((*p)[0]) >= 0) {
        if (hex((*p)[1]) < 0 || n == PATCH_MAX_BYTES)
            return 0;
        out[n++] = (uint8_t)(hex((*p)[0]) << 4 | hex((*p)[1]));
        *p += 2;
    }
    return n;
}

static int parse_line(vanta_state_t *st, vanta_offsets_t *o, uint64_t *size, char *line) {
    char *eq = strchr(line, '=');
    if (!eq)
        return 0;
    *eq = 0;
    const char *v = eq + 1;
    uint64_t n;

    if (!strcmp(line, "size"))
        return parse_u64(&v, size) && !*v;
    if (!strncmp(line, "offset.", 7)) {
        if (!parse_u64(&v, &n) || *v)
            return 0;
        for (size_t i = 0; i < sizeof(k_offsets) / sizeof(k_offsets[0]); i++) {
            if (strcmp(line + 7, k_offsets[i].name))
                continue;
            if (k_offsets[i].size == 4 && n > UINT32_MAX)
                return 0;
            memcpy((char *)o + k_offsets[i].at, &n, k_offsets[i].size);
            return 1;
        }
        return 0;
    }
    if (!strncmp(line, "patch.", 6) && st->patch_count < PATCH_MAX) {
        patch_t *p = &st->patches[st->patch_count];
        memset(p, 0, sizeof(*p));
        for (p->module = 0; p->module < M_COUNT; p->module++)
            if (g_modules[p->module].kind == KIND_TOGGLE &&
                g_modules[p->module].panel != PANEL_HUB &&
                !strcmp(line + 6, g_modules[p->module].name))
                break;
        if (p->module == M_COUNT || !parse_u64(&v, &p->rva) || *v++ != ':')
            return 0;
        int a = parse_bytes(&v, p->expect);
        if (!a || *v++ != ':' || parse_bytes(&v, p->bytes) != a || *v)
            return 0;
        p->len = (uint8_t)a;
        st->patch_count++;
        return 1;
    }
    return 0;
}

int ini_parse(vanta_state_t *st, char *text) {
    vanta_offsets_t o = vanta_offsets_default();
    uint64_t size = 0;
    int ok = 1;
    st->patch_count = 0;
    for (char *line = text; line && *line;) {
        char *next = strpbrk(line, "\r\n");
        if (next) *next++ = 0;
        while (*line == ' ' || *line == '\t') line++;
        size_t len = strlen(line);
        while (len && (line[len - 1] == ' ' || line[len - 1] == '\t')) line[--len] = 0;
        if (*line && *line != ';' && *line != '#' && !parse_line(st, &o, &size, line)) {
            ok = 0;
            break;
        }
        line = next;
    }
    if (!ok || !size || !st->module.base || size != st->module.size) {
        st->patch_count = 0;
        return ok && size ? -1 : 0;
    }
    for (int i = 0; i < st->patch_count; i++) {
        patch_t *p = &st->patches[i];
        uint64_t a = st->module.base + p->rva;
        p->valid = p->rva < size && p->len <= size - p->rva && is_cpu_readable(a, p->len) &&
                   !memcmp((const void *)a, p->expect, p->len);
    }
    st->offsets = o;
    return 1;
}

void patches_sync(vanta_state_t *st, int force_off) {
    for (int i = 0; i < st->patch_count; i++) {
        patch_t *p = &st->patches[i];
        int want = !force_off && module_active(st, p->module);
        if (!p->valid || want == p->applied)
            continue;
        uint64_t a = st->module.base + p->rva;
        if (memcmp((const void *)a, want ? p->expect : p->bytes, p->len) ||
            !make_code_writable(a, p->len))
            continue;
        memcpy((void *)a, want ? p->bytes : p->expect, p->len);
        p->applied = (uint8_t)want;
    }
}
