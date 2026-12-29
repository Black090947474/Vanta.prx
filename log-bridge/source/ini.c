/* Reads /data/GoldHEN/vanta_log.ini. If it does not exist, writes a default
 * file with opt_in=0 so the player has something to edit, and stays off. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "bridge.h"

static void trim(char *s) {
    char *e = s + strlen(s);
    while (e > s && (e[-1] == '\n' || e[-1] == '\r' || e[-1] == ' ' || e[-1] == '\t')) *--e = 0;
}

int bridge_cfg_load(bridge_cfg_t *out) {
    memset(out, 0, sizeof(*out));
    out->interval_sec = 300;
    snprintf(out->webhook, sizeof(out->webhook), "%s", BRIDGE_URL);
    FILE *f = fopen(BRIDGE_CFG, "r");
    if (!f) {
        FILE *w = fopen(BRIDGE_CFG, "w");
        if (w) {
            fputs("# Vanta debug logging. Off by default.\n"
                  "# Set opt_in=1 only if you agree to send your bot debug log to the developer.\n"
                  "# Your HWID and any keys are removed before anything is sent.\n"
                  "# Logs are deleted after about 14 days. opt_in=0 stops it at any time.\n"
                  "opt_in=0\n"
                  "interval_sec=300\n"
                  "webhook=" BRIDGE_URL "\n", w);
            fclose(w);
        }
        return 0;
    }
    char line[640];
    while (fgets(line, sizeof(line), f)) {
        if (line[0] == '#' || line[0] == ';') continue;
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        char *key = line, *val = eq + 1;
        trim(key); trim(val);
        while (*val == ' ') val++;
        if (!strcmp(key, "opt_in")) out->opt_in = (val[0] == '1');
        else if (!strcmp(key, "interval_sec")) { int v = atoi(val); out->interval_sec = v < 60 ? 60 : v; }
        else if (!strcmp(key, "webhook") && val[0]) snprintf(out->webhook, sizeof(out->webhook), "%s", val);
    }
    fclose(f);
    return 1;
}
