#include "jobs.h"

#include <SDL2/SDL_image.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "app_config.h"
#include "ui.h"

#define CAT_FILE APP_DIR "/apps.json"
#define CAT_DATE APP_DIR "/apps.date"
#define CACHE_DIR APP_DIR "/cache/"

void mkdirs_for(const char *file_path) {
    char p[300];
    snprintf(p, sizeof p, "%s", file_path);
    char *start = strstr(p, ":/");
    start = start ? start + 2 : p;
    for (char *s = start; *s; s++) {
        if (*s != '/') continue;
        *s = 0;
        mkdir(p, 0777);
        *s = '/';
    }
}

static bool write_file_atomic(const char *path, const void *d, size_t n) {
    char tmp[300];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    mkdirs_for(path);
    FILE *f = fopen(tmp, "wb");
    if (!f) return false;
    bool ok = fwrite(d, 1, n, f) == n;
    ok = (fclose(f) == 0) && ok;
    if (ok) {
        remove(path);
        ok = rename(tmp, path) == 0;
    }
    if (!ok) remove(tmp);
    return ok;
}

static char *read_file(const char *path, size_t *n, size_t max) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long l = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (l <= 0 || (size_t)l > max) { fclose(f); return NULL; }
    char *b = malloc(l + 1);
    if (b) {
        *n = fread(b, 1, l, f);
        b[*n] = 0;
    }
    fclose(f);
    return b;
}

// ------------------------------------------------------------------ catalog
volatile int cat_job_state;
static pthread_t cat_th;
static bool cat_th_started;
static Catalog *cat_res;
static bool cat_res_online;
volatile int cat_last_net = NET_OK;
static char cat_res_date[16];

static void *cat_thread(void *arg) {
    (void)arg;
    Catalog *c = malloc(sizeof *c);
    bool online = false;
    char date[16] = "";
    if (c) {
        Buf b = {0};
        b.max = 1 << 20;
        long http = 0;
        int r = net_get(CATALOG_URL, &b, NULL, NULL, &http);
        cat_last_net = r == NET_OK && !cat_parse(b.p, b.n, c) ? NET_HTTP_ERR : r;
        if (cat_last_net == NET_OK) {
            online = true;
            time_t t = time(NULL);
            struct tm *tm = localtime(&t);
            snprintf(date, sizeof date, "%02d/%02d", tm->tm_mday, tm->tm_mon + 1);
            bool saved = write_file_atomic(CAT_FILE, b.p, b.n);
            write_file_atomic(CAT_DATE, date, strlen(date));
            dlog("catalog: online, %d apps, hub %s, saved %d", c->napps, c->hub_version[0] ? c->hub_version : "-", saved);
        } else {
            dlog("catalog: fetch failed (net %d, http %ld, %u bytes)", r, http, (unsigned)b.n);
            size_t n = 0;
            char *s = read_file(CAT_FILE, &n, 1 << 20);
            if (s && cat_parse(s, n, c)) {
                size_t dn = 0;
                char *d = read_file(CAT_DATE, &dn, 15);
                if (d) {
                    snprintf(date, sizeof date, "%s", d);
                    for (char *q = date; *q; q++) if (*q == '\r' || *q == '\n') *q = 0;
                    free(d);
                }
                dlog("catalog: using saved copy (%d apps, %s)", c->napps, date);
            } else {
                free(c);
                c = NULL;
                dlog("catalog: no saved copy");
            }
            free(s);
        }
        buf_free(&b);
    }
    cat_res = c;
    cat_res_online = online;
    snprintf(cat_res_date, sizeof cat_res_date, "%s", date);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    cat_job_state = CJ_DONE;
    return NULL;
}

void cat_fetch_async(void) {
    if (cat_job_state == CJ_BUSY) return;
    if (cat_th_started) { pthread_join(cat_th, NULL); cat_th_started = false; }
    cat_job_state = CJ_BUSY;
    cat_th_started = pthread_create(&cat_th, NULL, cat_thread, NULL) == 0;
    if (!cat_th_started) { cat_res = NULL; cat_job_state = CJ_DONE; }
}

Catalog *cat_take(bool *online, char *date, size_t dn) {
    if (cat_job_state != CJ_DONE) return NULL;
    if (cat_th_started) { pthread_join(cat_th, NULL); cat_th_started = false; }
    Catalog *c = cat_res;
    cat_res = NULL;
    *online = cat_res_online;
    snprintf(date, dn, "%s", cat_res_date);
    cat_job_state = CJ_IDLE;
    return c;
}

// ------------------------------------------------------------------ images
enum { IMG_NONE, IMG_QUEUED, IMG_LOADING, IMG_FILE, IMG_READY, IMG_FAIL };
#define IMG_MAX 256
typedef struct {
    char rel[128];
    char url[340];
    volatile int state;
    unsigned seq;
    SDL_Texture *tex;  // main thread only
} ImgEnt;
static ImgEnt imgs[IMG_MAX];
static int nimg;
static unsigned img_seq;
static char img_base[200];
static bool img_online;
static pthread_mutex_t img_mx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t img_cv = PTHREAD_COND_INITIALIZER;
static pthread_t img_th;
static bool img_th_started;
static volatile int img_stop;

static void cache_path(const char *rel, char *out, size_t n) { snprintf(out, n, CACHE_DIR "%s", rel); }

static void *img_thread(void *arg) {
    (void)arg;
    for (;;) {
        pthread_mutex_lock(&img_mx);
        int pick = -1;
        while (!img_stop) {
            unsigned best = 0;
            pick = -1;
            for (int i = 0; i < nimg; i++)  // newest request first: what is on screen right now
                if (imgs[i].state == IMG_QUEUED && (pick < 0 || imgs[i].seq > best)) { pick = i; best = imgs[i].seq; }
            if (pick >= 0) break;
            pthread_cond_wait(&img_cv, &img_mx);
        }
        if (img_stop) { pthread_mutex_unlock(&img_mx); break; }
        char url[340], path[300];
        snprintf(url, sizeof url, "%s", imgs[pick].url);
        cache_path(imgs[pick].rel, path, sizeof path);
        imgs[pick].state = IMG_LOADING;
        pthread_mutex_unlock(&img_mx);

        Buf b = {0};
        b.max = 4 << 20;
        int r = net_get(url, &b, NULL, NULL, NULL);
        bool ok = r == NET_OK && b.n > 16 && write_file_atomic(path, b.p, b.n);
        if (!ok && r != NET_CANCEL) dlog("image failed: %s (net %d)", url, r);
        buf_free(&b);
        pthread_mutex_lock(&img_mx);
        imgs[pick].state = ok ? IMG_FILE : IMG_FAIL;
        pthread_mutex_unlock(&img_mx);
    }
    return NULL;
}

void img_set_source(const char *base, bool online) {
    pthread_mutex_lock(&img_mx);
    snprintf(img_base, sizeof img_base, "%s", base ? base : "");
    img_online = online && img_base[0];
    pthread_mutex_unlock(&img_mx);
}

static int img_find(const char *rel) {
    for (int i = 0; i < nimg; i++) if (!strcmp(imgs[i].rel, rel)) return i;
    return -1;
}

SDL_Texture *img_get(const char *rel, bool *failed) {
    if (failed) *failed = false;
    if (!rel || !rel[0]) { if (failed) *failed = true; return NULL; }
    pthread_mutex_lock(&img_mx);
    int i = img_find(rel);
    if (i < 0) {
        if (nimg >= IMG_MAX) { pthread_mutex_unlock(&img_mx); if (failed) *failed = true; return NULL; }
        i = nimg++;
        memset(&imgs[i], 0, sizeof imgs[i]);
        snprintf(imgs[i].rel, sizeof imgs[i].rel, "%s", rel);
        imgs[i].state = IMG_NONE;
    }
    if (imgs[i].state == IMG_NONE) {  // new, or a failure being retried: cached file, else queue a download
        ImgEnt *e = &imgs[i];
        char path[300];
        cache_path(rel, path, sizeof path);
        struct stat st;
        if (stat(path, &st) == 0 && st.st_size > 0) e->state = IMG_FILE;
        else if (img_online) {
            snprintf(e->url, sizeof e->url, "%s%s", img_base, rel);
            e->state = IMG_QUEUED;
            e->seq = ++img_seq;
            pthread_cond_signal(&img_cv);
        } else e->state = IMG_FAIL;
    }
    ImgEnt *e = &imgs[i];
    int st = e->state;
    pthread_mutex_unlock(&img_mx);
    if (st == IMG_FILE) {  // decode on the main thread (renderer)
        char path[300];
        cache_path(rel, path, sizeof path);
        e->tex = IMG_LoadTexture(R, path);
        if (e->tex) {
            SDL_SetTextureBlendMode(e->tex, SDL_BLENDMODE_BLEND);
            e->state = IMG_READY;
        } else {
            dlog("image decode failed: %s", rel);
            remove(path);  // broken cache file: fetch again next time
            e->state = IMG_FAIL;
        }
        st = e->state;
    }
    if (st == IMG_FAIL && failed) *failed = true;
    return st == IMG_READY ? e->tex : NULL;
}

void img_drop(const char *rel) {
    pthread_mutex_lock(&img_mx);
    int i = img_find(rel);
    if (i >= 0 && imgs[i].state == IMG_READY) {
        SDL_DestroyTexture(imgs[i].tex);
        imgs[i].tex = NULL;
        imgs[i].state = IMG_FILE;
    }
    pthread_mutex_unlock(&img_mx);
}

void img_retry_failed(void) {
    pthread_mutex_lock(&img_mx);
    for (int i = 0; i < nimg; i++) if (imgs[i].state == IMG_FAIL) imgs[i].state = IMG_NONE;  // next img_get tries again
    pthread_mutex_unlock(&img_mx);
}

// ------------------------------------------------------------------ .nro download
DlJob DL;
static pthread_t dl_th;
static bool dl_th_started;
static char dl_nro[256], dl_sig[256];
static bool self_ready;

static void *dl_thread(void *arg) {
    (void)arg;
    Buf sig = {0}, nro = {0};
    sig.max = 4096;
    int err = DLE_NONE;
    bool cancelled = false;
    int r = net_get(dl_sig, &sig, NULL, &DL.cancel, NULL);
    if (r == NET_CANCEL) cancelled = true;
    else if (r != NET_OK || sig.n != 64) err = DLE_SIG;
    if (!err && !cancelled) {
        r = net_get(dl_nro, &nro, &DL.prog, &DL.cancel, NULL);
        if (r == NET_CANCEL) cancelled = true;
        else if (r != NET_OK || nro.n < 1024) err = DLE_NRO;
    }
    if (!err && !cancelled) {
        if (!net_sig_ok((const unsigned char *)sig.p, nro.p, nro.n) || memcmp(nro.p + 0x10, "NRO0", 4)) err = DLE_BADSIG;
    }
    if (!err && !cancelled && (DL.cancel || net_quit)) cancelled = true;
    if (!err && !cancelled) {
        char tmp[300];
        snprintf(tmp, sizeof tmp, "%s.new", DL.dest);
        mkdirs_for(DL.dest);
        FILE *f = fopen(tmp, "wb");
        bool ok = f && fwrite(nro.p, 1, nro.n, f) == nro.n;
        if (f) ok = (fclose(f) == 0) && ok;
        if (ok && !DL.self) {
            char old[300];
            snprintf(old, sizeof old, "%s.old", DL.dest);
            remove(old);
            bool had = rename(DL.dest, old) == 0;
            ok = rename(tmp, DL.dest) == 0;
            if (ok) remove(old);
            else if (had) rename(old, DL.dest);
        }
        if (!ok) { remove(tmp); err = DLE_WRITE; }
        if (ok && DL.self) self_ready = true;
    }
    dlog("download %s: %s err %d (%u bytes) -> %s", DL.id[0] ? DL.id : "hub", cancelled ? "cancelled" : err ? "failed" : "ok", err,
         (unsigned)nro.n, DL.dest);
    buf_free(&sig);
    buf_free(&nro);
    DL.err = err;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    DL.state = cancelled ? DL_CANCELLED : err ? DL_FAIL : DL_OK;
    return NULL;
}

void dl_start(const char *id, const char *nro, const char *sig, const char *dest, long long size_hint, bool self) {
    if (DL.state == DL_RUN) return;
    if (dl_th_started) { pthread_join(dl_th, NULL); dl_th_started = false; }
    snprintf(dl_nro, sizeof dl_nro, "%s", nro);
    snprintf(dl_sig, sizeof dl_sig, "%s", sig);
    snprintf(DL.dest, sizeof DL.dest, "%s", dest);
    snprintf(DL.id, sizeof DL.id, "%s", id);
    DL.self = self;
    DL.size_hint = size_hint;
    DL.prog.done = 0;
    DL.prog.total = 0;
    DL.cancel = 0;
    DL.err = DLE_NONE;
    DL.state = DL_RUN;
    dlog("download start %s -> %s", id[0] ? id : "hub", dest);
    dl_th_started = pthread_create(&dl_th, NULL, dl_thread, NULL) == 0;
    if (!dl_th_started) { DL.err = DLE_NRO; DL.state = DL_FAIL; }
}

void dl_reset(void) {
    if (DL.state == DL_RUN) return;
    if (dl_th_started) { pthread_join(dl_th, NULL); dl_th_started = false; }
    DL.state = DL_IDLE;
}

bool dl_apply_self(const char *path) {
    if (!self_ready) return false;
    char tmp[300], old[300];
    snprintf(tmp, sizeof tmp, "%s.new", path);
    snprintf(old, sizeof old, "%s.old", path);
    remove(old);
    if (rename(path, old) != 0) return false;
    if (rename(tmp, path) != 0) { rename(old, path); return false; }
    remove(old);
    return true;
}

// ------------------------------------------------------------------ lifecycle
void jobs_init(void) {
    img_stop = 0;
    img_th_started = pthread_create(&img_th, NULL, img_thread, NULL) == 0;
}

void jobs_quit(void) {
    net_quit = 1;
    DL.cancel = 1;
    pthread_mutex_lock(&img_mx);
    img_stop = 1;
    pthread_cond_broadcast(&img_cv);
    pthread_mutex_unlock(&img_mx);
    if (img_th_started) { pthread_join(img_th, NULL); img_th_started = false; }
    if (cat_th_started) { pthread_join(cat_th, NULL); cat_th_started = false; }
    if (dl_th_started) { pthread_join(dl_th, NULL); dl_th_started = false; }
    free(cat_res);
    cat_res = NULL;
    for (int i = 0; i < nimg; i++) if (imgs[i].tex) { SDL_DestroyTexture(imgs[i].tex); imgs[i].tex = NULL; }
    nimg = 0;
}
