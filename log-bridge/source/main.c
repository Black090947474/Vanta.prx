/* vanta_log.prx - a GoldHEN plugin that sends the bot's debug log, opt-in only.
 *
 * It reads /data/GoldHEN/vanta.log (written by the Rocket League cheat), strips
 * HWID/keys/codes, and uploads it to a Discord webhook - but ONLY after the
 * player sets opt_in=1 in /data/GoldHEN/vanta_log.ini. Default is off, and every
 * send shows an on-screen notification, so nothing happens behind the player's back.
 */
#include <stdio.h>
#include <string.h>
#include <orbis/libkernel.h>
#include "bridge.h"
#include "telemetry_core.h"

#define attr_public __attribute__((visibility("default")))
#define ICON_SYSTEM "cxml://psnotification/tex_icon_system"

attr_public const char *g_pluginName    = "VantaLog";
attr_public const char *g_pluginDesc    = "Opt-in debug log bridge";
attr_public const char *g_pluginAuth    = "Black090947474";
attr_public uint32_t    g_pluginVersion = 0x00000001;

static OrbisPthread g_thread;
static char g_raw[262144];
static char g_clean[262144 + 4096];
static char g_body[300000];

static void notify(const char *text) {
    OrbisNotificationRequest req;
    memset(&req, 0, sizeof(req));
    req.type = NotificationRequest;
    req.useIconImageUri = 1;
    req.targetId = -1;
    snprintf(req.message, sizeof(req.message), "%s", text);
    snprintf(req.iconUri, sizeof(req.iconUri), "%s", ICON_SYSTEM);
    sceKernelSendNotificationRequest(0, &req, sizeof(req), 0);
}

static long read_file(const char *path, char *buf, long cap) {
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    long n = (long)fread(buf, 1, (size_t)cap, f);
    fclose(f);
    return n;
}

static void send_once(const bridge_cfg_t *cfg) {
    long n = read_file(BRIDGE_LOG, g_raw, sizeof(g_raw) - 1);
    if (n <= 0) return;
    g_raw[n] = 0;

    size_t clean = vanta_redact(g_raw, (size_t)n, g_clean, sizeof(g_clean));

    size_t body = vanta_build_webhook_body("vanta7boundary", "vanta.log",
        "{\"content\":\"debug log (opt-in, HWID removed)\"}",
        g_clean, clean, g_body, sizeof(g_body));
    if (!body) return;

    int r = bridge_post_webhook(cfg->webhook, "multipart/form-data; boundary=vanta7boundary",
                                g_body, body);
    notify(r == 0 ? "Vanta: debug log sent (opt-in, HWID removed)"
                  : "Vanta: debug log send failed");
}

static void *worker(void *arg) {
    (void)arg;
    sceKernelSleep(20);
    bridge_cfg_t cfg;
    int existed = bridge_cfg_load(&cfg);
    if (!existed || !cfg.opt_in) {
        notify("Vanta debug logging is OFF. See vanta_log.ini to opt in.");
        return NULL;  /* nothing is sent unless the player turns it on */
    }
    if (cfg.webhook[0] == 0) {
        notify("Vanta logging: no webhook set in vanta_log.ini");
        return NULL;
    }
    notify("Vanta debug logging is ON (opt-in). HWID is removed.");
    for (;;) {
        send_once(&cfg);
        sceKernelSleep(cfg.interval_sec);
        bridge_cfg_load(&cfg);              /* pick up a change to opt_in */
        if (!cfg.opt_in) { notify("Vanta debug logging turned OFF."); return NULL; }
    }
}

attr_public int module_start(size_t argc, const void *argv) {
    (void)argc; (void)argv;
    scePthreadCreate(&g_thread, NULL, worker, NULL, "vanta_log");
    return 0;
}

attr_public int module_stop(size_t argc, const void *argv) {
    (void)argc; (void)argv;
    return 0;
}
