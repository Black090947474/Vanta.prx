/* vanta_log.prx - a GoldHEN plugin that sends the bot's debug log, opt-in only.
 *
 * It reads /data/GoldHEN/vanta.log (written by the Rocket League cheat), strips
 * HWID/keys/codes, and uploads it to the developer's log page - but ONLY after the
 * player sets opt_in=1 in /data/GoldHEN/vanta_log.ini. Default is off, and every
 * send shows an on-screen notification, so nothing happens behind the player's back.
 *
 * It sends when the game has started and after each match. During a match it only looks
 * at the few new log lines every 5 seconds, on the lowest priority, and never sends.
 */
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <orbis/libkernel.h>
#include "bridge.h"
#include "telemetry_core.h"

#define attr_public __attribute__((visibility("default")))
#define attr_module_hidden __attribute__((weak, visibility("hidden")))
#define START_DELAY_SEC 20
#define POLL_SEC 5
#define COOLDOWN_SEC 60        /* the end can be logged twice, and the server limits the rate */
#define MATCH_END "bMatchEnded=1 detected"   /* written by the cheat on the podium */
#define LOWEST_PRIORITY 767   /* 256 is the highest, 700 the default */
#define ICON_SYSTEM "cxml://psnotification/tex_icon_system"

attr_public const char *g_pluginName    = "VantaLog";
attr_public const char *g_pluginDesc    = "Opt-in debug log bridge";
attr_public const char *g_pluginAuth    = "Black090947474";
attr_public uint32_t    g_pluginVersion = 0x00000060;

static OrbisPthread g_thread;
static atomic_int g_running;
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

#include "lines.h"

static long g_offset;   /* everything before this was already sent */

/* The position survives a restart, so nothing is sent twice. */
static void load_offset(void) {
    FILE *f = fopen(BRIDGE_POS, "r");
    if (!f) return;
    if (fscanf(f, "%ld", &g_offset) != 1 || g_offset < 0) g_offset = 0;
    fclose(f);
}

static void save_offset(void) {
    FILE *f = fopen(BRIDGE_POS, "w");
    if (!f) return;
    fprintf(f, "%ld\n", g_offset);
    fclose(f);
}

/* Reads only what is new; after a long gap only the newest part. */
static long read_new(const char *path, char *buf, long cap, long *next) {
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    long n = -1;
    if (fseek(f, 0, SEEK_END) == 0) {
        long size = ftell(f), from = g_offset;
        if (size < from) from = 0;             /* the cheat started a new log */
        if (size - from > cap) from = size - cap;
        if (size > from && fseek(f, from, SEEK_SET) == 0) {
            n = (long)fread(buf, 1, (size_t)(size - from), f);
            n = whole_lines(buf, n, from > 0 && from != g_offset, &from);
            *next = from + n;
        }
    }
    fclose(f);
    return n;
}

static void send_once(const bridge_cfg_t *cfg) {
    long next = 0, n = read_new(BRIDGE_LOG, g_raw, sizeof(g_raw) - 1, &next);
    if (n <= 0) return;
    g_raw[n] = 0;

    size_t clean = vanta_redact(g_raw, (size_t)n, g_clean, sizeof(g_clean));
    size_t body = vanta_build_webhook_body("vanta7boundary", "vanta.log",
        "{\"content\":\"debug log (opt-in, HWID removed)\"}",
        g_clean, clean, g_body, sizeof(g_body));
    if (!body) return;

    int r = bridge_post_webhook(cfg->webhook, "multipart/form-data; boundary=vanta7boundary",
                                g_body, body);
    if (r == 0) {
        g_offset = next;
        save_offset();
        notify("Vanta: debug log sent (opt-in, HWID removed)");
    } else {
        char t[96];
        snprintf(t, sizeof(t), "Vanta: debug log not sent, error 0x%X (%d)", (unsigned)r, r);
        notify(t);
    }
}

static long log_size(void) {
    FILE *f = fopen(BRIDGE_LOG, "rb");
    if (!f) return 0;
    long size = fseek(f, 0, SEEK_END) == 0 ? ftell(f) : 0;
    fclose(f);
    return size > 0 ? size : 0;
}

/* Looks for the end of a match in the lines written since *pos. */
static int match_ended(long *pos) {
    char line[512];
    int found = 0;
    long size = log_size();
    if (size < *pos) *pos = 0;             /* the cheat started a new log */
    if (size == *pos) return 0;
    FILE *f = fopen(BRIDGE_LOG, "rb");
    if (!f) return 0;
    if (fseek(f, *pos, SEEK_SET) == 0) {
        while (fgets(line, sizeof(line), f)) {
            size_t n = strlen(line);
            /* A line still being written is read again next time. */
            if (n + 1 < sizeof(line) && (n == 0 || line[n - 1] != '\n')) break;
            if (strstr(line, MATCH_END)) found = 1;
            *pos = ftell(f);
        }
    }
    fclose(f);
    return found;
}

/* Sleeps in short steps so unloading does not hang the game. */
static int wait_sec(int sec) {
    while (sec-- > 0 && atomic_load(&g_running)) sceKernelUsleep(1000000);
    return atomic_load(&g_running);
}

static void *worker(void *arg) {
    (void)arg;
    scePthreadSetprio(scePthreadSelf(), LOWEST_PRIORITY);
    if (!wait_sec(START_DELAY_SEC)) return NULL;

    /* No file or no opt_in=1 means off, and then the thread ends. */
    bridge_cfg_t cfg;
    bridge_cfg_load(&cfg);
    if (!cfg.opt_in) {
        notify("Vanta log is OFF. To send bot logs to the developer, put ;vanta_log=1 in plugins.ini");
        return NULL;
    }
    notify("Vanta log is ON: your bot log goes to the developer after each match. OFF: ;vanta_log=0 in plugins.ini");
    load_offset();
    long seen = log_size();
    send_once(&cfg);

    int since_send = 0;
    while (wait_sec(POLL_SEC)) {
        if (since_send < COOLDOWN_SEC) since_send += POLL_SEC;
        if (!match_ended(&seen) || since_send < COOLDOWN_SEC) continue;
        bridge_cfg_load(&cfg);             /* switching off works without a restart */
        if (!cfg.opt_in) {
            notify("Vanta log is OFF now.");
            break;
        }
        send_once(&cfg);
        since_send = 0;
    }
    return NULL;
}

attr_public int32_t plugin_load(int32_t argc, const char *argv[]) {
    (void)argc; (void)argv;
    atomic_store(&g_running, 1);
    if (scePthreadCreate(&g_thread, NULL, worker, NULL, "vanta_log") != 0) {
        atomic_store(&g_running, 0);
        return -1;
    }
    return 0;
}

attr_public int32_t plugin_unload(int32_t argc, const char *argv[]) {
    (void)argc; (void)argv;
    if (atomic_exchange(&g_running, 0)) scePthreadJoin(g_thread, NULL);
    return 0;
}

int32_t attr_module_hidden module_start(size_t argc, const void *args) {
    (void)argc; (void)args;
    return 0;
}

int32_t attr_module_hidden module_stop(size_t argc, const void *args) {
    (void)argc; (void)args;
    return 0;
}
