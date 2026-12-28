/*
 * scanner.c — AOB Pattern Scanner
 *
 * Scans a memory region for a byte pattern with wildcards.
 * This is build-independent — it works on any eboot.bin.
 */

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include "../include/vanta.h"

/* ------------------------------------------------------------------ */
/*  Pattern parsing                                                   */
/* ------------------------------------------------------------------ */

#define MAX_PATTERN_LEN  256

typedef struct {
    uint8_t bytes[MAX_PATTERN_LEN];
    uint8_t mask[MAX_PATTERN_LEN];   /* 0xFF = exact, 0x00 = wildcard */
    int     length;
} parsed_pattern_t;

static int hex_char(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/*
 * Parse a pattern string like "48 8B ?? 10 E8 ?? ?? ?? ??"
 * into bytes + mask arrays.
 * Returns 1 on success, 0 on bad format.
 */
static int parse_pattern(const char* str, parsed_pattern_t* out) {
    out->length = 0;

    while (*str && out->length < MAX_PATTERN_LEN) {
        /* skip whitespace */
        while (*str == ' ' || *str == '\t')
            str++;

        if (*str == '\0')
            break;

        if (str[0] == '?' && str[1] == '?') {
            /* wildcard */
            out->bytes[out->length] = 0x00;
            out->mask[out->length]  = 0x00;
            out->length++;
            str += 2;
        } else {
            int hi = hex_char(str[0]);
            int lo = hex_char(str[1]);
            if (hi < 0 || lo < 0)
                return 0;  /* bad hex */

            out->bytes[out->length] = (uint8_t)((hi << 4) | lo);
            out->mask[out->length]  = 0xFF;
            out->length++;
            str += 2;
        }
    }

    return out->length > 0;
}

/* ------------------------------------------------------------------ */
/*  Scanner                                                           */
/* ------------------------------------------------------------------ */

uint64_t aob_scan(uint64_t base, uint64_t size, const char* pattern) {
    parsed_pattern_t pat;

    if (!base || !size || !pattern)
        return 0;

    if (!parse_pattern(pattern, &pat))
        return 0;

    if ((uint64_t)pat.length > size)
        return 0;

    const uint8_t* mem = (const uint8_t*)base;
    uint64_t scan_end = size - (uint64_t)pat.length;

    for (uint64_t i = 0; i <= scan_end; i++) {
        int match = 1;
        for (int j = 0; j < pat.length; j++) {
            if ((mem[i + j] & pat.mask[j]) != (pat.bytes[j] & pat.mask[j])) {
                match = 0;
                break;
            }
        }
        if (match)
            return base + i;
    }

    return 0;  /* not found */
}

int mem_contains(const void *mem, size_t size, const char *text) {
    const char *p = mem, *end = p + size;
    size_t len = strlen(text);
    while (len && (size_t)(end - p) >= len) {
        p = memchr(p, text[0], (size_t)(end - p) - len + 1);
        if (!p)
            return 0;
        if (!memcmp(p, text, len))
            return 1;
        p++;
    }
    return 0;
}
