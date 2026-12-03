// Giao diện immediate-mode trên SDL2: chữ (cache), icon, nút, focus bằng D-pad và chạm.
#pragma once
#include <SDL2/SDL.h>
#include <SDL2/SDL_ttf.h>
#include <stdbool.h>

typedef struct { Uint8 r, g, b, a; } Col;
#define C_BG ((Col){0x14, 0x17, 0x1c, 255})
#define C_BAR ((Col){0x0f, 0x12, 0x16, 255})
#define C_SIDE ((Col){0x10, 0x13, 0x17, 255})
#define C_CARD ((Col){0x1b, 0x20, 0x27, 255})
#define C_CARD2 ((Col){0x23, 0x29, 0x32, 255})
#define C_FIELD ((Col){0x2a, 0x30, 0x39, 255})
#define C_LINE ((Col){0x26, 0x2c, 0x35, 255})
#define C_TEXT ((Col){0xee, 0xf0, 0xf2, 255})
#define C_TEXT2 ((Col){0xc9, 0xd0, 0xd9, 255})
#define C_MUTED ((Col){0xa3, 0xac, 0xb8, 255})
#define C_DIM ((Col){0x7d, 0x87, 0x94, 255})
#define C_GOLD ((Col){0xe2, 0xb6, 0x5a, 255})
#define C_GOLDBG ((Col){0x2b, 0x26, 0x18, 255})
#define C_DARKTXT ((Col){0x1a, 0x14, 0x08, 255})
#define C_GREEN ((Col){0x7c, 0xc4, 0x6a, 255})
#define C_GREENTXT ((Col){0xa8, 0xe3, 0x9a, 255})
#define C_RED ((Col){0xff, 0x9a, 0x8f, 255})
#define C_SEL ((Col){0x2b, 0x2f, 0x26, 255})

enum { FW_REG, FW_SEMI, FW_BOLD };
enum { DIR_NONE, DIR_UP, DIR_DOWN, DIR_LEFT, DIR_RIGHT };
enum { AL_LEFT, AL_CENTER, AL_RIGHT };

typedef struct {
    // input của frame hiện tại (main.c điền)
    Uint64 down, held;
    int dir;            // hướng D-pad/cần mới bấm (kèm lặp khi giữ)
    bool tap;           // vừa nhấc tay
    int tx, ty;         // vị trí chạm/nhấc tay
    bool touching;
    int drag_dy;        // kéo dọc frame này
} Input;

extern SDL_Renderer *R;
extern Input IN;
extern int ui_focus;      // id đang focus
extern int ui_layer;      // lớp đang vẽ (0 = màn chính, 1 = hộp thoại)
extern int ui_top_layer;  // lớp đang nhận input
extern int LANG;          // 0 tiếng Việt, 1 English
#define T(vi, en) (LANG ? (en) : (vi))

bool ui_init(SDL_Renderer *r);
void ui_quit(void);
void ui_frame_begin(void);
void ui_frame_end(void);

void fill(int x, int y, int w, int h, Col c);
void rrect(int x, int y, int w, int h, int rad, Col c);
void rrect_line(int x, int y, int w, int h, int rad, int t, Col c);
void circle(int cx, int cy, int rad, Col c);

TTF_Font *font(int weight, int size);
int text_w(int weight, int size, const char *s);
// vẽ chữ trong hộp rộng maxw (cắt "…" nếu dài), trả về độ rộng đã vẽ
int text(int x, int y, int weight, int size, Col c, const char *s, int maxw, int align);
// chữ nhiều dòng, trả về chiều cao
int text_wrap(int x, int y, int weight, int size, Col c, const char *s, int maxw, int line_h);

SDL_Texture *tex_load(const char *path);  // cache theo đường dẫn
SDL_Texture *tex_find(const char *key, bool *hit);  // tra cache (ảnh tự giải mã, vd JPEG nằm trong file save)
void tex_put(const char *key, SDL_Texture *t);      // thêm vào cache (cache giữ và tự hủy texture)
void icon_file(const char *name, int x, int y, int size);  // romfs:/icons/<name>.png
// ảnh bo góc (phủ góc bằng màu nền bg), alpha 0..255
void img_round(SDL_Texture *t, int x, int y, int w, int h, int rad, Col bg, Uint8 alpha);

// focus + kích hoạt
bool ui_item(int id, SDL_Rect r);       // đăng ký; true nếu được kích hoạt (A hoặc chạm)
bool ui_focused(int id);
void ui_set_focus(int id);
void ui_set_fallback(int id);
void ui_set_tab_groups(const int (*g)[2], int n);  // nhóm tab nằm ngang (lên/xuống không đi trong nhóm)
bool ui_consume_dir(int dir);           // lấy hướng chưa dùng (cho list cuộn)

// nút có sẵn kiểu
bool button(int id, int x, int y, int w, int h, const char *label, int style);  // 0 vàng, 1 viền, 2 đỏ, 3 xám
void focus_ring(SDL_Rect r, int rad);
void badge_btn(int x, int y, const char *glyph, const char *label, bool gold);

// nhật ký chẩn đoán (main.c đặt dlog_path = APP_DIR "/log.txt"); dòng có giờ; an toàn khi gọi từ nhiều thread
extern char dlog_path[128];
void dlog(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
