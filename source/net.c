#include "net.h"

#include <curl/curl.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "app_config.h"
#include "third_party/monocypher-ed25519.h"
#include "update_key.h"

volatile int net_quit;

void net_global_init(void) { curl_global_init(CURL_GLOBAL_DEFAULT); }
void net_global_quit(void) { curl_global_cleanup(); }

void buf_free(Buf *b) {
    free(b->p);
    b->p = NULL;
    b->n = b->cap = 0;
}

static size_t wcb(void *d, size_t sz, size_t nm, void *u) {
    Buf *b = u;
    size_t add = sz * nm, max = b->max ? b->max : (size_t)64 << 20;
    if (b->n + add > max) return 0;  // too big: abort transfer
    if (b->n + add + 1 > b->cap) {
        size_t nc = b->cap ? b->cap * 2 : 65536;
        while (nc < b->n + add + 1) nc *= 2;
        char *np = realloc(b->p, nc);
        if (!np) return 0;
        b->p = np;
        b->cap = nc;
    }
    memcpy(b->p + b->n, d, add);
    b->n += add;
    b->p[b->n] = 0;
    return add;
}

static int pcb(void *u, curl_off_t dt, curl_off_t dn, curl_off_t ut, curl_off_t un) {
    (void)ut;
    (void)un;
    NetProg *p = u;
    p->done = dn;
    if (dt > 0) p->total = dt;
    return 0;
}

int net_get(const char *url, Buf *b, NetProg *prog, volatile int *cancel, long *http) {
    if (http) *http = 0;
    if (net_quit) return NET_CANCEL;
    CURL *c = curl_easy_init();
    if (!c) return NET_CONN_FAIL;
    CURLM *m = curl_multi_init();
    if (!m) { curl_easy_cleanup(c); return NET_CONN_FAIL; }
    curl_easy_setopt(c, CURLOPT_URL, url);
    curl_easy_setopt(c, CURLOPT_USERAGENT, "SE-Hub/" APP_VERSION);
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(c, CURLOPT_MAXREDIRS, 6L);
    // TLS peer is not verified (no CA store in homebrew); .nro integrity comes from the Ed25519 signature
    curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 0L);
    curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 0L);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 8L);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_LIMIT, 64L);  // stalled for 30 s -> fail
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_TIME, 30L);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, wcb);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, b);
    if (prog) {
        curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, pcb);
        curl_easy_setopt(c, CURLOPT_XFERINFODATA, (void *)prog);
    }
    CURLcode rc = CURLE_COULDNT_CONNECT;
    bool stopped = false;
    if (curl_multi_add_handle(m, c) == CURLM_OK) {
        for (;;) {
            if (net_quit || (cancel && *cancel)) { stopped = true; break; }
            int running = 0;
            if (curl_multi_perform(m, &running) != CURLM_OK) break;
            if (!running) {
                CURLMsg *msg;
                int left;
                while ((msg = curl_multi_info_read(m, &left)))
                    if (msg->msg == CURLMSG_DONE && msg->easy_handle == c) rc = msg->data.result;
                break;
            }
            if (curl_multi_poll(m, NULL, 0, 200, NULL) != CURLM_OK) break;
        }
        curl_multi_remove_handle(m, c);
    }
    long code = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
    curl_easy_cleanup(c);
    curl_multi_cleanup(m);
    if (http) *http = code;
    if (stopped) return NET_CANCEL;
    if (rc == CURLE_WRITE_ERROR) return NET_TOO_BIG;
    if (rc != CURLE_OK) return NET_CONN_FAIL;
    if (code == 511) return NET_CONN_FAIL;  // Wi-Fi login page
    return code == 200 ? NET_OK : NET_HTTP_ERR;
}

bool net_sig_ok(const unsigned char sig[64], const void *data, size_t n) {
    return crypto_ed25519_check(sig, UPDATE_PUBKEY, (const uint8_t *)data, n) == 0;
}
