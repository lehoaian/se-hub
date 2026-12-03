// Background work: catalog fetch, lazy image cache, signed .nro download.
// Every thread is joined in jobs_quit() (never detached: a thread still running after the
// .nro returns to hbloader would crash the console).
#pragma once
#include <SDL2/SDL.h>
#include <stdbool.h>

#include "catalog.h"
#include "net.h"

void jobs_init(void);
void jobs_quit(void);  // stop transfers and join every thread
void mkdirs_for(const char *file_path);  // mkdir -p of the parent directory

// ---- catalog
enum { CJ_IDLE, CJ_BUSY, CJ_DONE };
extern volatile int cat_job_state;
void cat_fetch_async(void);
// after CJ_DONE: result catalog (malloc'd, caller frees; NULL = nothing at all), online = fresh from network,
// date = "dd/mm" of the saved copy. Resets state to CJ_IDLE.
Catalog *cat_take(bool *online, char *date, size_t dn);
// result of the last network fetch: NET_OK, NET_CONN_FAIL (no network) or another NET_* (server / bad list)
extern volatile int cat_last_net;

// ---- images (call from the main thread only)
void img_set_source(const char *base, bool online);
// texture for base+rel, loaded lazily (cache on SD); NULL while loading or on failure (*failed set)
SDL_Texture *img_get(const char *rel, bool *failed);
void img_drop(const char *rel);   // free the texture (keeps the cached file)
void img_retry_failed(void);      // after a refresh

// ---- .nro download
enum { DL_IDLE, DL_RUN, DL_OK, DL_FAIL, DL_CANCELLED };
enum { DLE_NONE, DLE_SIG, DLE_NRO, DLE_BADSIG, DLE_WRITE };
typedef struct {
    volatile int state;
    volatile int err;      // DLE_*
    volatile int cancel;
    NetProg prog;
    long long size_hint;
    bool self;             // SE Hub itself: keep <dest>.new, swap at exit
    char dest[256];
    char id[24];           // app id ("" = hub)
} DlJob;
extern DlJob DL;
void dl_start(const char *id, const char *nro, const char *sig, const char *dest, long long size_hint, bool self);
void dl_reset(void);       // after reading a finished result
// called at exit after romfsExit: replace the running .nro with <path>.new (if a verified one exists)
bool dl_apply_self(const char *path);
