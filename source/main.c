// SE Hub: browse, install and update the SE apps (catalog from GitHub, signed .nro downloads).
#include <SDL2/SDL.h>
#include <SDL2/SDL_image.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <switch.h>

#include "app_config.h"
#include "catalog.h"
#include "jobs.h"
#include "net.h"
#include "ui.h"

#define W 1280
#define H 720
#define FOOT_Y 668

// mock colours not in ui.h
#define C_FOCUSCARD ((Col){0x23, 0x29, 0x1f, 255})
#define C_DLGLINE ((Col){0x2f, 0x36, 0x40, 255})
#define C_BTNLINE ((Col){0x33, 0x3b, 0x46, 255})
#define C_PILLLINE ((Col){0x4a, 0x54, 0x62, 255})
#define C_OFFBG ((Col){0x2a, 0x1d, 0x1b, 255})
#define C_DIMBG ((Col){5, 7, 10, 190})

// ------------------------------------------------------------------ state
static char self_path[256] = APP_DEFAULT_NRO;
static bool quit_app, restart_app;

static Catalog *CAT;
static bool cat_online;          // current list came from the network this session
// why the list is not fresh: no connection vs. server answered but no usable list
static const char *off_reason(void) {
    return cat_last_net == NET_CONN_FAIL ? T("Không có mạng", "Offline") : T("Không tải được danh sách", "Could not load list");
}
static bool cat_loading;
static char cat_date[16];

typedef struct {
    bool installed;
    char inst[24];
    int game;                    // -1 unknown, 0 no, 1 yes
} AppLocal;
static AppLocal LOC[CAT_MAX_APPS];

static bool ns_known;            // application list read OK
static u64 *owned;
static int nowned;

static int filter;               // 0 all, 1 installed, 2 game on console
static int vis[CAT_MAX_APPS], nvis, sel, scroll_row;

enum { DLG_NONE, DLG_DETAIL, DLG_CANCEL, DLG_HUBUPD, DLG_HUBDL, DLG_HUBDONE };
static int dialog, cancel_parent, dlg_focus;
static int detail;               // index into CAT->apps
static int shot_idx;
static char hub_new_ver[24];

static char toast[160];
static Uint32 toast_until;
static void say(const char *s) {
    snprintf(toast, sizeof toast, "%s", s);
    toast_until = SDL_GetTicks() + 3000;
}

// ------------------------------------------------------------------ input
static PadState pad;
static Uint32 dir_next;
static int dir_last, last_tx, last_ty, start_tx, start_ty;
static bool was_touch;

static void read_input(void) {
    padUpdate(&pad);
    IN.down = padGetButtonsDown(&pad);
    IN.held = padGetButtons(&pad);
    int d = (IN.held & HidNpadButton_AnyUp) ? DIR_UP : (IN.held & HidNpadButton_AnyDown) ? DIR_DOWN
          : (IN.held & HidNpadButton_AnyLeft) ? DIR_LEFT : (IN.held & HidNpadButton_AnyRight) ? DIR_RIGHT : DIR_NONE;
    Uint32 now = SDL_GetTicks();
    IN.dir = DIR_NONE;
    if (d != dir_last) { IN.dir = d; dir_next = now + 350; }
    else if (d && now >= dir_next) { IN.dir = d; dir_next = now + 80; }
    dir_last = d;
    HidTouchScreenState ts = {0};
    hidGetTouchScreenStates(&ts, 1);
    IN.tap = false;
    if (ts.count > 0) {
        int x = ts.touches[0].x, y = ts.touches[0].y;
        if (!was_touch) { start_tx = x; start_ty = y; }
        last_tx = x; last_ty = y;
        IN.touching = true; IN.tx = x; IN.ty = y;
        was_touch = true;
    } else {
        if (was_touch && abs(last_tx - start_tx) < 24 && abs(last_ty - start_ty) < 24) { IN.tap = true; IN.tx = last_tx; IN.ty = last_ty; }
        IN.touching = false;
        was_touch = false;
    }
}
static bool tapped(SDL_Rect r) { return IN.tap && IN.tx >= r.x && IN.ty >= r.y && IN.tx < r.x + r.w && IN.ty < r.y + r.h; }
#define PRESSED(b) (IN.down & (b))

// ------------------------------------------------------------------ language (APP_DIR/lang.txt, like the other SE apps)
static void lang_load(void) {
    FILE *f = fopen(APP_DIR "/lang.txt", "r");
    if (!f) return;
    char b[8] = {0};
    if (fgets(b, sizeof b, f)) LANG = b[0] == 'e';
    fclose(f);
}
static void lang_save(void) {
    mkdir(APP_DIR, 0777);
    FILE *f = fopen(APP_DIR "/lang.txt", "w");
    if (f) { fputs(LANG ? "en" : "vi", f); fclose(f); }
}

// ------------------------------------------------------------------ log file size limit
static void log_trim(const char *path, long max, long keep) {
    FILE *f = fopen(path, "rb");
    if (!f) return;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    if (n <= max) { fclose(f); return; }
    char *b = malloc(keep);
    if (!b) { fclose(f); remove(path); return; }
    fseek(f, n - keep, SEEK_SET);
    long got = (long)fread(b, 1, keep, f);
    fclose(f);
    long s = 0;
    while (s < got && b[s] != 10) s++;
    if (s < got) s++;
    f = fopen(path, "wb");
    if (f) { fwrite(b + s, 1, got - s, f); fclose(f); }
    free(b);
}

// ------------------------------------------------------------------ local state: installed versions, games on console
static void load_owned(void) {
    Result rc = nsInitialize();
    if (R_FAILED(rc)) { dlog("nsInitialize failed 0x%X", rc); return; }
    NsApplicationRecord rec[64];
    int cap = 0;
    for (s32 off = 0;; off += 64) {
        s32 n = 0;
        rc = nsListApplicationRecord(rec, 64, off, &n);
        if (R_FAILED(rc)) { dlog("nsListApplicationRecord failed 0x%X at %d", rc, (int)off); break; }
        for (int i = 0; i < n; i++) {
            if (nowned >= cap) {
                cap = cap ? cap * 2 : 128;
                u64 *np = realloc(owned, cap * sizeof *owned);
                if (!np) { rc = 1; break; }
                owned = np;
            }
            owned[nowned++] = rec[i].application_id;
        }
        if (n < 64 || off > 8192) break;
    }
    nsExit();
    ns_known = R_SUCCEEDED(rc);
    dlog("games on console: %d (known %d)", nowned, ns_known);
}

static void scan_local(void) {
    if (!CAT) return;
    for (int i = 0; i < CAT->napps; i++) {
        CatApp *a = &CAT->apps[i];
        AppLocal *l = &LOC[i];
        memset(l, 0, sizeof *l);
        if (a->path[0]) {
            struct stat st;
            l->installed = stat(a->path, &st) == 0;
            if (l->installed) nro_read_version(a->path, l->inst, sizeof l->inst);
        }
        l->game = -1;
        if (ns_known) {
            l->game = 0;
            for (int t = 0; t < a->ntitles && !l->game; t++)
                for (int k = 0; k < nowned; k++) if (owned[k] == a->titles[t]) { l->game = 1; break; }
        }
    }
}

static int count_filter(int f) {
    int n = 0;
    if (!CAT) return 0;
    for (int i = 0; i < CAT->napps; i++)
        if (f == 0 || (f == 1 && LOC[i].installed) || (f == 2 && LOC[i].game == 1)) n++;
    return n;
}

static void rebuild_vis(void) {
    int keep = (nvis > 0 && sel < nvis) ? vis[sel] : -1;
    nvis = 0;
    if (CAT)
        for (int i = 0; i < CAT->napps; i++)
            if (filter == 0 || (filter == 1 && LOC[i].installed) || (filter == 2 && LOC[i].game == 1)) vis[nvis++] = i;
    sel = 0;
    for (int k = 0; k < nvis; k++) if (vis[k] == keep) sel = k;
    scroll_row = 0;
    if (sel / 4 > 1) scroll_row = sel / 4 - 1;
}

// ------------------------------------------------------------------ actions
enum { ACT_SOON, ACT_DOWNLOAD, ACT_UPDATE, ACT_LATEST };
static int app_action(int i) {
    CatApp *a = &CAT->apps[i];
    if (!cat_downloadable(a)) return ACT_SOON;
    if (!LOC[i].installed) return ACT_DOWNLOAD;
    if (!LOC[i].inst[0] || ver_cmp(a->version, LOC[i].inst) > 0) return ACT_UPDATE;
    return ACT_LATEST;
}
static bool action_enabled(int i) {
    int k = app_action(i);
    return (k == ACT_DOWNLOAD || k == ACT_UPDATE) && cat_online && DL.state != DL_RUN;
}
static void action_label(int i, char *out, size_t n) {
    switch (app_action(i)) {
        case ACT_SOON: snprintf(out, n, "%s", T("Sắp ra mắt", "Coming soon")); break;
        case ACT_DOWNLOAD: snprintf(out, n, "%s", T("Tải về", "Download")); break;
        case ACT_UPDATE: snprintf(out, n, T("Cập nhật lên %s", "Update to %s"), CAT->apps[i].version); break;
        default: snprintf(out, n, "%s", T("Đã mới nhất", "Up to date")); break;
    }
}
static bool hub_update_available(void) {
    return CAT && cat_online && ver_valid(CAT->hub_version) && ver_cmp(CAT->hub_version, APP_VERSION) > 0 && CAT->hub_nro[0] && CAT->hub_sig[0];
}
static bool downloading_app(int i) { return DL.state == DL_RUN && !DL.self && CAT && !strcmp(DL.id, CAT->apps[i].id); }

static void fmt_size(long long b, char *out, size_t n) {
    if (b <= 0) { snprintf(out, n, "—"); return; }
    if (b < 1024 * 1024) { snprintf(out, n, "%lld KB", (b + 1023) / 1024); return; }
    int tenths = (int)((b * 10 + 524288) / 1048576);
    snprintf(out, n, "%d%s%d MB", tenths / 10, LANG ? "." : ",", tenths % 10);
}
static void fmt_mb(long long b, char *out, size_t n) {  // "0,9" (no unit)
    int tenths = (int)((b * 10 + 524288) / 1048576);
    snprintf(out, n, "%d%s%d", tenths / 10, LANG ? "." : ",", tenths % 10);
}
static int dl_percent(void) {
    long long tot = DL.prog.total > 0 ? DL.prog.total : DL.size_hint;
    if (tot <= 0) return 0;
    long long p = DL.prog.done * 100 / tot;
    return p > 100 ? 100 : (int)p;
}
static void dl_amount(char *out, size_t n) {  // "0,9 / 1,4 MB"
    long long tot = DL.prog.total > 0 ? DL.prog.total : DL.size_hint;
    char a[16], b[16];
    fmt_mb(DL.prog.done, a, sizeof a);
    fmt_mb(tot, b, sizeof b);
    snprintf(out, n, "%s / %s MB", a, b);
}

// ------------------------------------------------------------------ drawing helpers
static Col blend(Col fg, Col bg, float a) {
    return (Col){(Uint8)(fg.r * a + bg.r * (1 - a)), (Uint8)(fg.g * a + bg.g * (1 - a)), (Uint8)(fg.b * a + bg.b * (1 - a)), 255};
}
static int font_h(int weight, int size) {
    TTF_Font *f = font(weight, size);
    return f ? TTF_FontHeight(f) : size + size / 3;
}
// text vertically centred on cy
static int textc(int x, int cy, int weight, int size, Col c, const char *s, int maxw, int align) {
    return text(x, cy - font_h(weight, size) / 2, weight, size, c, s, maxw, align);
}
static void ring(SDL_Rect r, int rad) { rrect_line(r.x - 6, r.y - 6, r.w + 12, r.h + 12, rad + 6, 3, C_GOLD); }  // outline 3px, offset 3px
static void dim_screen(void) { fill(0, 0, W, H, C_DIMBG); }

// kind: 0 gold, 1 grey (disabled), 2 outline
static void btn(SDL_Rect r, const char *label, int kind, bool focus, int size) {
    Col bg = kind == 0 ? C_GOLD : kind == 1 ? C_FIELD : C_CARD;
    Col fg = kind == 0 ? C_DARKTXT : kind == 1 ? C_DIM : C_TEXT;
    rrect(r.x, r.y, r.w, r.h, 12, bg);
    if (kind == 2) rrect_line(r.x, r.y, r.w, r.h, 12, 1, C_BTNLINE);
    textc(r.x + 8, r.y + r.h / 2, kind == 0 ? FW_BOLD : FW_SEMI, size, fg, label, r.w - 16, AL_CENTER);
    if (focus) ring(r, 12);
}

static void status_badge(int x, int y, int st) {
    const char *l = st == ST_RELEASED ? T("Đã phát hành", "Released") : st == ST_BETA ? "Beta" : T("Sắp ra mắt", "Coming soon");
    Col bg = st == ST_RELEASED ? (Col){0x1f, 0x3a, 0x1b, 255} : st == ST_BETA ? C_GOLDBG : C_FIELD;
    Col fg = st == ST_RELEASED ? C_GREENTXT : st == ST_BETA ? C_GOLD : C_MUTED;
    int w = text_w(FW_BOLD, 12, l) + 18;
    rrect(x, y, w, 22, 7, bg);
    textc(x + 9, y + 11, FW_BOLD, 12, fg, l, 0, AL_LEFT);
}

static void game_line(int x, int y, int game, int size) {
    if (game < 0) return;
    circle(x + 4, y + 10, 4, game ? C_GREEN : C_DIM);
    textc(x + 15, y + 10, FW_REG, size, game ? C_GREENTXT : C_MUTED, game ? T("Máy có game", "Game on this console") : T("Chưa có game", "No game found"), 250, AL_LEFT);
}

static void app_icon(const CatApp *a, int x, int y, int s, int rad, Col bg) {
    bool failed;
    SDL_Texture *t = img_get(a->icon, &failed);
    if (!t) { rrect(x, y, s, s, rad, C_FIELD); return; }
    bool soon = a->status == ST_SOON;
    if (soon) SDL_SetTextureColorMod(t, 175, 175, 175);
    img_round(t, x, y, s, s, rad, bg, soon ? 140 : 255);
    if (soon) SDL_SetTextureColorMod(t, 255, 255, 255);
}

// key hint in the footer, returns advance
static int hint(int x, const char *key, const char *label) {
    int kw = text_w(FW_BOLD, 14, key) + 12;
    if (kw < 28) kw = 28;
    rrect(x, FOOT_Y + 12, kw, 28, 14, C_TEXT);
    textc(x, FOOT_Y + 26, FW_BOLD, 14, C_BG, key, kw, AL_CENTER);
    int lw = textc(x + kw + 8, FOOT_Y + 26, FW_REG, 15, C_TEXT2, label, 0, AL_LEFT);
    return kw + 8 + lw + 32;
}

// ------------------------------------------------------------------ header
static SDL_Rect hub_pill_rect;
static void draw_header(void) {
    fill(0, 0, W, 64, C_BAR);
    fill(0, 63, W, 1, C_LINE);
    SDL_Texture *ic = tex_load("romfs:/se_icon.png");
    if (ic) { SDL_Rect d = {20, 14, 36, 36}; SDL_RenderCopy(R, ic, NULL, &d); }
    textc(66, 32, FW_BOLD, 22, C_TEXT, "SE Hub", 0, AL_LEFT);
    hub_pill_rect = (SDL_Rect){0, 0, 0, 0};
    if (hub_update_available() && DL.state != DL_RUN) {
        char a[48];
        snprintf(a, sizeof a, "%s %s", T("Có bản mới", "New version"), CAT->hub_version);
        const char *b = T("Cập nhật SE Hub", "Update SE Hub");
        int wa = text_w(FW_REG, 15, a), wb = text_w(FW_BOLD, 15, b), wz = text_w(FW_BOLD, 12, "ZL") + 20;
        int w = 14 + wa + 12 + wb + 12 + wz + 14;
        hub_pill_rect = (SDL_Rect){176, 14, w, 36};
        rrect(176, 14, w, 36, 18, C_CARD);
        rrect_line(176, 14, w, 36, 18, 1, C_GOLD);
        int x = 190;
        textc(x, 32, FW_REG, 15, C_TEXT2, a, 0, AL_LEFT);
        x += wa + 12;
        textc(x, 32, FW_BOLD, 15, C_GOLD, b, 0, AL_LEFT);
        x += wb + 12;
        rrect(x, 20, wz, 24, 12, C_TEXT);
        textc(x, 32, FW_BOLD, 12, C_BG, "ZL", wz, AL_CENTER);
    }
    // right: connection pill + version pill
    char v[24];
    snprintf(v, sizeof v, "v%s", APP_VERSION);
    int vw = text_w(FW_SEMI, 15, v) + 28, vx = W - 24 - vw;
    rrect_line(vx, 16, vw, 32, 16, 1, C_PILLLINE);
    textc(vx, 32, FW_SEMI, 15, C_TEXT2, v, vw, AL_CENTER);
    char s[96];
    Col bg = C_CARD, fg = C_TEXT2, dot = C_GREEN;
    if (cat_loading) {
        snprintf(s, sizeof s, "%s", T("Đang tải danh sách", "Loading list"));
        dot = C_DIM;
    } else if (cat_online) snprintf(s, sizeof s, "%s", T("Đã kết nối", "Online"));
    else {
        const char *why = off_reason();
        if (cat_date[0] && CAT) snprintf(s, sizeof s, T("%s · dùng danh sách ngày %s", "%s · using list from %s"), why, cat_date);
        else snprintf(s, sizeof s, "%s", why);
        bg = C_OFFBG; fg = C_RED; dot = C_RED;
    }
    int sw = 14 + 8 + 7 + text_w(FW_SEMI, 15, s) + 14, sx = vx - 10 - sw;
    rrect(sx, 16, sw, 32, 16, bg);
    circle(sx + 18, 32, 4, dot);
    textc(sx + 29, 32, FW_SEMI, 15, fg, s, 0, AL_LEFT);
}

// ------------------------------------------------------------------ main grid
#define CW 296
#define CH 252
#define GX 16
#define GY 16
#define GRID_Y 134
static SDL_Rect chip_rect[3];

static SDL_Rect card_rect(int k) {
    int row = k / 4 - scroll_row;
    return (SDL_Rect){24 + (k % 4) * (CW + GX), GRID_Y + row * (CH + GY), CW, CH};
}

static void draw_filters(void) {
    const char *labs[3] = {T("Tất cả", "All"), T("Đã cài", "Installed"), T("Có game trên máy", "Game on console")};
    int x = 24;
    for (int i = 0; i < 3; i++) {
        chip_rect[i] = (SDL_Rect){0, 0, 0, 0};
        if (i == 2 && !ns_known) continue;
        char cnt[12];
        snprintf(cnt, sizeof cnt, "%d", count_filter(i));
        int w = 18 + text_w(FW_SEMI, 15, labs[i]) + 8 + text_w(FW_SEMI, 15, cnt) + 18;
        bool on = filter == i;
        if (on) rrect(x, 80, w, 40, 20, C_TEXT);
        else rrect_line(x, 80, w, 40, 20, 1, C_BTNLINE);
        Col fg = on ? C_BG : C_TEXT2;
        int lw = textc(x + 18, 100, FW_SEMI, 15, fg, labs[i], 0, AL_LEFT);
        textc(x + 18 + lw + 8, 100, FW_SEMI, 15, blend(fg, on ? C_TEXT : C_BG, 0.6f), cnt, 0, AL_LEFT);
        chip_rect[i] = (SDL_Rect){x, 80, w, 40};
        x += w + 8;
    }
}

static void draw_card(int k) {
    int i = vis[k];
    CatApp *a = &CAT->apps[i];
    SDL_Rect r = card_rect(k);
    bool foc = k == sel && dialog == DLG_NONE;
    Col bg = foc ? C_FOCUSCARD : C_CARD;
    rrect(r.x, r.y, r.w, r.h, 16, bg);
    app_icon(a, r.x + 16, r.y + 16, 64, 14, bg);
    text(r.x + 96, r.y + 16, FW_BOLD, 19, C_TEXT, a->name, r.w - 112, AL_LEFT);
    status_badge(r.x + 96, r.y + 46, a->status);
    text(r.x + 16, r.y + 90, FW_REG, 13, C_MUTED, a->desc[LANG], r.w - 32, AL_LEFT);
    char vl[96] = "";
    if (a->version[0]) {
        snprintf(vl, sizeof vl, T("Mới nhất %s", "Latest %s"), a->version);
        if (LOC[i].installed && LOC[i].inst[0]) {
            size_t l = strlen(vl);
            snprintf(vl + l, sizeof vl - l, T(" · Đã cài %s", " · Installed %s"), LOC[i].inst);
        }
    }
    text(r.x + 16, r.y + 122, FW_REG, 14, C_DIM, vl, r.w - 32, AL_LEFT);
    game_line(r.x + 16, r.y + 152, LOC[i].game, (a->status == ST_SOON && LOC[i].game != 1) ? 13 : 14);
    if (downloading_app(i)) {
        int bx = r.x + 16, by = r.y + r.h - 58, bw = r.w - 32;
        rrect(bx, by, bw, 10, 5, C_FIELD);
        rrect(bx, by, bw * dl_percent() / 100, 10, 5, C_GOLD);
        char am[48], t2[96];
        dl_amount(am, sizeof am);
        snprintf(t2, sizeof t2, "%s %d%% · %s", T("Đang tải", "Downloading"), dl_percent(), am);
        text(bx, by + 18, FW_SEMI, 14, C_TEXT2, t2, bw, AL_LEFT);
    } else {
        char lab[64];
        action_label(i, lab, sizeof lab);
        btn((SDL_Rect){r.x + 16, r.y + r.h - 60, r.w - 32, 44}, lab, action_enabled(i) ? 0 : 1, false, 16);
    }
    if (foc) ring(r, 16);
}

static void draw_grid(void) {
    if (!CAT) {
        textc(0, 380, FW_SEMI, 18, C_MUTED, cat_loading ? T("Đang tải danh sách…", "Loading…") : T("Chưa tải được danh sách ứng dụng", "Could not load the app list"), W, AL_CENTER);
        return;
    }
    if (!nvis) {
        textc(0, 380, FW_SEMI, 18, C_MUTED, T("Không có ứng dụng nào", "No apps here"), W, AL_CENTER);
        return;
    }
    for (int k = scroll_row * 4; k < nvis && k < (scroll_row + 2) * 4; k++) draw_card(k);
    int rows = (nvis + 3) / 4;
    if (rows > 2) {  // scroll position
        int th = 520, bh = th * 2 / rows, by = GRID_Y + (th - bh) * scroll_row / (rows - 2);
        rrect(1264, GRID_Y, 4, th, 2, C_CARD);
        rrect(1264, by, 4, bh, 2, C_DIM);
    }
}

// ------------------------------------------------------------------ detail dialog
static SDL_Rect detail_btn, thumb_rect[4];
static int thumb_first;

static void draw_detail(void) {
    CatApp *a = &CAT->apps[detail];
    AppLocal *l = &LOC[detail];
    const char (*shots)[128];
    int ns = cat_shots(a, LANG, &shots);
    int x, y, w, h, rx, rw;
    if (ns) { x = 40; y = 22; w = 1200; h = 628; rx = 28 + 720 + 28; rw = w - rx - 28; }
    else { x = 340; y = 70; w = 600; h = 580; rx = 32; rw = w - 64; }
    rrect(x, y, w, h, 20, C_CARD);
    rrect_line(x, y, w, h, 20, 1, C_DLGLINE);
    for (int k = 0; k < 4; k++) thumb_rect[k] = (SDL_Rect){0, 0, 0, 0};
    if (ns) {
        if (shot_idx >= ns) shot_idx = ns - 1;
        bool failed;
        SDL_Texture *big = img_get(shots[shot_idx], &failed);
        if (big) img_round(big, x + 28, y + 28, 720, 405, 14, C_CARD, 255);
        else rrect(x + 28, y + 28, 720, 405, 14, C_FIELD);
        rrect_line(x + 28, y + 28, 720, 405, 14, 1, C_BTNLINE);
        char cnt[16];
        snprintf(cnt, sizeof cnt, "%d / %d", shot_idx + 1, ns);
        int cw = text_w(FW_SEMI, 14, cnt) + 24, cx = x + 28 + 720 - 32 - cw;
        rrect(cx, y + 42, cw, 30, 15, (Col){15, 18, 22, 217});
        textc(cx, y + 57, FW_SEMI, 14, C_TEXT, cnt, cw, AL_CENTER);
        if (shot_idx < thumb_first) thumb_first = shot_idx;
        if (shot_idx > thumb_first + 3) thumb_first = shot_idx - 3;
        for (int k = 0; k < 4 && thumb_first + k < ns; k++) {
            int si = thumb_first + k, tx = x + 28 + k * 180;
            SDL_Texture *t = img_get(shots[si], &failed);
            if (t) img_round(t, tx, y + 447, 168, 94, 10, C_CARD, si == shot_idx ? 255 : 140);
            else rrect(tx, y + 447, 168, 94, 10, C_FIELD);
            if (si == shot_idx) rrect_line(tx - 3, y + 444, 174, 100, 12, 3, C_GOLD);
            thumb_rect[k] = (SDL_Rect){tx, y + 447, 168, 94};
        }
    }
    int X = x + rx;
    app_icon(a, X, y + 28, 84, 18, C_CARD);
    text(X + 100, y + 30, FW_BOLD, 28, C_TEXT, a->name, rw - 100, AL_LEFT);
    status_badge(X + 100, y + 76, a->status);
    text_wrap(X, y + 128, FW_REG, 15, C_TEXT2, a->desc[LANG], rw, 22);
    char sz[24];
    fmt_size(a->size, sz, sizeof sz);
    const char *inst = !l->installed ? T("Chưa cài", "Not installed") : l->inst[0] ? l->inst : T("Đã cài", "Installed");
    const char *rows[4][2] = {{T("Bản mới nhất", "Latest version"), a->version[0] ? a->version : "—"},
                              {T("Đã cài trên thẻ nhớ", "Installed on SD card"), inst},
                              {T("Dung lượng", "Size"), a->size > 0 ? sz : "—"},
                              {T("Game trên máy", "Game on console"), l->game == 1 ? T("Có", "Yes") : T("Không", "No")}};
    int yy = y + 200;
    for (int k = 0; k < 4; k++) {
        if (k == 3 && l->game < 0) continue;
        textc(X, yy + 11, FW_REG, 15, C_MUTED, rows[k][0], rw / 2, AL_LEFT);
        textc(X + rw / 2, yy + 11, FW_SEMI, 17, C_TEXT, rows[k][1], rw - rw / 2, AL_RIGHT);
        fill(X, yy + 32, rw, 1, C_LINE);
        yy += 48;
    }
    detail_btn = (SDL_Rect){X, y + h - 76, rw, 48};
    if (downloading_app(detail)) {
        int by = y + h - 148;
        rrect(X, by, rw, 14, 7, C_FIELD);
        rrect(X, by, rw * dl_percent() / 100, 14, 7, C_GOLD);
        char p[48], am[48];
        snprintf(p, sizeof p, "%s %d%%", T("Đang tải", "Downloading"), dl_percent());
        dl_amount(am, sizeof am);
        textc(X, by + 36, FW_SEMI, 15, C_TEXT, p, rw / 2, AL_LEFT);
        textc(X + rw / 2, by + 36, FW_SEMI, 15, C_TEXT2, am, rw - rw / 2, AL_RIGHT);
        btn(detail_btn, T("Hủy tải", "Cancel download"), 2, dialog == DLG_DETAIL, 16);
    } else {
        char lab[64];
        action_label(detail, lab, sizeof lab);
        btn(detail_btn, lab, action_enabled(detail) ? 0 : 1, dialog == DLG_DETAIL, 16);
    }
}

// ------------------------------------------------------------------ confirm-style dialogs
static SDL_Rect cb[2];
static void draw_confirm(const char *title, const char *body, const char *b1, int k1, const char *b2, int k2) {
    int w = 520, h = 250, x = (W - w) / 2, y = (H - h) / 2 - 20;
    rrect(x, y, w, h, 20, C_CARD);
    rrect_line(x, y, w, h, 20, 1, C_DLGLINE);
    textc(x, y + 48, FW_BOLD, 22, C_TEXT, title, w, AL_CENTER);
    if (body) textc(x + 16, y + 95, FW_REG, 16, C_TEXT2, body, w - 32, AL_CENTER);
    cb[0] = (SDL_Rect){x + 32, y + 158, 216, 48};
    cb[1] = (SDL_Rect){x + 272, y + 158, 216, 48};
    if (b2) {
        btn(cb[0], b1, k1, dlg_focus == 0, 16);
        btn(cb[1], b2, k2, dlg_focus == 1, 16);
    } else {
        cb[0] = (SDL_Rect){x + 152, y + 158, 216, 48};
        cb[1] = (SDL_Rect){0, 0, 0, 0};
        btn(cb[0], b1, k1, true, 16);
    }
}

static void draw_hub_progress(void) {
    int w = 520, h = 250, x = (W - w) / 2, y = (H - h) / 2 - 20;
    rrect(x, y, w, h, 20, C_CARD);
    rrect_line(x, y, w, h, 20, 1, C_DLGLINE);
    textc(x, y + 48, FW_BOLD, 22, C_TEXT, T("Cập nhật SE Hub", "Update SE Hub"), w, AL_CENTER);
    rrect(x + 32, y + 88, w - 64, 14, 7, C_FIELD);
    rrect(x + 32, y + 88, (w - 64) * dl_percent() / 100, 14, 7, C_GOLD);
    char p[48], am[48];
    snprintf(p, sizeof p, "%s %d%%", T("Đang tải", "Downloading"), dl_percent());
    dl_amount(am, sizeof am);
    textc(x + 32, y + 124, FW_SEMI, 15, C_TEXT, p, (w - 64) / 2, AL_LEFT);
    textc(x + w / 2, y + 124, FW_SEMI, 15, C_TEXT2, am, (w - 64) / 2, AL_RIGHT);
    cb[0] = (SDL_Rect){x + 152, y + 158, 216, 48};
    btn(cb[0], T("Hủy tải", "Cancel download"), 2, dialog == DLG_HUBDL, 16);
}

// ------------------------------------------------------------------ dialog flow
static void open_detail(int i) {
    detail = i;
    shot_idx = 0;
    thumb_first = 0;
    dialog = DLG_DETAIL;
}
static void close_detail(void) {
    const CatApp *a = &CAT->apps[detail];
    for (int l = 0; l < 2; l++)  // free big screenshot textures (cached files stay on SD)
        for (int k = 0; k < a->nshots[l]; k++) img_drop(a->shots[l][k]);
    dialog = DLG_NONE;
}
static void open_cancel(int parent) {
    cancel_parent = parent;
    dialog = DLG_CANCEL;
    dlg_focus = 0;  // "Keep downloading" first
}
static void start_app_download(int i) {
    CatApp *a = &CAT->apps[i];
    dl_start(a->id, a->nro, a->sig, a->path, a->size, false);
}

static void on_download_finished(void) {
    int st = DL.state, err = DL.err;
    bool self = DL.self;
    char id[24];
    snprintf(id, sizeof id, "%s", DL.id);
    dl_reset();
    if (dialog == DLG_CANCEL) dialog = cancel_parent;
    const char *emsg = err == DLE_SIG ? T("Không tải được chữ ký", "Could not download the signature")
                     : err == DLE_NRO ? T("Tải không thành công", "Download failed")
                     : err == DLE_BADSIG ? T("Chữ ký không hợp lệ, chưa ghi gì vào thẻ nhớ", "Invalid signature, nothing was written")
                     : T("Không ghi được vào thẻ nhớ", "Could not write to the SD card");
    if (self) {
        if (st == DL_OK) { dialog = DLG_HUBDONE; dlg_focus = 0; }
        else {
            if (dialog == DLG_HUBDL) dialog = DLG_NONE;
            if (st == DL_FAIL) say(emsg);
        }
        return;
    }
    if (st == DL_OK) {
        scan_local();
        rebuild_vis();
        char m[128] = "";
        if (CAT)
            for (int i = 0; i < CAT->napps; i++)
                if (!strcmp(CAT->apps[i].id, id))
                    snprintf(m, sizeof m, T("Đã cài %s %s", "Installed %s %s"), CAT->apps[i].name, LOC[i].inst[0] ? LOC[i].inst : CAT->apps[i].version);
        say(m);
    } else if (st == DL_FAIL) say(emsg);
}

static void accept_catalog(void) {
    bool online;
    char date[16];
    Catalog *c = cat_take(&online, date, sizeof date);
    cat_loading = false;
    if (!c) {  // nothing new and nothing saved: keep showing the list we already have (if any)
        if (CAT) { cat_online = false; say(off_reason()); }
        return;
    }
    // keep the open detail on the same app id
    char keep_id[24] = "";
    if (dialog != DLG_NONE && CAT) snprintf(keep_id, sizeof keep_id, "%s", CAT->apps[detail].id);
    int keep_sel = (CAT && nvis) ? vis[sel] : -1;
    char sel_id[24] = "";
    if (keep_sel >= 0) snprintf(sel_id, sizeof sel_id, "%s", CAT->apps[keep_sel].id);
    free(CAT);
    CAT = c;
    cat_online = online;
    snprintf(cat_date, sizeof cat_date, "%s", date);
    img_set_source(CAT->base, online);
    img_retry_failed();
    scan_local();
    nvis = 0;
    rebuild_vis();
    for (int k = 0; k < nvis; k++) if (sel_id[0] && !strcmp(CAT->apps[vis[k]].id, sel_id)) sel = k;
    scroll_row = sel / 4 > 1 ? sel / 4 - 1 : 0;
    if (dialog != DLG_NONE) {
        int found = -1;
        for (int i = 0; i < CAT->napps; i++) if (!strcmp(CAT->apps[i].id, keep_id)) found = i;
        if (found >= 0) detail = found;
        else if (dialog == DLG_DETAIL) dialog = DLG_NONE;
    }
    if (filter == 2 && !ns_known) filter = 0;
}

static void refresh(void) {
    if (cat_job_state == CJ_BUSY || DL.state == DL_RUN) return;
    cat_loading = true;
    cat_fetch_async();
}

static void ensure_visible(void) {
    int row = sel / 4;
    if (row < scroll_row) scroll_row = row;
    if (row > scroll_row + 1) scroll_row = row - 1;
}

static void handle_input(void) {
    // --- confirm dialogs (two buttons, left/right)
    if (dialog == DLG_CANCEL || dialog == DLG_HUBUPD || dialog == DLG_HUBDONE) {
        if (IN.dir == DIR_LEFT) dlg_focus = 0;
        if (IN.dir == DIR_RIGHT) dlg_focus = 1;
        int pick = -1;
        if (PRESSED(HidNpadButton_A)) pick = dlg_focus;
        if (tapped(cb[0])) pick = 0;
        if (tapped(cb[1])) pick = 1;
        if (PRESSED(HidNpadButton_B)) pick = 1 + (dialog == DLG_CANCEL ? -1 : 0);  // B = keep downloading / later
        if (pick < 0) return;
        if (dialog == DLG_CANCEL) {
            if (pick == 1) { DL.cancel = 1; dlog("download cancelled by user"); }
            dialog = cancel_parent;
            if (pick == 1 && cancel_parent == DLG_HUBDL) dialog = DLG_NONE;
        } else if (dialog == DLG_HUBUPD) {
            if (pick == 0) {
                snprintf(hub_new_ver, sizeof hub_new_ver, "%s", CAT->hub_version);
                dl_start("", CAT->hub_nro, CAT->hub_sig, self_path, CAT->hub_size, true);
                dialog = DLG_HUBDL;
            } else dialog = DLG_NONE;
        } else {  // DLG_HUBDONE
            if (pick == 0) { restart_app = true; quit_app = true; }
            dialog = DLG_NONE;
        }
        return;
    }
    if (dialog == DLG_HUBDL) {
        if (PRESSED(HidNpadButton_A | HidNpadButton_B) || tapped(cb[0])) open_cancel(DLG_HUBDL);
        return;
    }
    if (dialog == DLG_DETAIL) {
        CatApp *a = &CAT->apps[detail];
        const char (*shots)[128];
        int ns = cat_shots(a, LANG, &shots);
        if (ns > 1) {
            if ((IN.dir == DIR_LEFT || PRESSED(HidNpadButton_L)) && shot_idx > 0) shot_idx--;
            else if ((IN.dir == DIR_RIGHT || PRESSED(HidNpadButton_R)) && shot_idx < ns - 1) shot_idx++;
            for (int k = 0; k < 4; k++) if (thumb_rect[k].w && tapped(thumb_rect[k])) shot_idx = thumb_first + k;
        }
        bool busy = downloading_app(detail);
        if (PRESSED(HidNpadButton_A) || tapped(detail_btn)) {
            if (busy) open_cancel(DLG_DETAIL);
            else if (action_enabled(detail)) start_app_download(detail);
            else close_detail();
        } else if (PRESSED(HidNpadButton_B)) {
            if (busy) open_cancel(DLG_DETAIL);
            else close_detail();
        }
        return;
    }
    // --- main screen
    if (PRESSED(HidNpadButton_B | HidNpadButton_Plus)) { quit_app = true; return; }
    if (PRESSED(HidNpadButton_Minus)) { LANG = !LANG; lang_save(); }
    if (PRESSED(HidNpadButton_Y)) refresh();
    if ((PRESSED(HidNpadButton_ZL) || (hub_pill_rect.w && tapped(hub_pill_rect))) && hub_update_available() && DL.state != DL_RUN) {
        dialog = DLG_HUBUPD;
        dlg_focus = 0;
        return;
    }
    int nf = ns_known ? 3 : 2;
    int nfilter = filter;
    if (PRESSED(HidNpadButton_R)) nfilter = (filter + 1) % nf;
    if (PRESSED(HidNpadButton_L)) nfilter = (filter + nf - 1) % nf;
    for (int i = 0; i < 3; i++) if (chip_rect[i].w && tapped(chip_rect[i])) nfilter = i;
    if (nfilter != filter) { filter = nfilter; rebuild_vis(); }
    if (!nvis) return;
    int c = sel % 4;
    switch (IN.dir) {
        case DIR_LEFT: if (c > 0) sel--; break;
        case DIR_RIGHT: if (c < 3 && sel + 1 < nvis) sel++; break;
        case DIR_UP: if (sel >= 4) sel -= 4; break;
        case DIR_DOWN:
            if (sel + 4 < nvis) sel += 4;
            else if (sel / 4 < (nvis - 1) / 4) sel = nvis - 1;  // partial last row
            break;
    }
    ensure_visible();
    if (PRESSED(HidNpadButton_A)) { open_detail(vis[sel]); return; }
    for (int k = scroll_row * 4; k < nvis && k < (scroll_row + 2) * 4; k++)
        if (tapped(card_rect(k))) { sel = k; open_detail(vis[k]); return; }
}

static void draw_footer(void) {
    fill(0, FOOT_Y, W, H - FOOT_Y, C_BAR);
    fill(0, FOOT_Y, W, 1, C_LINE);
    int x = 24;
    if (dialog == DLG_NONE) {
        x += hint(x, "A", T("Chi tiết", "Details"));
        x += hint(x, "Y", T("Làm mới", "Refresh"));
        x += hint(x, "L/R", T("Bộ lọc", "Filter"));
        x += hint(x, "B", T("Thoát", "Exit"));
        // language switch, right side
        const char *other = LANG ? "Tiếng Việt" : "English";
        int w = 28 + 8 + text_w(FW_REG, 15, other);
        hint(W - 24 - w, "−", other);
    } else if (dialog == DLG_DETAIL) {
        const char (*shots)[128];
        int ns = cat_shots(&CAT->apps[detail], LANG, &shots);
        if (downloading_app(detail)) {
            if (ns > 1) x += hint(x, "L/R", T("Ảnh", "Screenshots"));
            x += hint(x, "B", T("Hủy tải", "Cancel download"));
        } else {
            char lab[64];
            if (action_enabled(detail)) {
                action_label(detail, lab, sizeof lab);
                if (app_action(detail) == ACT_UPDATE) snprintf(lab, sizeof lab, "%s", T("Cập nhật", "Update"));
            } else snprintf(lab, sizeof lab, "%s", T("Đóng", "Close"));
            x += hint(x, "A", lab);
            if (ns > 1) x += hint(x, "L/R", T("Ảnh", "Screenshots"));
            x += hint(x, "B", T("Đóng", "Close"));
        }
    } else if (dialog == DLG_CANCEL) {
        x += hint(x, "A", T("Chọn", "Select"));
        x += hint(x, "B", T("Tiếp tục", "Keep downloading"));
    } else if (dialog == DLG_HUBUPD || dialog == DLG_HUBDONE) {
        x += hint(x, "A", T("Chọn", "Select"));
        x += hint(x, "B", T("Để sau", "Later"));
    } else if (dialog == DLG_HUBDL) {
        x += hint(x, "B", T("Hủy tải", "Cancel download"));
    }
}

static void draw_dialogs(void) {
    int base = dialog == DLG_CANCEL ? cancel_parent : dialog;
    if (base == DLG_DETAIL) { dim_screen(); draw_detail(); }
    else if (base == DLG_HUBUPD) {
        dim_screen();
        char body[128];
        snprintf(body, sizeof body, T("Đã có SE Hub %s. Bản đang dùng: %s", "SE Hub %s is available. Current version: %s"), CAT->hub_version, APP_VERSION);
        draw_confirm(T("Cập nhật SE Hub", "Update SE Hub"), body, T("Cập nhật", "Update"), 0, T("Để sau", "Later"), 2);
    } else if (base == DLG_HUBDL) { dim_screen(); draw_hub_progress(); }
    else if (base == DLG_HUBDONE) {
        dim_screen();
        char title[64];
        snprintf(title, sizeof title, T("Đã tải SE Hub %s", "SE Hub %s downloaded"), hub_new_ver);
        draw_confirm(title, T("Mở lại SE Hub để dùng bản mới", "Restart SE Hub to use the new version"), T("Mở lại", "Restart"), 0, T("Để sau", "Later"), 2);
    }
    if (dialog == DLG_CANCEL) {
        dim_screen();
        char title[96], body[96], am[48];
        if (cancel_parent == DLG_HUBDL) snprintf(title, sizeof title, "%s", T("Hủy tải SE Hub?", "Cancel SE Hub download?"));
        else snprintf(title, sizeof title, T("Hủy tải %s?", "Cancel %s download?"), CAT->apps[detail].name);
        dl_amount(am, sizeof am);
        snprintf(body, sizeof body, T("Đã tải %d%% · %s", "Downloaded %d%% · %s"), dl_percent(), am);
        draw_confirm(title, body, T("Tiếp tục", "Keep downloading"), 0, T("Hủy tải", "Cancel download"), 2);
    }
}

// ------------------------------------------------------------------ main
int main(int argc, char **argv) {
    if (argc > 0 && argv[0] && !strncmp(argv[0], "sdmc:/", 6) && strstr(argv[0], ".nro")) snprintf(self_path, sizeof self_path, "%s", argv[0]);
    mkdir("sdmc:/switch", 0777);
    mkdir(APP_DIR, 0777);
    snprintf(dlog_path, sizeof dlog_path, "%s/log.txt", APP_DIR);
    log_trim(dlog_path, 128 * 1024, 32 * 1024);
    {  // leftovers of an interrupted self-update
        char p[300];
        snprintf(p, sizeof p, "%s.new", self_path); remove(p);
        snprintf(p, sizeof p, "%s.old", self_path); remove(p);
    }
    dlog("start SE Hub %s (%s)", APP_VERSION, self_path);
    romfsInit();
    bool net_ok = R_SUCCEEDED(socketInitializeDefault());
    padConfigureInput(8, HidNpadStyleSet_NpadStandard);
    padInitializeAny(&pad);
    hidInitializeTouchScreen();
    SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER);
    SDL_Window *win = SDL_CreateWindow(APP_NAME, 0, 0, W, H, 0);
    SDL_Renderer *ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    ui_init(ren);
    lang_load();
    net_global_init();
    jobs_init();
    load_owned();
    cat_loading = true;
    cat_fetch_async();  // falls back to the saved copy when offline
    if (!net_ok) dlog("socketInitializeDefault failed");

    while (appletMainLoop() && !quit_app) {
        read_input();
        if (cat_job_state == CJ_DONE) accept_catalog();
        if (DL.state == DL_OK || DL.state == DL_FAIL || DL.state == DL_CANCELLED) on_download_finished();
        handle_input();
        ui_frame_begin();
        SDL_SetRenderDrawColor(ren, C_BG.r, C_BG.g, C_BG.b, 255);
        SDL_RenderClear(ren);
        draw_header();
        if (CAT) draw_filters();
        draw_grid();
        draw_dialogs();
        draw_footer();
        if (toast[0] && SDL_GetTicks() < toast_until) {
            int tw = text_w(FW_SEMI, 16, toast) + 48;
            if (tw > W - 80) tw = W - 80;
            rrect((W - tw) / 2, FOOT_Y - 70, tw, 48, 24, C_TEXT);
            textc((W - tw) / 2 + 24, FOOT_Y - 46, FW_SEMI, 16, C_BG, toast, tw - 48, AL_CENTER);
        }
        ui_frame_end();
        SDL_RenderPresent(ren);
    }
    dlog("exit (%s)", quit_app ? "by user" : "by HOME/system");
    jobs_quit();
    net_global_quit();
    free(CAT);
    free(owned);
    ui_quit();
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    if (net_ok) socketExit();
    romfsExit();
    bool swapped = dl_apply_self(self_path);
    if (swapped) dlog("self-update applied");
    if (restart_app && swapped) envSetNextLoad(self_path, self_path);
    return 0;
}
