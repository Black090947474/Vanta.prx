/* HTTPS POST to the Discord webhook via the PS4 Http/Ssl libraries.
 *
 * WARNING: this is written blind. There is no PS4 here to run it on, so none of
 * these calls have been executed. The exact sceHttp/sceSsl API may need fixing
 * once it runs on a console. Treat the first builds as debugging material.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <orbis/libkernel.h>
#include <orbis/Sysmodule.h>
#include <orbis/Net.h>
#include <orbis/Ssl.h>
#include <orbis/Http.h>
#include "bridge.h"

#define NET_HEAP (64 * 1024)
#define SSL_HEAP (304 * 1024)
#define HTTP_HEAP (48 * 1024)

int bridge_post_webhook(const char *url, const char *content_type,
                        const char *body, unsigned long body_len) {
    int ok = -1;
    int net = -1, ssl = -1, http = -1, tmpl = -1, conn = -1, req = -1;

    sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_NET);
    sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_SSL);
    sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_HTTP);

    sceNetInit();  /* fails harmlessly when the game has already done it */
    net = sceNetPoolCreate("vanta", NET_HEAP, 0);
    if (net < 0) { ok = net; goto out; }
    ssl = sceSslInit(SSL_HEAP);
    if (ssl < 0) { ok = ssl; goto out; }
    http = sceHttpInit(net, ssl, HTTP_HEAP);
    if (http < 0) { ok = http; goto out; }

    tmpl = sceHttpCreateTemplate(http, "Vanta/" BRIDGE_VERSION, ORBIS_HTTP_VERSION_1_1, 1);
    if (tmpl < 0) { ok = tmpl; goto out; }
    sceHttpSetConnectTimeOut(tmpl, 10 * 1000 * 1000);  /* microseconds */
    sceHttpSetSendTimeOut(tmpl, 20 * 1000 * 1000);
    sceHttpSetRecvTimeOut(tmpl, 20 * 1000 * 1000);
    conn = sceHttpCreateConnectionWithURL(tmpl, url, 1);
    if (conn < 0) { ok = conn; goto out; }
    req = sceHttpCreateRequestWithURL(conn, ORBIS_METHOD_POST, url, body_len);
    if (req < 0) { ok = req; goto out; }

    sceHttpAddRequestHeader(req, "Content-Type", content_type, 0 /* overwrite */);

    ok = sceHttpSendRequest(req, body, body_len);
    if (ok < 0) goto out;

    int status = 0;
    sceHttpGetStatusCode(req, &status);
    ok = (status >= 200 && status < 300) ? 0 : -status;

out:
    if (req >= 0)  sceHttpDeleteRequest(req);
    if (conn >= 0) sceHttpDeleteConnection(conn);
    if (tmpl >= 0) sceHttpDeleteTemplate(tmpl);
    if (http >= 0) sceHttpTerm(http);
    if (ssl >= 0)  sceSslTerm(ssl);  /* the id matters: the cheat has its own context */
    if (net >= 0)  sceNetPoolDestroy(net);
    return ok;
}
