#include "ui.h"

#include <SDL2/SDL_image.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <string.h>
#include <pthread.h>


SDL_Renderer *R;
Input IN;
int ui_focus = 0, ui_layer = 0, ui_top_layer = 0;
int LANG = 0;

static const char *FONT_FILE[3] = {"romfs:/fonts/BeVietnamPro-Regular.ttf", "romfs:/fonts/BeVietnamPro-SemiBold.ttf",
                                   "romfs:/fonts/BeVietnamPro-Bold.ttf"};
static TTF_Font *fonts[3][64];

// ------------------------------------------------------------------ primitives
static void setc(Col c) { SDL_SetRenderDrawColor(R, c.r, c.g, c.b, c.a); }
void fill(int x, int y, int w, int h, Col c) {
    if (w <= 0 || h <= 0) return;
    setc(c);
    SDL_Rect r = {x, y, w, h};
    SDL_RenderFillRect(R, &r);
}

static void corner_rows(int x, int y, int w, int h, int rad, Col c) {
    setc(c);
    for (int dy = 0; dy < rad; dy++) {
        float yy = rad - dy - 0.5f;
        int dx = (int)(rad - SDL_sqrtf((float)rad * rad - yy * yy) + 0.5f);
        SDL_RenderDrawLine(R, x + dx, y + dy, x + w - 1 - dx, y + dy);
        SDL_RenderDrawLine(R, x + dx, y + h - 1 - dy, x + w - 1 - dx, y + h - 1 - dy);
    }
}

void rrect(int x, int y, int w, int h, int rad, Col c) {
    if (rad * 2 > h) rad = h / 2;
    if (rad * 2 > w) rad = w / 2;
    fill(x, y + rad, w, h - 2 * rad, c);
    corner_rows(x, y, w, h, rad, c);
}

void rrect_line(int x, int y, int w, int h, int rad, int t, Col c) {
    // viền: vẽ hình ngoài rồi đè hình trong bằng màu nền đã biết thì không được (nền khác nhau) -> vẽ từng dải
    if (rad * 2 > h) rad = h / 2;
    setc(c);
    for (int k = 0; k < t; k++) {
        int xx = x + k, yy = y + k, ww = w - 2 * k, hh = h - 2 * k, rr = rad - k > 0 ? rad - k : 0;
        SDL_RenderDrawLine(R, xx + rr, yy, xx + ww - 1 - rr, yy);
        SDL_RenderDrawLine(R, xx + rr, yy + hh - 1, xx + ww - 1 - rr, yy + hh - 1);
        SDL_RenderDrawLine(R, xx, yy + rr, xx, yy + hh - 1 - rr);
        SDL_RenderDrawLine(R, xx + ww - 1, yy + rr, xx + ww - 1, yy + hh - 1 - rr);
        for (int a = 0; a <= 90; a += 3) {
            float s = SDL_sinf(a * 3.14159f / 180), co = SDL_cosf(a * 3.14159f / 180);
            int px = (int)(rr - co * rr), py = (int)(rr - s * rr);
            SDL_RenderDrawPoint(R, xx + px, yy + py);
            SDL_RenderDrawPoint(R, xx + ww - 1 - px, yy + py);
            SDL_RenderDrawPoint(R, xx + px, yy + hh - 1 - py);
            SDL_RenderDrawPoint(R, xx + ww - 1 - px, yy + hh - 1 - py);
        }
    }
}

void circle(int cx, int cy, int rad, Col c) {
    setc(c);
    for (int dy = -rad; dy <= rad; dy++) {
        int dx = (int)SDL_sqrtf((float)(rad * rad - dy * dy));
        SDL_RenderDrawLine(R, cx - dx, cy + dy, cx + dx, cy + dy);
    }
}

// ------------------------------------------------------------------ text
TTF_Font *font(int weight, int size) {
    if (size < 8) size = 8;
    if (size > 63) size = 63;
    if (!fonts[weight][size]) fonts[weight][size] = TTF_OpenFont(FONT_FILE[weight], size);
    return fonts[weight][size];
}

static int raw_w(int weight, int size, const char *s) {
    int w = 0, h = 0;
    TTF_Font *f = font(weight, size);
    if (f && s && *s) TTF_SizeUTF8(f, s, &w, &h);
    return w;
}
int text_w(int weight, int size, const char *s) { return s ? raw_w(weight, size, s) : 0; }

#define TCACHE 768
typedef struct { TTF_Font *f; Uint32 col; char *s; SDL_Texture *t; int w, h; } TEnt;
static TEnt tcache[TCACHE];
static int tcount;

static Uint32 hstr(const char *s, Uint32 h) { while (*s) h = h * 31 + (unsigned char)*s++; return h; }

static void tcache_clear(void) {
    for (int i = 0; i < TCACHE; i++) {
        if (tcache[i].t) SDL_DestroyTexture(tcache[i].t);
        free(tcache[i].s);
    }
    memset(tcache, 0, sizeof tcache);
    tcount = 0;
}

static TEnt *text_tex(TTF_Font *f, Col c, const char *s) {
    Uint32 col = (c.r << 24) | (c.g << 16) | (c.b << 8) | c.a;
    Uint32 h = hstr(s, (Uint32)(uintptr_t)f ^ col) % TCACHE;
    for (int k = 0; k < TCACHE; k++) {
        TEnt *e = &tcache[(h + k) % TCACHE];
        if (!e->s) {
            if (tcount > TCACHE * 3 / 4) { tcache_clear(); return text_tex(f, c, s); }
            SDL_Surface *sf = TTF_RenderUTF8_Blended(f, s, (SDL_Color){c.r, c.g, c.b, c.a});
            if (!sf) return NULL;
            e->t = SDL_CreateTextureFromSurface(R, sf);
            e->w = sf->w; e->h = sf->h;
            SDL_FreeSurface(sf);
            e->f = f; e->col = col; e->s = strdup(s);
            tcount++;
            return e;
        }
        if (e->f == f && e->col == col && !strcmp(e->s, s)) return e;
    }
    return NULL;
}

static int u8prev(const char *s, int i) { do i--; while (i > 0 && ((unsigned char)s[i] & 0xC0) == 0x80); return i; }

int text(int x, int y, int weight, int size, Col c, const char *s, int maxw, int align) {
    if (!s || !*s) return 0;
    TTF_Font *f = font(weight, size);
    if (!f) return 0;
    char buf[512];
    snprintf(buf, sizeof buf, "%s", s);
    if (maxw > 0 && raw_w(weight, size, buf) > maxw) {
        int n = (int)strlen(buf);
        while (n > 0) {
            n = u8prev(buf, n);
            char tmp[520];
            memcpy(tmp, buf, n);
            strcpy(tmp + n, "…");
            if (raw_w(weight, size, tmp) <= maxw) { strcpy(buf, tmp); break; }
        }
    }
    TEnt *e = text_tex(f, c, buf);
    if (!e) return 0;
    int dx = x;
    if (align == AL_CENTER) dx = x + (maxw - e->w) / 2;
    else if (align == AL_RIGHT) dx = x + maxw - e->w;
    SDL_Rect d = {dx, y, e->w, e->h};
    SDL_RenderCopy(R, e->t, NULL, &d);
    return e->w;
}

int text_wrap(int x, int y, int weight, int size, Col c, const char *s, int maxw, int line_h) {
    char line[512] = "", word[256];
    int yy = y;
    const char *p = s;
    while (*p) {
        int n = 0;
        while (*p == ' ') p++;
        if (*p == '\n') { text(x, yy, weight, size, c, line, maxw, AL_LEFT); yy += line_h; line[0] = 0; p++; continue; }
        while (p[n] && p[n] != ' ' && p[n] != '\n' && n < 255) n++;
        memcpy(word, p, n); word[n] = 0; p += n;
        char cand[768];
        snprintf(cand, sizeof cand, "%s%s%s", line, line[0] ? " " : "", word);
        if (line[0] && text_w(weight, size, cand) > maxw) {
            text(x, yy, weight, size, c, line, maxw, AL_LEFT);
            yy += line_h;
            snprintf(line, sizeof line, "%s", word);
        } else snprintf(line, sizeof line, "%s", cand);
    }
    if (line[0]) { text(x, yy, weight, size, c, line, maxw, AL_LEFT); yy += line_h; }
    return yy - y;
}

// ------------------------------------------------------------------ textures
// cache theo đường dẫn, tra bằng bảng băm (app có vài trăm icon)
#define TEX_MAX 1024
#define TEX_HASH 2048
typedef struct { char path[96]; SDL_Texture *t; } TexEnt;
static TexEnt texs[TEX_MAX];
static int ntex;
static short tex_slot[TEX_HASH];  // chỉ số + 1, 0 = trống

static unsigned tex_hash(const char *s) {
    unsigned h = 5381;
    while (*s) h = h * 33 + (unsigned char)*s++;
    return h;
}

// tìm theo khóa; *hit = đã có trong cache (kể cả bản tải lỗi = NULL). h_out: ô trống để thêm mới
static SDL_Texture *tex_lookup(const char *key, bool *hit, unsigned *h_out) {
    unsigned h = tex_hash(key) & (TEX_HASH - 1);
    for (int k = 0; k < TEX_HASH; k++, h = (h + 1) & (TEX_HASH - 1)) {
        int i = tex_slot[h] - 1;
        if (i < 0) break;
        if (!strcmp(texs[i].path, key)) { *hit = true; return texs[i].t; }
    }
    *hit = false;
    if (h_out) *h_out = h;
    return NULL;
}

SDL_Texture *tex_find(const char *key, bool *hit) { return tex_lookup(key, hit, NULL); }

void tex_put(const char *key, SDL_Texture *t) {
    bool hit;
    unsigned h;
    tex_lookup(key, &hit, &h);
    if (hit || ntex >= TEX_MAX) return;
    if (t) SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
    snprintf(texs[ntex].path, sizeof texs[ntex].path, "%s", key);
    texs[ntex].t = t;
    tex_slot[h] = (short)(++ntex);
}

SDL_Texture *tex_load(const char *path) {
    bool hit;
    SDL_Texture *t = tex_lookup(path, &hit, NULL);
    if (hit || ntex >= TEX_MAX) return t;
    t = IMG_LoadTexture(R, path);
    tex_put(path, t);
    return t;
}

void icon_file(const char *name, int x, int y, int size) {
    char p[96];
    snprintf(p, sizeof p, "romfs:/icons/%s.png", name);
    SDL_Texture *t = tex_load(p);
    if (!t) return;
    SDL_Rect d = {x, y, size, size};
    SDL_RenderCopy(R, t, NULL, &d);
}

// ------------------------------------------------------------------ focus
typedef struct { int id; SDL_Rect r; } Foc;
static Foc fcur[512];
static int ncur, dir_used, activated_id;
static bool focus_seen;
static int fallback_id;  // mục nhận focus khi mục đang focus biến mất (vd: mục menu của màn hiện tại)
void ui_set_fallback(int id) { fallback_id = id; }

bool ui_init(SDL_Renderer *r) {
    R = r;
    SDL_SetRenderDrawBlendMode(R, SDL_BLENDMODE_BLEND);
    return TTF_Init() == 0 && (IMG_Init(IMG_INIT_PNG | IMG_INIT_JPG) & IMG_INIT_JPG);
}

void ui_quit(void) {
    tcache_clear();
    for (int i = 0; i < ntex; i++) if (texs[i].t) SDL_DestroyTexture(texs[i].t);
    for (int w = 0; w < 3; w++) for (int s = 0; s < 64; s++) if (fonts[w][s]) TTF_CloseFont(fonts[w][s]);
    IMG_Quit();
    TTF_Quit();
}

void ui_frame_begin(void) { ncur = 0; dir_used = 0; activated_id = 0; focus_seen = false; }

bool ui_consume_dir(int d) {
    if (dir_used || IN.dir != d) return false;
    dir_used = 1;
    return true;
}

static bool in_rect(SDL_Rect r, int x, int y) { return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h; }

bool ui_item(int id, SDL_Rect r) {
    if (ui_layer != ui_top_layer) return false;
    if (ncur < 512) fcur[ncur++] = (Foc){id, r};
    if (id == ui_focus) focus_seen = true;
    // chạm: focus sang mục này luôn trong frame này (không thì frame_end tưởng mất focus, nhảy về mục đầu)
    if (IN.tap && in_rect(r, IN.tx, IN.ty)) { ui_focus = id; focus_seen = true; return true; }
    if (id == ui_focus && (IN.down & (1 << 0))) return true;  // HidNpadButton_A = bit 0
    return false;
}

bool ui_focused(int id) { return ui_focus == id && ui_layer == ui_top_layer; }
void ui_set_focus(int id) { ui_focus = id; }

static int grp[16][2], ngrp;
void ui_set_tab_groups(const int (*g)[2], int n) {
    ngrp = n > 16 ? 16 : n;
    for (int i = 0; i < ngrp; i++) { grp[i][0] = g[i][0]; grp[i][1] = g[i][1]; }
}
static int group_of(int id) {
    for (int i = 0; i < ngrp; i++) if (id >= grp[i][0] && id <= grp[i][1]) return i;
    return -1;
}

void ui_frame_end(void) {
    if (!ncur) return;
    if (!focus_seen) {
        ui_focus = fcur[0].id;
        for (int i = 0; i < ncur; i++) if (fallback_id && fcur[i].id == fallback_id) ui_focus = fallback_id;
        return;
    }
    if (dir_used || IN.dir == DIR_NONE) return;
    SDL_Rect a = {0};
    for (int i = 0; i < ncur; i++) if (fcur[i].id == ui_focus) a = fcur[i].r;
    int ax = a.x + a.w / 2, ay = a.y + a.h / 2, best = -1;
    long bestd = 0x7fffffff;
    for (int i = 0; i < ncur; i++) {
        if (fcur[i].id == ui_focus) continue;
        // hàng tab: lên/xuống thì thoát khỏi hàng, không nhảy sang tab khác
        if ((IN.dir == DIR_UP || IN.dir == DIR_DOWN) && group_of(ui_focus) >= 0 && group_of(fcur[i].id) == group_of(ui_focus)) continue;
        SDL_Rect b = fcur[i].r;
        int bx = b.x + b.w / 2, by = b.y + b.h / 2;
        long main_d, cross;
        switch (IN.dir) {
            case DIR_UP: if (b.y + b.h > a.y + 4) continue; main_d = a.y - (b.y + b.h); cross = labs(bx - ax); break;
            case DIR_DOWN: if (b.y < a.y + a.h - 4) continue; main_d = b.y - (a.y + a.h); cross = labs(bx - ax); break;
            case DIR_LEFT: if (b.x + b.w > a.x + 4) continue; main_d = a.x - (b.x + b.w); cross = labs(by - ay); break;
            default: if (b.x < a.x + a.w - 4) continue; main_d = b.x - (a.x + a.w); cross = labs(by - ay); break;
        }
        long d = main_d + cross * 2;
        if (d < bestd) { bestd = d; best = i; }
    }
    if (best >= 0) ui_focus = fcur[best].id;
}

void focus_ring(SDL_Rect r, int rad) { rrect_line(r.x - 3, r.y - 3, r.w + 6, r.h + 6, rad + 3, 3, C_GOLD); }

bool button(int id, int x, int y, int w, int h, const char *label, int style) {
    SDL_Rect r = {x, y, w, h};
    bool act = ui_item(id, r);
    Col bg = style == 0 ? C_GOLD : style == 3 ? C_FIELD : C_CARD;
    Col fg = style == 0 ? C_DARKTXT : style == 2 ? C_RED : C_TEXT;
    rrect(x, y, w, h, 12, bg);
    if (style == 1) rrect_line(x, y, w, h, 12, 1, (Col){0x33, 0x3b, 0x46, 255});
    if (style == 2) rrect_line(x, y, w, h, 12, 1, (Col){0x5a, 0x2b, 0x2b, 255});
    text(x + 8, y + (h - 22) / 2, style == 0 ? FW_BOLD : FW_SEMI, 16, fg, label, w - 16, AL_CENTER);
    if (ui_focused(id)) focus_ring(r, 12);
    return act;
}

void badge_btn(int x, int y, const char *glyph, const char *label, bool gold) {
    int gw = text_w(FW_BOLD, 14, glyph), bw = gw < 14 ? 28 : gw + 16;
    rrect(x, y, bw, 28, 14, gold ? C_GOLD : C_TEXT);
    text(x, y + 4, FW_BOLD, 14, gold ? C_DARKTXT : C_BG, glyph, bw, AL_CENTER);
    text(x + bw + 8, y + 3, FW_REG, 15, C_TEXT2, label, 0, AL_LEFT);
}


// ảnh bo góc: vẽ texture rồi phủ phần ngoài góc bằng màu nền (nền phía sau phải là màu đặc bg)
void img_round(SDL_Texture *t, int x, int y, int w, int h, int rad, Col bg, Uint8 alpha) {
    if (!t) return;
    SDL_SetTextureAlphaMod(t, alpha);
    SDL_Rect d = {x, y, w, h};
    SDL_RenderCopy(R, t, NULL, &d);
    SDL_SetTextureAlphaMod(t, 255);
    if (rad * 2 > h) rad = h / 2;
    if (rad * 2 > w) rad = w / 2;
    setc(bg);
    for (int dy = 0; dy < rad; dy++) {
        float yy = rad - dy - 0.5f;
        int dx = (int)(rad - SDL_sqrtf((float)rad * rad - yy * yy) + 0.5f);
        if (dx <= 0) continue;
        SDL_RenderDrawLine(R, x, y + dy, x + dx - 1, y + dy);
        SDL_RenderDrawLine(R, x + w - dx, y + dy, x + w - 1, y + dy);
        SDL_RenderDrawLine(R, x, y + h - 1 - dy, x + dx - 1, y + h - 1 - dy);
        SDL_RenderDrawLine(R, x + w - dx, y + h - 1 - dy, x + w - 1, y + h - 1 - dy);
    }
}

char dlog_path[128];
static pthread_mutex_t dlog_mx = PTHREAD_MUTEX_INITIALIZER;  // dlog được gọi từ các thread mạng
void dlog(const char *fmt, ...) {
    if (!dlog_path[0]) return;
    pthread_mutex_lock(&dlog_mx);
    FILE *f = fopen(dlog_path, "a");
    if (!f) { pthread_mutex_unlock(&dlog_mx); return; }
    time_t t = time(NULL);
    struct tm *tm = localtime(&t);
    fprintf(f, "%04d-%02d-%02d %02d:%02d:%02d ", tm->tm_year + 1900, tm->tm_mon + 1, tm->tm_mday, tm->tm_hour, tm->tm_min, tm->tm_sec);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
    fputc(10, f);
    fclose(f);
    pthread_mutex_unlock(&dlog_mx);
}
