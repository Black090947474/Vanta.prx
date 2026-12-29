#include "telemetry_core.h"
#include <ctype.h>
#include <string.h>
#include <stdio.h>

static const char REMOVED[] = "[removed]";

/* case-insensitive match of needle at s */
static int ieq(const char *s, const char *needle, size_t n) {
    for (size_t i = 0; i < n; i++)
        if (tolower((unsigned char)s[i]) != needle[i]) return 0;
    return 1;
}

/* A char that can belong to a secret value (not a separator). */
static int val_char(char c) {
    return c && c != ' ' && c != '"' && c != '|' && c != ',' && c != '}' &&
           c != '\t' && c != '\r' && c != '\n';
}

/* Named fields whose value must be dropped: hwid=, key:, code=, token, nonce,
 * secret, password, psid, srv, license. Returns value-start advance or 0. */
static size_t named_key(const char *s, size_t rem) {
    static const char *keys[] = {"vh_token", "install_id", "hwid", "licence", "license", "lic_key", "key",
        "token", "code", "nonce", "secret", "password", "passwort", "psid", "srv", 0};
    for (int k = 0; keys[k]; k++) {
        size_t kl = strlen(keys[k]);
        if (kl > rem || !ieq(s, keys[k], kl)) continue;
        /* a key is only a key if a letter boundary is before it (caller checks) */
        size_t p = kl;
        if (p < rem && s[p] == '"') p++;
        while (p < rem && (s[p] == ' ' || s[p] == '\t')) p++;
        if (p < rem && (s[p] == ':' || s[p] == '=')) {
            p++;
            while (p < rem && (s[p] == ' ' || s[p] == '"')) p++;
            return p;
        }
    }
    return 0;
}

/* Is there a run of >= min uppercase/digit chars in groups joined by '-'?
 * (license-style codes like ABCD-1234-EFGH). Returns run length or 0. */
static size_t grouped_code(const char *s, size_t rem) {
    static const char *bots[] = {"SYSO-MULTI", "KUSO-2MAX", 0};  /* look like codes, are not */
    for (int k = 0; bots[k]; k++) {
        size_t n = strlen(bots[k]);
        if (n <= rem && !memcmp(s, bots[k], n) &&
            (n == rem || (!isalnum((unsigned char)s[n]) && s[n] != '-'))) return 0;
    }
    size_t i = 0, groups = 0, glen = 0;
    while (i < rem) {
        char c = s[i];
        if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) { glen++; i++; }
        else if (c == '-' && glen >= 4 && glen <= 8) { groups++; glen = 0; i++; }
        else break;
    }
    if (glen >= 4 && glen <= 8) groups++; else if (glen) return 0;
    return groups >= 2 ? i : 0;
}

/* A long hex run (>=24), e.g. a raw id, but not 0x... */
static size_t long_hex(const char *s, size_t rem) {
    size_t i = 0;
    while (i < rem && isxdigit((unsigned char)s[i])) i++;
    return i >= 24 ? i : 0;
}

/* someone@host.tld -> whole thing, anchored on '@' */
static size_t email(const char *s, size_t rem) {
    size_t at = 0;
    while (at < rem && (isalnum((unsigned char)s[at]) || s[at]=='.' || s[at]=='+' || s[at]=='-' || s[at]=='_')) at++;
    if (at == 0 || at >= rem || s[at] != '@') return 0;
    size_t i = at + 1, dot = 0;
    while (i < rem && (isalnum((unsigned char)s[i]) || s[i]=='.' || s[i]=='-')) { if (s[i]=='.') dot = i; i++; }
    return dot > at ? i : 0;
}

/* d.d.d.d with 1-3 digits each */
static size_t ipv4(const char *s, size_t rem) {
    size_t i = 0; int groups = 0, d = 0;
    while (i < rem) {
        if (isdigit((unsigned char)s[i])) { d++; if (d > 3) return 0; i++; }
        else if (s[i]=='.' && d) { groups++; d = 0; i++; }
        else break;
    }
    if (d) groups++; else return 0;
    return groups == 4 ? i : 0;
}

static int word_boundary(char prev) { return !isalnum((unsigned char)prev) && prev != '_'; }

/* name='...' up to the last quote of the line, because names may contain quotes */
static size_t player_name(const char *s, size_t rem, size_t *value) {
    if (rem < 7 || memcmp(s, "name='", 6)) return 0;
    size_t end = rem;
    while (end > 6 && s[end - 1] != '\'') end--;
    if (end <= 7) return 0;
    *value = end - 1 - 6;
    return 6;
}

size_t vanta_redact_line(const char *line, char *out, size_t out_size) {
    size_t n = strlen(line), o = 0;
    char prev = ' ';
    for (size_t i = 0; i < n && o + sizeof(REMOVED) < out_size; ) {
        size_t adv = 0;
        if (word_boundary(prev)) {
            size_t name = 0;
            adv = player_name(line + i, n - i, &name);
            if (!adv) adv = named_key(line + i, n - i);
            if (adv) {
                for (size_t k = 0; k < adv && o < out_size - 1; k++) out[o++] = line[i + k];
                i += adv;
                size_t v = name;
                while (!name && i + v < n && val_char(line[i + v])) v++;
                if (v) {
                    memcpy(out + o, REMOVED, sizeof(REMOVED) - 1); o += sizeof(REMOVED) - 1;
                    i += v;
                }
                prev = i ? line[i - 1] : ' ';
                continue;
            }
            if ((adv = email(line + i, n - i)) || (adv = ipv4(line + i, n - i)) ||
                (adv = grouped_code(line + i, n - i)) || (adv = long_hex(line + i, n - i))) {
                memcpy(out + o, REMOVED, sizeof(REMOVED) - 1); o += sizeof(REMOVED) - 1;
                i += adv; prev = line[i - 1]; continue;
            }
        }
        out[o++] = prev = line[i++];
    }
    out[o < out_size ? o : out_size - 1] = 0;
    return o;
}

size_t vanta_redact(const char *text, size_t len, char *out, size_t out_size) {
    size_t o = 0;
    char line[8192], clean[8192 + 64];
    size_t ll = 0;
    for (size_t i = 0; i <= len && o + 2 < out_size; i++) {
        char c = i < len ? text[i] : '\n';
        if (c != '\n') { if (ll < sizeof(line) - 1) line[ll++] = c; continue; }
        if (i == len && ll == 0) break;
        line[ll] = 0;
        vanta_redact_line(line, clean, sizeof(clean));
        for (size_t k = 0; clean[k] && o < out_size - 1; k++) out[o++] = clean[k];
        if (o < out_size - 1) out[o++] = '\n';
        ll = 0;
    }
    out[o < out_size ? o : out_size - 1] = 0;
    return o;
}

size_t vanta_build_webhook_body(const char *boundary, const char *filename,
                                const char *json_payload,
                                const char *file_data, size_t file_len,
                                char *out, size_t out_size) {
    int head = snprintf(out, out_size,
        "--%s\r\n"
        "Content-Disposition: form-data; name=\"payload_json\"\r\n"
        "Content-Type: application/json\r\n\r\n"
        "%s\r\n"
        "--%s\r\n"
        "Content-Disposition: form-data; name=\"files[0]\"; filename=\"%s\"\r\n"
        "Content-Type: text/plain\r\n\r\n",
        boundary, json_payload, boundary, filename);
    if (head < 0) return 0;
    size_t tail_len = strlen(boundary) + 8;
    if ((size_t)head + file_len + tail_len >= out_size) return 0;
    size_t o = (size_t)head;
    memcpy(out + o, file_data, file_len); o += file_len;
    o += snprintf(out + o, out_size - o, "\r\n--%s--\r\n", boundary);
    return o;
}
