// Catalog (apps.json), version compare and NRO version reader.
// Plain C, no Switch dependencies: also built by the PC tests in test/.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#define CAT_MAX_APPS 48
#define CAT_MAX_SHOTS 8
#define CAT_MAX_TITLES 8

enum { ST_RELEASED, ST_BETA, ST_SOON };

typedef struct {
    char id[24];
    char name[48];
    int status;                       // ST_*
    char desc[2][256];                // [0] vi, [1] en
    char version[24];
    long long size;
    char nro[256], sig[256];
    char path[160];                   // validated: sdmc:/switch/....nro
    int ntitles;
    unsigned long long titles[CAT_MAX_TITLES];
    char icon[128];                   // relative to base (validated)
    int nshots[2];                    // [0] vi, [1] en
    char shots[2][CAT_MAX_SHOTS][128];
} CatApp;

typedef struct {
    int v;
    char base[200];
    char hub_version[24], hub_nro[256], hub_sig[256];
    long long hub_size;
    int napps;
    CatApp apps[CAT_MAX_APPS];
} Catalog;

// parse apps.json; false if not valid JSON / not a catalog. Apps with a bad id/name are skipped,
// unsafe path / image entries are cleared.
bool cat_parse(const char *json, size_t n, Catalog *out);

// version "a.b.c" (optional leading v, up to 4 parts). Empty / invalid counts as 0.0.0.
int ver_cmp(const char *a, const char *b);   // <0, 0, >0
bool ver_valid(const char *v);               // starts with a digit (after optional v)

// install path must be sdmc:/switch/<name>.nro without "..", only safe characters
bool cat_path_ok(const char *path);
// relative image path: [A-Za-z0-9._-/], no "..", no leading '/', ends with .jpg/.jpeg/.png
bool cat_rel_ok(const char *rel);
// app can be downloaded (not "soon", has version + nro + sig + path)
bool cat_downloadable(const CatApp *a);
// screenshots for a language (en empty -> vi); returns count, *list points at the array
int cat_shots(const CatApp *a, int lang, const char (**list)[128]);

// display version from the NACP inside an .nro (asset section). false if missing / not an nro.
bool nro_read_version(const char *path, char *out, size_t n);
// same, from a memory buffer (whole file)
bool nro_version_mem(const unsigned char *buf, size_t len, char *out, size_t n);
