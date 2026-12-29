#ifndef VANTA_LOG_BRIDGE_H
#define VANTA_LOG_BRIDGE_H
/* Opt-in only. The bridge does nothing until the player sets opt_in=1 in
 * /data/GoldHEN/vanta_log.ini, and it shows a notification whenever it sends,
 * so it is never silent. HWID, keys and codes are removed before sending. */

#ifndef BRIDGE_CFG
#define BRIDGE_CFG   "/data/GoldHEN/vanta_log.ini"
#define BRIDGE_PLUGINS "/data/GoldHEN/plugins.ini"
#endif
#define BRIDGE_URL   "https://vanta-logs.vincent-holm.workers.dev"
#ifndef BRIDGE_LOG
#define BRIDGE_LOG   "/data/GoldHEN/vanta.log"
#define BRIDGE_POS   "/data/GoldHEN/vanta_log.pos"
#endif
#define BRIDGE_VERSION "0.7"

typedef struct {
    int  opt_in;                 /* 0 = off (default). Only 1 enables sending. */
    char webhook[512];           /* where the log goes, BRIDGE_URL unless the ini says otherwise */
} bridge_cfg_t;

/* ini.c */
int  bridge_cfg_load(bridge_cfg_t *out);     /* writes a default off-file if none exists; returns 1 if it existed */

/* net.c -- untested on hardware yet */
int  bridge_post_webhook(const char *url, const char *content_type,
                         const char *body, unsigned long body_len);

#endif
