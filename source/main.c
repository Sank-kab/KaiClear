/* SPDX-License-Identifier: GPL-2.0-only */
/* KaiClear — Minimal Switch 2 Error Report (erpt) Cleaner for kaiHEN */

#include "erpt_client.h"
#include "font_aa.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <switch.h>

#define GUI_W 1280
#define GUI_H 720

#define RGBA(r, g, b, a) (((uint32_t)(a) << 24) | ((uint32_t)(b) << 16) | ((uint32_t)(g) << 8) | (uint32_t)(r))
#define RGB(r, g, b)     RGBA(r, g, b, 255)

#define COL_BG          RGB(13, 17, 27)
#define COL_BAR         RGB(18, 24, 38)
#define COL_CARD        RGB(23, 31, 48)
#define COL_CARD_HOVER  RGB(30, 44, 70)
#define COL_BORDER      RGB(42, 55, 80)
#define COL_CYAN        RGB(0, 212, 255)
#define COL_CYAN_BG     RGB(13, 50, 68)
#define COL_GREEN       RGB(52, 211, 153)
#define COL_GREEN_BG    RGB(16, 56, 42)
#define COL_AMBER       RGB(251, 191, 36)
#define COL_AMBER_BG    RGB(62, 44, 14)
#define COL_RED         RGB(248, 113, 113)
#define COL_RED_BG      RGB(72, 22, 30)
#define COL_CORAL       RGB(255, 82, 114)
#define COL_TEXT        RGB(242, 246, 254)
#define COL_MUTED       RGB(148, 164, 190)
#define COL_DIM         RGB(98, 114, 140)

typedef enum {
    TAB_ALL = 0,
    TAB_CRASHES = 1,
    TAB_SYSTEM = 2
} FilterTab;

typedef enum {
    CONFIRM_NONE = 0,
    CONFIRM_ONE = 1,
    CONFIRM_TAB = 2
} ConfirmKind;

typedef enum {
    TOAST_INFO = 0,
    TOAST_OK = 1,
    TOAST_WARN = 2,
    TOAST_ERR = 3
} ToastKind;

static Framebuffer g_fb;
static bool g_fb_ready = false;
static KaiErptState g_erpt;

static inline void put_px(uint32_t* fb, uint32_t sp, int x, int y, uint32_t col) {
    if ((unsigned)x < GUI_W && (unsigned)y < GUI_H) fb[y * sp + x] = col;
}

static inline void blend_px(uint32_t* fb, uint32_t sp, int x, int y, uint32_t col, uint8_t a) {
    if ((unsigned)x >= GUI_W || (unsigned)y >= GUI_H || a == 0) return;
    if (a == 255) { fb[y * sp + x] = col; return; }
    uint32_t dst = fb[y * sp + x];
    uint32_t sr = col & 0xFFu, sg = (col >> 8) & 0xFFu, sb = (col >> 16) & 0xFFu;
    uint32_t dr = dst & 0xFFu, dg = (dst >> 8) & 0xFFu, db = (dst >> 16) & 0xFFu;
    uint32_t ia = 255u - a;
    fb[y * sp + x] = RGB((sr * a + dr * ia) / 255u, (sg * a + dg * ia) / 255u, (sb * a + db * ia) / 255u);
}

static void fill_rect(uint32_t* fb, uint32_t sp, int x, int y, int w, int h, uint32_t col) {
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > GUI_W) w = GUI_W - x;
    if (y + h > GUI_H) h = GUI_H - y;
    if (w <= 0 || h <= 0) return;
    for (int j = y; j < y + h; j++) {
        uint32_t* row = fb + j * sp + x;
        for (int i = 0; i < w; i++) row[i] = col;
    }
}

static void fill_rect_alpha(uint32_t* fb, uint32_t sp, int x, int y, int w, int h, uint32_t col, uint8_t a) {
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > GUI_W) w = GUI_W - x;
    if (y + h > GUI_H) h = GUI_H - y;
    if (w <= 0 || h <= 0) return;
    for (int j = y; j < y + h; j++)
        for (int i = x; i < x + w; i++) blend_px(fb, sp, i, j, col, a);
}

static void fill_rounded_rect(uint32_t* fb, uint32_t sp, int x, int y, int w, int h, int r, uint32_t col) {
    if (r <= 0) { fill_rect(fb, sp, x, y, w, h, col); return; }
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    fill_rect(fb, sp, x + r, y, w - 2 * r, h, col);
    fill_rect(fb, sp, x, y + r, r, h - 2 * r, col);
    fill_rect(fb, sp, x + w - r, y + r, r, h - 2 * r, col);
    int r2 = r * r;
    for (int dy = 0; dy < r; dy++) {
        for (int dx = 0; dx < r; dx++) {
            int d2 = (r - 1 - dx) * (r - 1 - dx) + (r - 1 - dy) * (r - 1 - dy);
            if (d2 <= r2) {
                put_px(fb, sp, x + dx,         y + dy,         col);
                put_px(fb, sp, x + w - 1 - dx, y + dy,         col);
                put_px(fb, sp, x + dx,         y + h - 1 - dy, col);
                put_px(fb, sp, x + w - 1 - dx, y + h - 1 - dy, col);
            }
        }
    }
}

static void draw_box(uint32_t* fb, uint32_t sp, int x, int y, int w, int h, int r,
                     int border_px, uint32_t border_col, uint32_t fill_col) {
    if (border_px > 0) {
        fill_rounded_rect(fb, sp, x, y, w, h, r, border_col);
        fill_rounded_rect(fb, sp, x + border_px, y + border_px,
                          w - 2 * border_px, h - 2 * border_px,
                          r > border_px ? r - border_px : 0, fill_col);
    } else {
        fill_rounded_rect(fb, sp, x, y, w, h, r, fill_col);
    }
}

static int text_width(const VesperFont* f, const char* s) {
    int w = 0;
    for (const char* p = s; p && *p; p++) {
        unsigned char uc = (unsigned char)*p;
        if (uc < 32 || uc > 126) uc = '?';
        w += f->glyphs[uc - 32].adv;
    }
    return w;
}

static void draw_text(uint32_t* fb, uint32_t sp, const VesperFont* f,
                      int x, int y, const char* s, uint32_t col) {
    int cx = x;
    for (const char* p = s; p && *p; p++) {
        unsigned char uc = (unsigned char)*p;
        if (uc < 32 || uc > 126) uc = '?';
        const VesperGlyph* g = &f->glyphs[uc - 32];
        if (g->w && g->h) {
            const uint8_t* a = f->alpha + g->off;
            int gx = cx + g->xoff;
            int gy = y + g->yoff;
            for (int r = 0; r < g->h; r++)
                for (int c = 0; c < g->w; c++) {
                    uint8_t av = a[r * g->w + c];
                    if (av) blend_px(fb, sp, gx + c, gy + r, col, av);
                }
        }
        cx += g->adv;
    }
}

static void draw_text_trunc(uint32_t* fb, uint32_t sp, const VesperFont* f,
                            int x, int y, const char* s, uint32_t col, int max_px) {
    if (!s) return;
    if (text_width(f, s) <= max_px) { draw_text(fb, sp, f, x, y, s, col); return; }
    int limit = max_px - text_width(f, "...");
    if (limit <= 0) return;
    char buf[192];
    int w = 0, n = 0;
    for (const char* p = s; *p && n < (int)sizeof(buf) - 5; p++) {
        unsigned char uc = (unsigned char)*p;
        if (uc < 32 || uc > 126) uc = '?';
        int adv = f->glyphs[uc - 32].adv;
        if (w + adv > limit) break;
        buf[n++] = *p;
        w += adv;
    }
    memcpy(buf + n, "...", 4);
    draw_text(fb, sp, f, x, y, buf, col);
}

static int draw_pill(uint32_t* fb, uint32_t sp, const VesperFont* f, int x, int y,
                     const char* label, uint32_t bg, uint32_t border, uint32_t fg) {
    int pad_x = 12;
    int h = f->line_h + 6;
    int w = text_width(f, label) + pad_x * 2;
    draw_box(fb, sp, x, y, w, h, h / 2, border ? 1 : 0, border, bg);
    draw_text(fb, sp, f, x + pad_x, y + 3, label, fg);
    return w;
}

static int draw_hint(uint32_t* fb, uint32_t sp, int x, int y, const char* key,
                     uint32_t key_bg, uint32_t key_fg, const char* label, uint32_t lbl_col) {
    int kw = text_width(&FONT_SM, key) + 16;
    if (kw < 30) kw = 30;
    fill_rounded_rect(fb, sp, x, y, kw, 28, 14, key_bg);
    draw_text(fb, sp, &FONT_SM, x + (kw - text_width(&FONT_SM, key)) / 2, y + 2, key, key_fg);
    draw_text(fb, sp, &FONT_SM, x + kw + 8, y + 2, label, lbl_col);
    return kw + 8 + text_width(&FONT_SM, label) + 26;
}

static bool gui_init(void) {
    NWindow* win = nwindowGetDefault();
    if (!win) return false;
    if (R_FAILED(framebufferCreate(&g_fb, win, GUI_W, GUI_H, PIXEL_FORMAT_RGBA_8888, 2))) return false;
    if (R_FAILED(framebufferMakeLinear(&g_fb))) { framebufferClose(&g_fb); return false; }
    g_fb_ready = true;
    return true;
}

static void gui_exit(void) {
    if (g_fb_ready) { framebufferClose(&g_fb); g_fb_ready = false; }
}

static int build_visible(const KaiErptState* st, FilterTab tab, int* out) {
    int n = 0;
    for (u32 i = 0; i < st->count; i++) {
        const KaiErptEntry* e = &st->items[i];
        if (tab == TAB_CRASHES && !e->is_crash) continue;
        if (tab == TAB_SYSTEM  &&  e->is_crash) continue;
        out[n++] = (int)i;
    }
    return n;
}

static const char* tab_clean_label(FilterTab tab) {
    if (tab == TAB_CRASHES) return "Clean Crashes";
    if (tab == TAB_SYSTEM)  return "Clean System";
    return "Clean All";
}

static KaiBatchMode tab_batch_mode(FilterTab tab) {
    if (tab == TAB_CRASHES) return KAICLEAR_BATCH_CRASHES;
    if (tab == TAB_SYSTEM)  return KAICLEAR_BATCH_SYSTEM;
    return KAICLEAR_BATCH_ALL;
}

static void render_frame(const KaiErptState* st, const int* vis, int vis_count,
                         int sel, int scroll, FilterTab tab, bool auto_backup,
                         ConfirmKind confirm, const char* toast, ToastKind toast_kind, bool busy) {
    if (!g_fb_ready) return;
    u32 stride_bytes = 0;
    uint32_t* fb = (uint32_t*)framebufferBegin(&g_fb, &stride_bytes);
    if (!fb) return;
    uint32_t sp = stride_bytes / 4;

    const int PAD_X = 44;
    const int CONTENT_W = GUI_W - PAD_X * 2;

    fill_rect(fb, sp, 0, 0, GUI_W, GUI_H, COL_BG);

    /* Minimal Top Header */
    fill_rect(fb, sp, 0, 0, GUI_W, 74, COL_BAR);
    fill_rect(fb, sp, 0, 74, GUI_W, 1, COL_BORDER);

    draw_text(fb, sp, &FONT_LG, PAD_X, 16, "KaiClear", COL_TEXT);
    draw_text(fb, sp, &FONT_SM, PAD_X + 168, 28, KAICLEAR_VERSION_STR, COL_DIM);

    /* Right side of header: Backup toggle pill + simple stored counter */
    char cnt_str[48];
    snprintf(cnt_str, sizeof(cnt_str), "%u / %d stored", st->count, KAICLEAR_MAX_REPORTS);
    int cnt_w = text_width(&FONT_SM, cnt_str);
    draw_text(fb, sp, &FONT_SM, GUI_W - PAD_X - cnt_w, 25, cnt_str, COL_MUTED);

    const char* bk_lbl = auto_backup ? "SD Backup: ON [L]" : "SD Backup: OFF [L]";
    int bk_w = text_width(&FONT_SM, bk_lbl) + 24;
    draw_pill(fb, sp, &FONT_SM, GUI_W - PAD_X - cnt_w - bk_w - 22, 22, bk_lbl,
              auto_backup ? COL_GREEN_BG : COL_AMBER_BG,
              auto_backup ? COL_GREEN : COL_AMBER,
              auto_backup ? COL_GREEN : COL_AMBER);

    /* Filter Tabs Row */
    char t_all[32], t_crash[32], t_sys[32];
    snprintf(t_all,   sizeof(t_all),   "All (%u)",     st->count);
    snprintf(t_crash, sizeof(t_crash), "Crashes (%u)", st->crash_count);
    snprintf(t_sys,   sizeof(t_sys),   "System (%u)",  st->sys_count);

    int tx = PAD_X;
    const int ty = 92;
    tx += draw_pill(fb, sp, &FONT_SM, tx, ty, t_all,
                    tab == TAB_ALL ? COL_CYAN_BG : COL_CARD,
                    tab == TAB_ALL ? COL_CYAN : COL_BORDER,
                    tab == TAB_ALL ? COL_CYAN : COL_MUTED) + 12;
    tx += draw_pill(fb, sp, &FONT_SM, tx, ty, t_crash,
                    tab == TAB_CRASHES ? COL_RED_BG : COL_CARD,
                    tab == TAB_CRASHES ? COL_RED : COL_BORDER,
                    tab == TAB_CRASHES ? COL_RED : COL_MUTED) + 12;
    tx += draw_pill(fb, sp, &FONT_SM, tx, ty, t_sys,
                    tab == TAB_SYSTEM ? COL_AMBER_BG : COL_CARD,
                    tab == TAB_SYSTEM ? COL_AMBER : COL_BORDER,
                    tab == TAB_SYSTEM ? COL_AMBER : COL_MUTED);

    /* Right hint on tab row */
    const char* tab_hint = "Use Left / Right to switch tab";
    draw_text(fb, sp, &FONT_SM, GUI_W - PAD_X - text_width(&FONT_SM, tab_hint), ty + 3, tab_hint, COL_DIM);

    /* Main Content Area */
    const int LIST_Y = 142;
    if (!st->connected) {
        draw_box(fb, sp, PAD_X, LIST_Y + 40, CONTENT_W, 140, 14, 2, COL_RED, COL_RED_BG);
        draw_text(fb, sp, &FONT_MD, PAD_X + 28, LIST_Y + 66, "Cannot connect to erpt:r", COL_RED);
        draw_text_trunc(fb, sp, &FONT_SM, PAD_X + 28, LIST_Y + 110,
                        st->error_msg[0] ? st->error_msg : "Launch KaiClear from hbmenu under kaiHEN.",
                        COL_TEXT, CONTENT_W - 56);
    } else if (vis_count == 0) {
        draw_box(fb, sp, PAD_X, LIST_Y + 40, CONTENT_W, 130, 14, 1, COL_GREEN, COL_GREEN_BG);
        draw_text(fb, sp, &FONT_MD, PAD_X + 28, LIST_Y + 64, "All clean!", COL_GREEN);
        draw_text(fb, sp, &FONT_SM, PAD_X + 28, LIST_Y + 106,
                  tab == TAB_ALL ? "There are no error reports in NAND."
                                 : "No reports in this category.",
                  COL_TEXT);
    } else {
        const int ROW_H = 56;
        const int ROW_GAP = 7;
        const int MAX_VIS = 7;

        for (int r = 0; r < MAX_VIS; r++) {
            int vi = scroll + r;
            if (vi >= vis_count) break;
            const KaiErptEntry* e = &st->items[vis[vi]];
            bool is_sel = (vi == sel);
            int y = LIST_Y + r * (ROW_H + ROW_GAP);

            draw_box(fb, sp, PAD_X, y, CONTENT_W, ROW_H, 10,
                     is_sel ? 2 : 1,
                     is_sel ? COL_CYAN : COL_BORDER,
                     is_sel ? COL_CARD_HOVER : COL_CARD);

            /* Type pill */
            if (e->is_crash) {
                draw_pill(fb, sp, &FONT_SM, PAD_X + 14, y + 13, "CRASH", COL_RED_BG, COL_RED, COL_RED);
            } else {
                draw_pill(fb, sp, &FONT_SM, PAD_X + 14, y + 13, "SYS", COL_AMBER_BG, COL_AMBER, COL_AMBER);
            }

            /* Error code */
            draw_text(fb, sp, &FONT_MD, PAD_X + 120, y + 12, e->error_code,
                      e->is_crash ? COL_RED : COL_TEXT);

            /* App / Thread / Program ID */
            char info[128];
            if (e->app_title[0]) {
                snprintf(info, sizeof(info), "%s", e->app_title);
            } else if (e->thread_name[0]) {
                snprintf(info, sizeof(info), "%s", e->thread_name);
            } else if (e->program_id[0]) {
                snprintf(info, sizeof(info), "%s", e->program_id);
            } else {
                snprintf(info, sizeof(info), "ID %s...", e->uuid_short);
            }
            draw_text_trunc(fb, sp, &FONT_SM, PAD_X + 296, y + 16, info, COL_MUTED, 430);

            /* Date */
            draw_text(fb, sp, &FONT_SM, PAD_X + 748, y + 16, e->date_str, COL_MUTED);

            /* Size + attachments */
            char sz[36];
            if (e->att_count > 0)
                snprintf(sz, sizeof(sz), "%lld KB (%u att)", (long long)((e->report_size + 1023) / 1024), e->att_count);
            else
                snprintf(sz, sizeof(sz), "%lld KB", (long long)((e->report_size + 1023) / 1024));
            draw_text(fb, sp, &FONT_SM, PAD_X + 946, y + 16, sz, COL_DIM);

            /* Sent / Unsent */
            bool sent = (e->flags & 1u) != 0;
            draw_text(fb, sp, &FONT_SM, PAD_X + CONTENT_W - 88, y + 16,
                      sent ? "SENT" : "UNSENT",
                      sent ? COL_GREEN : COL_CYAN);
        }

        /* Minimal scroll indicator */
        if (vis_count > MAX_VIS) {
            int bar_h = MAX_VIS * (ROW_H + ROW_GAP) - ROW_GAP;
            int thumb_h = (bar_h * MAX_VIS) / vis_count;
            if (thumb_h < 30) thumb_h = 30;
            int max_sc = vis_count - MAX_VIS;
            int thumb_y = LIST_Y + ((bar_h - thumb_h) * scroll) / (max_sc > 0 ? max_sc : 1);
            fill_rounded_rect(fb, sp, PAD_X + CONTENT_W + 10, LIST_Y, 6, bar_h, 3, COL_CARD);
            fill_rounded_rect(fb, sp, PAD_X + CONTENT_W + 10, thumb_y, 6, thumb_h, 3, COL_CYAN);
        }
    }

    /* Subtle Status Line */
    uint32_t t_col = COL_MUTED;
    if (busy)                          t_col = COL_CYAN;
    else if (toast_kind == TOAST_OK)   t_col = COL_GREEN;
    else if (toast_kind == TOAST_WARN) t_col = COL_AMBER;
    else if (toast_kind == TOAST_ERR)  t_col = COL_RED;
    draw_text_trunc(fb, sp, &FONT_SM, PAD_X, 608, toast && toast[0] ? toast : "Ready.", t_col, CONTENT_W);

    /* Minimal Bottom Action Bar */
    fill_rect(fb, sp, 0, 656, GUI_W, 1, COL_BORDER);
    fill_rect(fb, sp, 0, 657, GUI_W, 63, COL_BAR);

    int bx = PAD_X;
    const int by = 674;
    bx += draw_hint(fb, sp, bx, by, "A", COL_CYAN, COL_BG, "Delete", COL_TEXT);
    bx += draw_hint(fb, sp, bx, by, "X", COL_CORAL, COL_BG, tab_clean_label(tab), COL_TEXT);
    bx += draw_hint(fb, sp, bx, by, "L", COL_CARD, COL_GREEN, "Backup", COL_MUTED);
    bx += draw_hint(fb, sp, bx, by, "Y", COL_CARD, COL_TEXT, "Refresh", COL_MUTED);
    draw_hint(fb, sp, GUI_W - PAD_X - 96, by, "+", COL_CARD, COL_TEXT, "Exit", COL_TEXT);

    /* Clean Confirmation Modal */
    if (confirm != CONFIRM_NONE) {
        fill_rect_alpha(fb, sp, 0, 0, GUI_W, GUI_H, RGB(5, 8, 15), 190);
        int mw = 600, mh = 230;
        int mx = (GUI_W - mw) / 2, my = (GUI_H - mh) / 2;
        draw_box(fb, sp, mx, my, mw, mh, 16, 2, COL_CORAL, COL_CARD);

        const char* title = "Confirm Deletion";
        char line1[128] = {0};
        if (confirm == CONFIRM_ONE && sel >= 0 && sel < vis_count) {
            const KaiErptEntry* e = &st->items[vis[sel]];
            title = "Delete this report?";
            snprintf(line1, sizeof(line1), "%s  (%s)  -  %u attachment(s)",
                     e->error_code, e->date_str, e->att_count);
        } else if (confirm == CONFIRM_TAB) {
            if (tab == TAB_CRASHES) {
                title = "Clean all crash reports?";
                snprintf(line1, sizeof(line1), "%u crash report(s) will be removed.", st->crash_count);
            } else if (tab == TAB_SYSTEM) {
                title = "Clean all system reports?";
                snprintf(line1, sizeof(line1), "%u system report(s) will be removed.", st->sys_count);
            } else {
                title = "Clean all reports?";
                snprintf(line1, sizeof(line1), "All %u report(s) in NAND will be removed.", st->count);
            }
        }

        draw_text(fb, sp, &FONT_MD, mx + 28, my + 24, title, COL_TEXT);
        draw_text_trunc(fb, sp, &FONT_SM, mx + 28, my + 74, line1, COL_MUTED, mw - 56);
        draw_text(fb, sp, &FONT_SM, mx + 28, my + 108,
                  auto_backup ? "Backup ON: saved first to /kaiclear/backups/"
                              : "Backup OFF: deleted directly without backup.",
                  auto_backup ? COL_GREEN : COL_AMBER);

        int mbx = mx + 28;
        mbx += draw_hint(fb, sp, mbx, my + mh - 54, "A", COL_CORAL, COL_BG, "Confirm", COL_TEXT);
        draw_hint(fb, sp, mbx + 8, my + mh - 54, "B", COL_BAR, COL_TEXT, "Cancel", COL_MUTED);
    }

    framebufferEnd(&g_fb);
}

int main(int argc, char** argv) {
    (void)argc; (void)argv;

    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    PadState pad;
    padInitializeDefault(&pad);

    if (!gui_init()) return 0;

    char toast[192] = "Loading reports...";
    ToastKind toast_kind = TOAST_INFO;
    FilterTab tab = TAB_ALL;
    bool auto_backup = true;
    ConfirmKind confirm = CONFIRM_NONE;
    int sel = 0, scroll = 0;
    int vis[KAICLEAR_MAX_REPORTS] = {0};

    render_frame(&g_erpt, vis, 0, 0, 0, tab, auto_backup, CONFIRM_NONE, toast, TOAST_INFO, true);

    if (kaiclear_erpt_init(&g_erpt)) {
        snprintf(toast, sizeof(toast), "Loaded %u report(s): %u crash, %u system.",
                 g_erpt.count, g_erpt.crash_count, g_erpt.sys_count);
        toast_kind = g_erpt.crash_count > 0 ? TOAST_WARN : TOAST_OK;
    } else {
        snprintf(toast, sizeof(toast), "%s", g_erpt.error_msg);
        toast_kind = TOAST_ERR;
    }

    int vis_count = build_visible(&g_erpt, tab, vis);

    while (appletMainLoop()) {
        padUpdate(&pad);
        u64 kDown = padGetButtonsDown(&pad);

        if (kDown & HidNpadButton_Plus) break;

        if (confirm != CONFIRM_NONE) {
            if (kDown & HidNpadButton_B) {
                confirm = CONFIRM_NONE;
                snprintf(toast, sizeof(toast), "Cancelled.");
                toast_kind = TOAST_INFO;
            } else if (kDown & HidNpadButton_A) {
                ConfirmKind act = confirm;
                confirm = CONFIRM_NONE;
                snprintf(toast, sizeof(toast), "Cleaning...");
                render_frame(&g_erpt, vis, vis_count, sel, scroll, tab, auto_backup,
                             CONFIRM_NONE, toast, TOAST_INFO, true);

                if (act == CONFIRM_ONE && sel >= 0 && sel < vis_count) {
                    bool ok = kaiclear_erpt_delete_one(&g_erpt, &g_erpt.items[vis[sel]],
                                                       auto_backup, toast, sizeof(toast));
                    toast_kind = ok ? TOAST_OK : TOAST_ERR;
                } else if (act == CONFIRM_TAB) {
                    int fail = 0;
                    int del = kaiclear_erpt_delete_batch(&g_erpt, tab_batch_mode(tab),
                                                         auto_backup, &fail, toast, sizeof(toast));
                    toast_kind = (del > 0 && fail == 0) ? TOAST_OK : (fail > 0 ? TOAST_WARN : TOAST_INFO);
                }
                vis_count = build_visible(&g_erpt, tab, vis);
                if (sel >= vis_count) sel = vis_count > 0 ? vis_count - 1 : 0;
                if (scroll > sel) scroll = sel;
                if (scroll < 0) scroll = 0;
            }
        } else if (g_erpt.connected) {
            if ((kDown & HidNpadButton_AnyUp) && vis_count > 0) {
                sel = (sel > 0) ? sel - 1 : vis_count - 1;
            } else if ((kDown & HidNpadButton_AnyDown) && vis_count > 0) {
                sel = (sel + 1 < vis_count) ? sel + 1 : 0;
            } else if (kDown & (HidNpadButton_AnyLeft | HidNpadButton_AnyRight | HidNpadButton_R)) {
                int dir = (kDown & HidNpadButton_AnyLeft) ? 2 : 1;
                tab = (FilterTab)((tab + dir) % 3);
                vis_count = build_visible(&g_erpt, tab, vis);
                sel = 0;
                scroll = 0;
                snprintf(toast, sizeof(toast), "Showing %s (%d).",
                         tab == TAB_CRASHES ? "Crashes" : (tab == TAB_SYSTEM ? "System" : "All"),
                         vis_count);
                toast_kind = TOAST_INFO;
            } else if (kDown & HidNpadButton_L) {
                auto_backup = !auto_backup;
                snprintf(toast, sizeof(toast), "SD Backup: %s (/kaiclear/backups/).",
                         auto_backup ? "ON" : "OFF");
                toast_kind = TOAST_INFO;
            } else if (kDown & HidNpadButton_A) {
                if (sel >= 0 && sel < vis_count) confirm = CONFIRM_ONE;
            } else if (kDown & HidNpadButton_X) {
                if (vis_count > 0) confirm = CONFIRM_TAB;
                else { snprintf(toast, sizeof(toast), "Nothing to clean in this tab."); toast_kind = TOAST_OK; }
            } else if (kDown & HidNpadButton_Y) {
                snprintf(toast, sizeof(toast), "Refreshing...");
                render_frame(&g_erpt, vis, vis_count, sel, scroll, tab, auto_backup,
                             CONFIRM_NONE, toast, TOAST_INFO, true);
                if (kaiclear_erpt_refresh(&g_erpt)) {
                    vis_count = build_visible(&g_erpt, tab, vis);
                    if (sel >= vis_count) sel = vis_count > 0 ? vis_count - 1 : 0;
                    snprintf(toast, sizeof(toast), "Refreshed: %u report(s).", g_erpt.count);
                    toast_kind = TOAST_OK;
                } else {
                    snprintf(toast, sizeof(toast), "%s", g_erpt.error_msg);
                    toast_kind = TOAST_ERR;
                }
            }

            if (sel < scroll) scroll = sel;
            if (sel >= scroll + 7) scroll = sel - 6;
            if (scroll < 0) scroll = 0;
        }

        render_frame(&g_erpt, vis, vis_count, sel, scroll, tab, auto_backup,
                     confirm, toast, toast_kind, false);
    }

    kaiclear_erpt_exit();
    gui_exit();
    return 0;
}
