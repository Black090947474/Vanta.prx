/* The switch is a comment line in plugins.ini, which GoldHEN skips:
 *     ;vanta_log=1
 * Without that line, opt_in in vanta_log.ini decides. Everything else means off.
 *
 * Reads /data/GoldHEN/vanta_log.ini. If it does not exist, writes a default
 * file with opt_in=0 so the player has something to edit, and stays off. */
#include <stdio.h>
#include <string.h>
#include "bridge.h"

static void trim(char *s) {
    char *e = s + strlen(s);
    while (e > s && (e[-1] == '\n' || e[-1] == '\r' || e[-1] == ' ' || e[-1] == '\t')) *--e = 0;
}

/* 1 = on, 0 = off, -1 = no such line. With both in the file, off wins. */
static int plugins_ini_switch(void) {
    FILE *f = fopen(BRIDGE_PLUGINS, "r");
    if (!f) return -1;
    char line[640];
    int found = -1;
    while (fgets(line, sizeof(line), f)) {
        const char *s = line;
        s += strspn(s, " \t");
        if (*s != ';') continue;
        s++;
        s += strspn(s, " \t");
        if (strncmp(s, "vanta_log", 9)) continue;
        s += 9;
        s += strspn(s, " \t");
        if (*s != '=') continue;
        s++;
        s += strspn(s, " \t");
        int on = s[0] == '1' && (s[1] == 0 || strchr(" \t\r\n", s[1]));
        if (found != 0) found = on;
    }
    fclose(f);
    return found;
}

static int read_ini(bridge_cfg_t *out) {
    memset(out, 0, sizeof(*out));
    snprintf(out->webhook, sizeof(out->webhook), "%s", BRIDGE_URL);
    FILE *f = fopen(BRIDGE_CFG, "r");
    if (!f) {
        FILE *w = fopen(BRIDGE_CFG, "w");
        if (w) {
            fputs("# Vanta debug logging. Off by default.\n"
                  "# Set opt_in=1 only if you agree to send your bot debug log to the developer.\n"
                  "# A line ;vanta_log=1 or ;vanta_log=0 in plugins.ini overrides opt_in.\n"
                  "# Your HWID and any keys are removed before anything is sent.\n"
                  "# Logs are deleted after about 14 days. opt_in=0 stops it at any time.\n"
                  "# The log is sent when the game starts and after each match.\n"
                  "opt_in=0\n"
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
        else if (!strcmp(key, "webhook") && val[0]) snprintf(out->webhook, sizeof(out->webhook), "%s", val);
    }
    fclose(f);
    return 1;
}

int bridge_cfg_load(bridge_cfg_t *out) {
    int existed = read_ini(out), sw = plugins_ini_switch();
    if (sw >= 0) out->opt_in = sw;
    return existed;
}
