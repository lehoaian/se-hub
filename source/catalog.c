#include "catalog.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ------------------------------------------------------------------ minimal JSON tokenizer
enum { J_OBJ = 1, J_ARR, J_STR, J_PRIM };
typedef struct { int type, start, end, size; } JTok;  // size: keys (object) / items (array)

typedef struct {
    const char *s;
    size_t n, p;
    JTok *t;
    int nt, max, depth;
} JP;

static void jp_ws(JP *j) {
    while (j->p < j->n && (j->s[j->p] == ' ' || j->s[j->p] == '\t' || j->s[j->p] == '\n' || j->s[j->p] == '\r')) j->p++;
}
static int jp_new(JP *j, int type, int start) {
    if (j->nt >= j->max) return -1;
    j->t[j->nt] = (JTok){type, start, start, 0};
    return j->nt++;
}
static int jp_string(JP *j) {
    if (j->p >= j->n || j->s[j->p] != '"') return -1;
    int k = jp_new(j, J_STR, (int)j->p + 1);
    if (k < 0) return -1;
    j->p++;
    while (j->p < j->n) {
        char c = j->s[j->p];
        if (c == '"') { j->t[k].end = (int)j->p; j->p++; return k; }
        if ((unsigned char)c < 0x20) return -1;
        if (c == '\\') {
            if (j->p + 1 >= j->n) return -1;
            char e = j->s[j->p + 1];
            if (e == 'u') {
                if (j->p + 5 >= j->n) return -1;
                for (int i = 2; i < 6; i++) {
                    char h = j->s[j->p + i];
                    if (!((h >= '0' && h <= '9') || (h >= 'a' && h <= 'f') || (h >= 'A' && h <= 'F'))) return -1;
                }
                j->p += 6;
                continue;
            }
            if (!strchr("\"\\/bfnrt", e)) return -1;
            j->p += 2;
            continue;
        }
        j->p++;
    }
    return -1;
}
static int jp_value(JP *j);
static int jp_value(JP *j) {
    jp_ws(j);
    if (j->p >= j->n) return -1;
    char c = j->s[j->p];
    if (c == '"') return jp_string(j);
    if (c == '{' || c == '[') {
        if (++j->depth > 32) return -1;
        int k = jp_new(j, c == '{' ? J_OBJ : J_ARR, (int)j->p);
        if (k < 0) return -1;
        char close = c == '{' ? '}' : ']';
        j->p++;
        jp_ws(j);
        if (j->p < j->n && j->s[j->p] == close) { j->p++; j->t[k].end = (int)j->p; j->depth--; return k; }
        for (;;) {
            if (c == '{') {
                jp_ws(j);
                if (jp_string(j) < 0) return -1;
                jp_ws(j);
                if (j->p >= j->n || j->s[j->p] != ':') return -1;
                j->p++;
            }
            if (jp_value(j) < 0) return -1;
            j->t[k].size++;
            jp_ws(j);
            if (j->p >= j->n) return -1;
            if (j->s[j->p] == ',') { j->p++; continue; }
            if (j->s[j->p] == close) { j->p++; j->t[k].end = (int)j->p; j->depth--; return k; }
            return -1;
        }
    }
    // number / true / false / null
    size_t st = j->p;
    while (j->p < j->n && strchr("+-.0123456789eEtruefalsn", j->s[j->p]) && j->s[j->p]) j->p++;
    if (j->p == st) return -1;
    size_t l = j->p - st;
    const char *v = j->s + st;
    bool ok = (l == 4 && !memcmp(v, "true", 4)) || (l == 5 && !memcmp(v, "false", 5)) || (l == 4 && !memcmp(v, "null", 4)) ||
              (v[0] == '-' || (v[0] >= '0' && v[0] <= '9'));
    if (!ok) return -1;
    int k = jp_new(j, J_PRIM, (int)st);
    if (k < 0) return -1;
    j->t[k].end = (int)j->p;
    return k;
}

// index just after the subtree starting at i
static int j_skip(const JTok *t, int nt, int i) {
    int left = 1;
    while (left > 0 && i < nt) {
        if (t[i].type == J_OBJ) left += t[i].size * 2;
        else if (t[i].type == J_ARR) left += t[i].size;
        left--;
        i++;
    }
    return i;
}

typedef struct { const char *s; const JTok *t; int nt; } JDoc;

static bool j_keyeq(const JDoc *d, int k, const char *key) {
    size_t l = strlen(key);
    return d->t[k].type == J_STR && (size_t)(d->t[k].end - d->t[k].start) == l && !memcmp(d->s + d->t[k].start, key, l);
}
static int j_get(const JDoc *d, int obj, const char *key) {
    if (obj < 0 || d->t[obj].type != J_OBJ) return -1;
    int i = obj + 1;
    for (int k = 0; k < d->t[obj].size; k++) {
        if (j_keyeq(d, i, key)) return i + 1;
        i = j_skip(d->t, d->nt, i + 1);
    }
    return -1;
}
static int j_item(const JDoc *d, int arr, int idx) {
    if (arr < 0 || d->t[arr].type != J_ARR || idx >= d->t[arr].size) return -1;
    int i = arr + 1;
    for (int k = 0; k < idx; k++) i = j_skip(d->t, d->nt, i);
    return i;
}

static void put_utf8(char *out, size_t n, size_t *o, unsigned cp) {
    char b[4];
    int l;
    if (cp < 0x80) { b[0] = (char)cp; l = 1; }
    else if (cp < 0x800) { b[0] = (char)(0xC0 | (cp >> 6)); b[1] = (char)(0x80 | (cp & 0x3F)); l = 2; }
    else if (cp < 0x10000) { b[0] = (char)(0xE0 | (cp >> 12)); b[1] = (char)(0x80 | ((cp >> 6) & 0x3F)); b[2] = (char)(0x80 | (cp & 0x3F)); l = 3; }
    else { b[0] = (char)(0xF0 | (cp >> 18)); b[1] = (char)(0x80 | ((cp >> 12) & 0x3F)); b[2] = (char)(0x80 | ((cp >> 6) & 0x3F)); b[3] = (char)(0x80 | (cp & 0x3F)); l = 4; }
    if (*o + l + 1 > n) { *o = n; return; }  // full: stop (never cut a character in half)
    memcpy(out + *o, b, l);
    *o += l;
}
static unsigned hex4(const char *p) {
    unsigned v = 0;
    for (int i = 0; i < 4; i++) {
        char c = p[i];
        v = v * 16 + (c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c - 'A' + 10);
    }
    return v;
}
// decoded string value; "" when missing / not a string
static void j_str(const JDoc *d, int k, char *out, size_t n) {
    if (!n) return;
    out[0] = 0;
    if (k < 0 || d->t[k].type != J_STR) return;
    const char *p = d->s + d->t[k].start, *e = d->s + d->t[k].end;
    size_t o = 0;
    while (p < e && o < n) {
        if (*p != '\\') {
            // copy one whole UTF-8 sequence
            int l = ((unsigned char)*p >= 0xF0) ? 4 : ((unsigned char)*p >= 0xE0) ? 3 : ((unsigned char)*p >= 0xC0) ? 2 : 1;
            if (p + l > e) l = (int)(e - p);
            if (o + l + 1 > n) break;
            memcpy(out + o, p, l);
            o += l;
            p += l;
            continue;
        }
        char c = p[1];
        if (c == 'u') {
            unsigned cp = hex4(p + 2);
            p += 6;
            if (cp >= 0xD800 && cp <= 0xDBFF && p + 6 <= e && p[0] == '\\' && p[1] == 'u') {
                unsigned lo = hex4(p + 2);
                if (lo >= 0xDC00 && lo <= 0xDFFF) { cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00); p += 6; }
            }
            if (cp >= 0xD800 && cp <= 0xDFFF) cp = 0xFFFD;
            if (cp == 0) cp = 0xFFFD;
            put_utf8(out, n, &o, cp);
            continue;
        }
        char r = c == 'n' ? '\n' : c == 't' ? '\t' : c == 'r' ? '\r' : c == 'b' ? '\b' : c == 'f' ? '\f' : c;
        if (o + 2 > n) break;
        out[o++] = r;
        p += 2;
    }
    if (o >= n) o = n - 1;
    out[o] = 0;
}
static long long j_num(const JDoc *d, int k) {
    if (k < 0 || d->t[k].type != J_PRIM) return 0;
    char b[32];
    int l = d->t[k].end - d->t[k].start;
    if (l <= 0 || l >= (int)sizeof b) return 0;
    memcpy(b, d->s + d->t[k].start, l);
    b[l] = 0;
    return strtoll(b, NULL, 10);
}

// ------------------------------------------------------------------ validation helpers
static bool safe_chars(const char *s) {
    for (; *s; s++) {
        char c = *s;
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '.' || c == '_' || c == '-' || c == '/')) return false;
    }
    return true;
}
static bool ends_with(const char *s, const char *suf) {
    size_t a = strlen(s), b = strlen(suf);
    return a >= b && !strcmp(s + a - b, suf);
}

bool cat_path_ok(const char *path) {
    static const char pre[] = "sdmc:/switch/";
    if (!path || strncmp(path, pre, sizeof pre - 1)) return false;
    const char *rest = path + sizeof pre - 1;
    if (!*rest || !safe_chars(rest) || strstr(rest, "..") || strstr(rest, "//") || rest[0] == '/') return false;
    return ends_with(rest, ".nro") && strlen(rest) > 4;
}

bool cat_rel_ok(const char *rel) {
    if (!rel || !*rel || rel[0] == '/' || !safe_chars(rel) || strstr(rel, "..") || strstr(rel, "//")) return false;
    return ends_with(rel, ".jpg") || ends_with(rel, ".jpeg") || ends_with(rel, ".png");
}

static bool url_ok(const char *u) { return !strncmp(u, "https://", 8) || !strncmp(u, "http://", 7); }

// ------------------------------------------------------------------ versions
static int vparts(const char *v, long p[4]) {
    p[0] = p[1] = p[2] = p[3] = 0;
    if (!v) return 0;
    if (*v == 'v' || *v == 'V') v++;
    int k = 0;
    while (k < 4 && *v >= '0' && *v <= '9') {
        long x = 0;
        while (*v >= '0' && *v <= '9') { if (x < 100000000) x = x * 10 + (*v - '0'); v++; }
        p[k++] = x;
        if (*v != '.') break;
        v++;
    }
    return k;
}
bool ver_valid(const char *v) {
    long p[4];
    return vparts(v, p) > 0;
}
int ver_cmp(const char *a, const char *b) {
    long x[4], y[4];
    vparts(a, x);
    vparts(b, y);
    for (int k = 0; k < 4; k++) if (x[k] != y[k]) return x[k] < y[k] ? -1 : 1;
    return 0;
}

// ------------------------------------------------------------------ catalog
bool cat_downloadable(const CatApp *a) {
    return a->status != ST_SOON && ver_valid(a->version) && a->nro[0] && a->sig[0] && a->path[0];
}

int cat_shots(const CatApp *a, int lang, const char (**list)[128]) {
    int l = (lang && a->nshots[1] > 0) ? 1 : 0;
    *list = a->shots[l];
    return a->nshots[l];
}

static void get_url(const JDoc *d, int obj, const char *key, char *out, size_t n) {
    j_str(d, j_get(d, obj, key), out, n);
    if (out[0] && !url_ok(out)) out[0] = 0;
}

bool cat_parse(const char *json, size_t n, Catalog *out) {
    memset(out, 0, sizeof *out);
    if (!json || !n) return false;
    int max = 8192;
    JTok *t = malloc(sizeof(JTok) * max);
    if (!t) return false;
    JP j = {json, n, 0, t, 0, max, 0};
    int root = jp_value(&j);
    jp_ws(&j);
    if (root != 0 || t[0].type != J_OBJ || j.p != n) { free(t); return false; }
    JDoc d = {json, t, j.nt};
    out->v = (int)j_num(&d, j_get(&d, 0, "v"));
    j_str(&d, j_get(&d, 0, "base"), out->base, sizeof out->base);
    if (out->base[0] && !url_ok(out->base)) out->base[0] = 0;
    int hub = j_get(&d, 0, "hub");
    j_str(&d, j_get(&d, hub, "version"), out->hub_version, sizeof out->hub_version);
    get_url(&d, hub, "nro", out->hub_nro, sizeof out->hub_nro);
    get_url(&d, hub, "sig", out->hub_sig, sizeof out->hub_sig);
    out->hub_size = j_num(&d, j_get(&d, hub, "size"));
    int apps = j_get(&d, 0, "apps");
    if (out->v < 1 || apps < 0 || t[apps].type != J_ARR) { free(t); return false; }
    for (int i = 0; i < t[apps].size && out->napps < CAT_MAX_APPS; i++) {
        int o = j_item(&d, apps, i);
        if (o < 0 || t[o].type != J_OBJ) continue;
        CatApp *a = &out->apps[out->napps];
        memset(a, 0, sizeof *a);
        j_str(&d, j_get(&d, o, "id"), a->id, sizeof a->id);
        j_str(&d, j_get(&d, o, "name"), a->name, sizeof a->name);
        if (!a->id[0] || !a->name[0]) continue;
        char st[16];
        j_str(&d, j_get(&d, o, "status"), st, sizeof st);
        a->status = !strcmp(st, "released") ? ST_RELEASED : !strcmp(st, "beta") ? ST_BETA : ST_SOON;
        int desc = j_get(&d, o, "desc");
        j_str(&d, j_get(&d, desc, "vi"), a->desc[0], sizeof a->desc[0]);
        j_str(&d, j_get(&d, desc, "en"), a->desc[1], sizeof a->desc[1]);
        if (!a->desc[1][0]) memcpy(a->desc[1], a->desc[0], sizeof a->desc[0]);
        j_str(&d, j_get(&d, o, "version"), a->version, sizeof a->version);
        a->size = j_num(&d, j_get(&d, o, "size"));
        if (a->size < 0) a->size = 0;
        get_url(&d, o, "nro", a->nro, sizeof a->nro);
        get_url(&d, o, "sig", a->sig, sizeof a->sig);
        j_str(&d, j_get(&d, o, "path"), a->path, sizeof a->path);
        if (!cat_path_ok(a->path)) a->path[0] = 0;
        int tl = j_get(&d, o, "titles");
        if (tl >= 0 && t[tl].type == J_ARR)
            for (int k = 0; k < t[tl].size && a->ntitles < CAT_MAX_TITLES; k++) {
                char h[24];
                j_str(&d, j_item(&d, tl, k), h, sizeof h);
                char *end = NULL;
                unsigned long long v = strtoull(h, &end, 16);
                if (strlen(h) == 16 && end && !*end && v) a->titles[a->ntitles++] = v;
            }
        j_str(&d, j_get(&d, o, "icon"), a->icon, sizeof a->icon);
        if (!cat_rel_ok(a->icon)) a->icon[0] = 0;
        int sh = j_get(&d, o, "shots");
        for (int l = 0; l < 2; l++) {
            int arr = j_get(&d, sh, l ? "en" : "vi");
            if (arr < 0 || t[arr].type != J_ARR) continue;
            for (int k = 0; k < t[arr].size && a->nshots[l] < CAT_MAX_SHOTS; k++) {
                char *dst = a->shots[l][a->nshots[l]];
                j_str(&d, j_item(&d, arr, k), dst, 128);
                if (cat_rel_ok(dst)) a->nshots[l]++;
                else dst[0] = 0;
            }
        }
        out->napps++;
    }
    free(t);
    return true;
}

// ------------------------------------------------------------------ NRO -> NACP display version
static uint32_t rd32(const unsigned char *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }
static uint64_t rd64(const unsigned char *p) { return rd32(p) | ((uint64_t)rd32(p + 4) << 32); }

#define NACP_SIZE 0x4000
#define NACP_VER_OFF 0x3060

static bool copy_ver(const unsigned char *v, char *out, size_t n) {
    char tmp[17];
    memcpy(tmp, v, 16);
    tmp[16] = 0;
    for (int i = 0; tmp[i]; i++) if ((unsigned char)tmp[i] < 0x20 || (unsigned char)tmp[i] > 0x7e) { tmp[i] = 0; break; }
    if (!tmp[0]) return false;
    snprintf(out, n, "%s", tmp);
    return true;
}

bool nro_version_mem(const unsigned char *buf, size_t len, char *out, size_t n) {
    if (n) out[0] = 0;
    if (!buf || len < 0x80 || memcmp(buf + 0x10, "NRO0", 4)) return false;
    uint32_t nsz = rd32(buf + 0x18);
    if ((uint64_t)nsz + 0x38 > len) return false;
    const unsigned char *as = buf + nsz;
    if (memcmp(as, "ASET", 4)) return false;
    uint64_t off = rd64(as + 0x18), sz = rd64(as + 0x20);
    if (sz < NACP_VER_OFF + 16 || off > len || (uint64_t)nsz + off + NACP_VER_OFF + 16 > len) return false;
    return copy_ver(as + off + NACP_VER_OFF, out, n);
}

bool nro_read_version(const char *path, char *out, size_t n) {
    if (n) out[0] = 0;
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    unsigned char h[0x80], as[0x38], v[16];
    bool ok = false;
    if (fread(h, 1, sizeof h, f) == sizeof h && !memcmp(h + 0x10, "NRO0", 4)) {
        uint32_t nsz = rd32(h + 0x18);
        if (!fseek(f, (long)nsz, SEEK_SET) && fread(as, 1, sizeof as, f) == sizeof as && !memcmp(as, "ASET", 4)) {
            uint64_t off = rd64(as + 0x18), sz = rd64(as + 0x20);
            if (sz >= NACP_VER_OFF + 16 && off < 0x40000000ULL && !fseek(f, (long)(nsz + off + NACP_VER_OFF), SEEK_SET) &&
                fread(v, 1, 16, f) == 16)
                ok = copy_ver(v, out, n);
        }
    }
    fclose(f);
    return ok;
}
