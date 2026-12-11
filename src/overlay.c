// Options menu (port menu): opened by pressing and releasing SELECT alone. Styled after the "Controller (1P)"
// screen of the Xbox 360 Mushihimesama Futari (black panel, thin gold frame, white text, yellow selection, button
// icons in a column on the right, Default Setting / EXIT apart at the bottom).
// The panel is drawn on the CPU into an RGBA image (only when something changes) and shown by gl.c, upright in
// YOKO and in TATE. Settings are kept in ux0:data/futari/options.txt (controls.txt up to 1.0).
// Futari: the game's own buttons only (user, stage 4): Shot (A, hold = Focused Shot), Bomb (B), Rapid Shot (C),
// Shot Change (the touch icon bit 0x80) and the port's Auto Shot on/off.
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <math.h>
#include <psp2/ctrl.h>
#include <psp2/io/fcntl.h>
#include "ds.h"
#include "font.h"
#include <psp2/rtc.h>
#include <time.h>

// Panel size: the Options menu is 440 x 400; the Highscores screen 900 x 516 (gl.c scales it down in TATE).
#define MENU_W 440
#define MENU_H 400
#define HS_W 900
#define HS_H 516
static int g_pw = MENU_W, g_ph = MENU_H;
#define PW g_pw
#define PH g_ph
void ov_size(int *w, int *h) { *w = PW; *h = PH; }
// UNLOCK ALL (mushi.c answers the game's unlock questions while it is ON; save.dat is never changed)
static int g_unlock, g_unlock_start;   // (value when the game started: the game's menus read it once; user, build 2h)
int ov_unlock_all(void) { return g_unlock; }

enum { A_SHOT, A_BOMB, A_RAPID, A_AUTO, A_CHANGE, NACT };
static const uint32_t g_def_btn[NACT] = {SCE_CTRL_CROSS, SCE_CTRL_CIRCLE, SCE_CTRL_SQUARE, SCE_CTRL_TRIANGLE, SCE_CTRL_RTRIGGER};
static uint32_t g_btn[NACT];
// FRAME DELAY, named like the Xbox 360 version's option (applied at the next start, gl.c):
//   0 = 1V (Fast): 2 display buffers, the answer to the controls is shown 1 frame later;
//   1 = 2V (PCB): 3 buffers, at most 1 finished frame waiting for the display (2 frames, like the arcade board);
//   2 = 3V (Slow): 3 buffers with no limit (vitaGL's default, 3 frames).
static int g_fast = 2;   // default 3V: how the port ran before the option existed (user, build 2c)
static const char *const g_fd_name[3] = {"1v", "2v", "3v"}, *const g_fd_label[3] = {"1V (FAST)", "2V (PCB)", "3V (SLOW)"};
int ov_frame_delay(void) { return g_fast; }
const char *ov_frame_delay_name(void) { return g_fd_label[g_fast]; }
static int g_fast_applied = -1;   // value used when the display started (gl.c)
void ov_mark_applied(void) { g_fast_applied = g_fast; }
static const uint32_t ASSIGNABLE = SCE_CTRL_CROSS | SCE_CTRL_CIRCLE | SCE_CTRL_SQUARE | SCE_CTRL_TRIANGLE | SCE_CTRL_LTRIGGER | SCE_CTRL_RTRIGGER;
#define CFG GAME_DIR "/options.txt"
#define CFG_OLD GAME_DIR "/controls.txt"   // up to 1.0 (renamed with the menu in 1.01)
// TATE: the Vita's own left stick and d-pad are turned with the screen (1.02). SELECT + triangle switches it off for
// Bluetooth plugins that merge the controller into the Vita's own buttons (port 0). tate_controls=rotated|upright
static int g_tate_rot = 1;
int ov_tate_rotate(void) { return g_tate_rot; }
static void cfg_save(void);
void ov_set_tate_rotate(int v) { g_tate_rot = v ? 1 : 0; cfg_save(); }

uint32_t ov_btn(int a) { return a >= 0 && a < NACT ? g_btn[a] : 0; }

static const struct { const char *name; uint32_t b; } g_names[] = {
  {"CROSS", SCE_CTRL_CROSS}, {"CIRCLE", SCE_CTRL_CIRCLE}, {"SQUARE", SCE_CTRL_SQUARE}, {"TRIANGLE", SCE_CTRL_TRIANGLE},
  {"L", SCE_CTRL_LTRIGGER}, {"R", SCE_CTRL_RTRIGGER}, {"NONE", 0}};
static const char *g_keys[NACT] = {"shot", "bomb", "rapid_shot", "auto_shot", "shot_change"};
static const char *bname(uint32_t b) { for (unsigned i = 0; i < sizeof g_names / sizeof g_names[0]; i++) if (g_names[i].b == b) return g_names[i].name; return "NONE"; }
static void defaults(void) { memcpy(g_btn, g_def_btn, sizeof g_btn); g_fast = 2; }
static void cfg_save(void) {
  SceUID fd = sceIoOpen(CFG, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0777); if (fd < 0) return;
  char o[256]; int n = 0;
  for (int a = 0; a < NACT; a++) n += snprintf(o + n, sizeof o - n, "%s=%s\n", g_keys[a], bname(g_btn[a]));
  n += snprintf(o + n, sizeof o - n, "frame_delay=%s\n", g_fd_name[g_fast]);
  n += snprintf(o + n, sizeof o - n, "unlock_all=%s\n", g_unlock ? "on" : "off");
  n += snprintf(o + n, sizeof o - n, "tate_controls=%s\n", g_tate_rot ? "rotated" : "upright");
  sceIoWrite(fd, o, n); sceIoClose(fd);
}
void ov_init(void) {
  defaults();
  char b[512] = {0}; SceUID fd = sceIoOpen(CFG, SCE_O_RDONLY, 0); int migrated = 0;
  if (fd < 0 && (fd = sceIoOpen(CFG_OLD, SCE_O_RDONLY, 0)) >= 0) migrated = 1;   // settings of 1.0 are kept
  if (fd >= 0) {
    sceIoRead(fd, b, sizeof b - 1); sceIoClose(fd);
    for (char *l = b; l && *l; ) {
      char k[32], v[32];
      if (sscanf(l, " %31[^=]=%31s", k, v) == 2) {
        if (!strcmp(k, "frame_delay")) {   // (builds 1v-1x wrote "fast" = 2 buffers, "normal" = 3 buffers with no limit)
          if (!strcmp(v, "fast") || !strcmp(v, "1v")) g_fast = 0; else if (!strcmp(v, "2v")) g_fast = 1;
          else if (!strcmp(v, "normal") || !strcmp(v, "3v")) g_fast = 2; }
        if (!strcmp(k, "unlock_all")) g_unlock = !strcmp(v, "on");
        if (!strcmp(k, "tate_controls")) g_tate_rot = strcmp(v, "upright") != 0;
        for (int a = 0; a < NACT; a++) if (!strcmp(k, g_keys[a]))
          for (unsigned i = 0; i < sizeof g_names / sizeof g_names[0]; i++) if (!strcmp(v, g_names[i].name)) g_btn[a] = g_names[i].b;
      }
      l = strchr(l, '\n'); if (l) l++;
    }
  }
  g_unlock_start = g_unlock;
  if (migrated) { cfg_save(); sceIoRemove(CFG_OLD); dslog("options: controls.txt of 1.0 moved to options.txt"); }
  dslog("controls: shot %s, bomb %s, rapid shot %s, auto shot %s, shot change %s, frame delay %s, unlock all %s - SELECT opens the Options menu",
        bname(g_btn[0]), bname(g_btn[1]), bname(g_btn[2]), bname(g_btn[3]), bname(g_btn[4]), g_fd_label[g_fast], g_unlock ? "ON" : "OFF");
}

// ---- state ----
static int g_open, g_sel, g_wait, g_dirty = 1, g_changed;
enum { R_SHOT, R_BOMB, R_RAPID, R_AUTO, R_CHANGE, R_DELAY, R_UNLOCK, R_HISCORE, R_DEF, R_BACK, NROW };
// Highscores screen: g_hs 0 closed, 1 table, 2 reset question; page = difficulty g_hd (0-3) and mode g_hm (0-2)
static int g_hs, g_hd, g_hm, g_hq;
static void hs_open(void) {
  void hs_page(int *, int *); hs_page(&g_hd, &g_hm);
  g_hs = 1; g_hq = 2; PW = HS_W; PH = HS_H; g_dirty = 1;
}
static void hs_close(void) { g_hs = 0; PW = MENU_W; PH = MENU_H; g_dirty = 1; dslog("highscores: closed"); }
int ov_is_open(void) { return g_open; }
void ov_open(void) { if (!g_open) { g_open = 1; g_sel = 0; g_wait = 0; g_dirty = 1; g_changed = 0; dslog("options menu: open"); } }
static void ov_close(void) { if (g_hs) hs_close(); g_open = 0; g_wait = 0; if (g_changed) cfg_save(); dslog("options menu: closed%s%s%s", g_changed ? " (saved)" : "", (g_fast_applied >= 0 && g_fast != g_fast_applied) ? " - frame delay changes after restarting the game" : "", g_unlock != g_unlock_start ? " - unlock all changes after restarting the game" : ""); }
static void assign(int a, uint32_t b) {
  for (int o = 0; o < NACT; o++) if (o != a && g_btn[o] == b) g_btn[o] = g_btn[a];   // swap with the action that had it
  g_btn[a] = b; g_changed = 1;
}
static void activate(int row) {
  if (row <= R_CHANGE) { g_wait = 1; }
  else if (row == R_DELAY) { g_fast = (g_fast + 1) % 3; g_changed = 1; }
  else if (row == R_UNLOCK) { g_unlock = !g_unlock; g_changed = 1; dslog("unlock all: %s", g_unlock ? "ON - every mode and stage open, 10 credits (save.dat is not changed)" : "OFF - the real progress of save.dat"); }
  else if (row == R_HISCORE) { hs_open(); return; }
  else if (row == R_DEF) { defaults(); g_changed = 1; }
  else if (row == R_BACK) ov_close();
  g_dirty = 1;
}
// Buttons while the menu is open (raw Vita buttons, not turned in TATE). Returns 1: the input was used here.
int ov_buttons(uint32_t held, uint32_t pressed) {
  if (!g_open) return 0;
  static int rep;
  if (held & SCE_CTRL_SELECT) return 1;   // SELECT combos (screenshot) are not menu input
  if (g_hs == 2) {   // reset question: 0 this difficulty, 1 all difficulties, 2 cancel
    if (pressed & SCE_CTRL_UP) { g_hq = (g_hq + 2) % 3; g_dirty = 1; }
    if (pressed & SCE_CTRL_DOWN) { g_hq = (g_hq + 1) % 3; g_dirty = 1; }
    if (pressed & SCE_CTRL_CROSS) { void hs_reset(int); if (g_hq < 2) hs_reset(g_hq == 0 ? g_hd : -1); g_hs = 1; g_dirty = 1; }
    else if (pressed & SCE_CTRL_CIRCLE) { g_hs = 1; g_dirty = 1; }
    return 1;
  }
  if (g_hs == 1) {
    if (pressed & SCE_CTRL_LTRIGGER) { g_hd = (g_hd + 3) % 4; g_dirty = 1; }
    if (pressed & SCE_CTRL_RTRIGGER) { g_hd = (g_hd + 1) % 4; g_dirty = 1; }
    if (pressed & SCE_CTRL_LEFT) { g_hm = (g_hm + 2) % 3; g_dirty = 1; }
    if (pressed & SCE_CTRL_RIGHT) { g_hm = (g_hm + 1) % 3; g_dirty = 1; }
    if (pressed & SCE_CTRL_TRIANGLE) { g_hs = 2; g_hq = 2; g_dirty = 1; }
    else if (pressed & SCE_CTRL_CIRCLE) hs_close();
    return 1;
  }
  if (g_wait) {
    uint32_t b = pressed & ASSIGNABLE;
    if (b) { b &= -b; assign(g_sel, b); g_wait = 0; g_dirty = 1; }
    return 1;
  }
  uint32_t ud = held & (SCE_CTRL_UP | SCE_CTRL_DOWN);
  int step = 0;
  if (pressed & SCE_CTRL_UP) step = -1; else if (pressed & SCE_CTRL_DOWN) step = 1;
  else if (ud && ++rep > 20 && rep % 5 == 0) step = (held & SCE_CTRL_UP) ? -1 : 1;
  if (!ud) rep = 0;
  if (step) { g_sel = (g_sel + step + NROW) % NROW; g_dirty = 1; }
  if (pressed & SCE_CTRL_CROSS) activate(g_sel);
  else if (pressed & SCE_CTRL_CIRCLE) { ov_close(); g_dirty = 1; }
  return 1;
}
// Touch on the panel (panel coordinates): a row is selected and used, as with x.
#define ROW_Y0 62
#define ROW_H 28
static int row_y(int r) { return r <= R_HISCORE ? ROW_Y0 + r * ROW_H : ROW_Y0 + (R_HISCORE + 1) * ROW_H + 18 + (r - R_DEF) * ROW_H; }
void ov_touch(float px, float py) {
  if (!g_open || g_hs || px < 0 || py < 0 || px >= PW || py >= PH) return;
  for (int r = 0; r < NROW; r++) if (py >= row_y(r) - 4 && py < row_y(r) + ROW_H - 4) {
    if (g_wait) return;
    g_sel = r; activate(r); return;
  }
}

// ---- drawing (CPU, RGBA) ----
static uint8_t *g_px;
static void put(int x, int y, int r, int g, int b, float a) {
  if (x < 0 || y < 0 || x >= PW || y >= PH || a <= 0) return;
  uint8_t *p = g_px + (y * PW + x) * 4; if (a > 1) a = 1;
  p[0] = p[0] + (r - p[0]) * a; p[1] = p[1] + (g - p[1]) * a; p[2] = p[2] + (b - p[2]) * a; p[3] = 255;
}
static float seg_d(float px, float py, float ax, float ay, float bx, float by) {
  float dx = bx - ax, dy = by - ay, t = ((px - ax) * dx + (py - ay) * dy) / (dx * dx + dy * dy);
  if (t < 0) t = 0; if (t > 1) t = 1; float ex = ax + t * dx - px, ey = ay + t * dy - py; return sqrtf(ex * ex + ey * ey);
}
// PlayStation-style button: dark disc with the coloured symbol (shoulder buttons: grey rounded key with the letter)
static void icon(int cx, int cy, uint32_t b) {
  if (b == SCE_CTRL_LTRIGGER || b == SCE_CTRL_RTRIGGER) {
    for (int y = cy - 11; y <= cy + 11; y++) for (int x = cx - 16; x <= cx + 16; x++) {
      float dx = fabsf(x - cx) - 10, dy = fabsf(y - cy) - 5, d = sqrtf(fmaxf(dx, 0) * fmaxf(dx, 0) + fmaxf(dy, 0) * fmaxf(dy, 0)) - 6;
      put(x, y, 200, 200, 205, 0.5f - d);
    }
    font_draw(g_px, PW, PH, PW * 4, b == SCE_CTRL_LTRIGGER ? "L" : "R", cx - 16, cy - 12, 32, 18, 0x303030FF, 1, 32, 1);
    return;
  }
  int r = 13, cr = 255, cg = 255, cb = 255;
  if (b == SCE_CTRL_CROSS) { cr = 120; cg = 160; cb = 255; } else if (b == SCE_CTRL_CIRCLE) { cr = 255; cg = 95; cb = 95; }
  else if (b == SCE_CTRL_SQUARE) { cr = 235; cg = 130; cb = 210; } else if (b == SCE_CTRL_TRIANGLE) { cr = 60; cg = 220; cb = 175; }
  for (int y = cy - r - 1; y <= cy + r + 1; y++) for (int x = cx - r - 1; x <= cx + r + 1; x++) {
    float d = sqrtf((x - cx) * (x - cx) + (y - cy) * (y - cy));
    put(x, y, 230, 230, 230, r + 0.5f - d);          // light rim
    put(x, y, 35, 35, 40, r - 1.5f - d);             // dark disc
    float s = 1e9f;
    if (b == SCE_CTRL_CROSS) s = fminf(seg_d(x, y, cx - 6, cy - 6, cx + 6, cy + 6), seg_d(x, y, cx - 6, cy + 6, cx + 6, cy - 6));
    else if (b == SCE_CTRL_CIRCLE) s = fabsf(d - 6.5f);
    else if (b == SCE_CTRL_SQUARE) { float ax = fabsf(x - cx), ay = fabsf(y - cy); s = fabsf(fmaxf(ax, ay) - 5.5f); }
    else if (b == SCE_CTRL_TRIANGLE) { float t0x = cx, t0y = cy - 7, t1x = cx - 7, t1y = cy + 5, t2x = cx + 7, t2y = cy + 5;
      s = fminf(seg_d(x, y, t0x, t0y, t1x, t1y), fminf(seg_d(x, y, t1x, t1y, t2x, t2y), seg_d(x, y, t2x, t2y, t0x, t0y))); }
    if (s < 1e8f) put(x, y, cr, cg, cb, 2.0f - s);
  }
}
// spaced capitals, like the original menus
static void text(const char *t, int x, int y, float size, uint32_t rgba, int spacing) {
  char c[2] = {0, 0};
  for (; *t; t++) {
    c[0] = *t; float w, h; font_measure(c, size, 1000, 1, &w, &h);
    if (*t == ' ') w = size * 0.45f;
    font_draw(g_px, PW, PH, PW * 4, c, x + 1, y + 2, 0, size, 0x00000090, 0, 1000, 1);   // shadow
    font_draw(g_px, PW, PH, PW * 4, c, x, y, 0, size, rgba, 0, 1000, 1);
    x += (int)w + spacing;
  }
}
static int text_w(const char *t, float size, int spacing) {   // width of text() output
  char c[2] = {0, 0}; int x = 0;
  for (; *t; t++) { c[0] = *t; float w, h; font_measure(c, size, 1000, 1, &w, &h); if (*t == ' ') w = size * 0.45f; x += (int)w + spacing; }
  return x - spacing;
}
static void frame_panel(void) {
  // black panel with a thin gold double frame and small rounded corners (Xbox 360 Futari menus)
  for (int y = 0; y < PH; y++) for (int x = 0; x < PW; x++) {
    float cx = fminf(x, PW - 1 - x), cy = fminf(y, PH - 1 - y);
    float e = (cx < 8 && cy < 8) ? 8 - sqrtf((8 - cx) * (8 - cx) + (8 - cy) * (8 - cy)) : fminf(cx, cy);   // distance to the edge
    uint8_t *p = g_px + (y * PW + x) * 4;
    // outside the rounded box: fully transparent (the bezel or the game shows through); the rounded edge is
    // antialiased (coverage from the distance), so no jagged or coloured remains at the corners
    float cov = e + 0.5f; if (cov <= 0) { p[0] = p[1] = p[2] = p[3] = 0; continue; } if (cov > 1) cov = 1;
    if (e < 0) e = 0;
    p[0] = p[1] = p[2] = 6; p[3] = 245;
    float shade = 0.75f + 0.25f * (1 - (float)y / PH);   // gold a bit brighter at the top
    if (e < 3.2f) { float k = e < 1 ? 0.55f : 1.0f; p[0] = 196 * k * shade; p[1] = 160 * k * shade; p[2] = 92 * k * shade; p[3] = 255; }
    else if (e >= 5 && e < 6.2f) { p[0] = 150 * shade; p[1] = 120 * shade; p[2] = 66 * shade; p[3] = 245; }
    p[3] = (uint8_t)(p[3] * cov + 0.5f);
  }
}
static void render_menu(void) {
  uint32_t W = 0xEDEDEDFF, Y = 0xFFE628FF, G = 0x9A9A9AFF;
  text("Options", 26, 20, 17, W, 1);
  static const char *lab[NROW] = {"SHOT", "BOMB", "R. SHOT", "AUTO SHOT ON/OFF", "SHOT CHANGE", "FRAME DELAY", "UNLOCK ALL", "HIGHSCORES",
                                  "Default Setting", "EXIT"};
  for (int r = 0; r < NROW; r++) {
    int y = row_y(r);
    text(lab[r], 26, y, 17, r == g_sel ? Y : W, 1);
    if (r <= R_CHANGE) {
      int ix = PW - 52;
      if (g_wait && r == g_sel) text("?", ix - 5, y, 17, Y, 0);
      else if (g_btn[r]) icon(ix, y + 10, g_btn[r]);
      else text("-", ix - 4, y, 17, G, 0);
    } else if (r == R_DELAY) {
      text(g_fd_label[g_fast], PW - 36 - text_w(g_fd_label[g_fast], 17, 1), y, 17, r == g_sel ? Y : W, 1);   // ends under the icons
    } else if (r == R_UNLOCK) {
      const char *v = g_unlock ? "ON" : "OFF";
      text(v, PW - 36 - text_w(v, 17, 1), y, 17, r == g_sel ? Y : W, 1);
    }
  }
  const char *help = g_wait ? "Press the button for this action" : g_sel <= R_CHANGE ? "X: change   O: back" :
                     (g_sel == R_DELAY || g_sel == R_UNLOCK) ? "X: change   O: back" : g_sel == R_HISCORE ? "X: open   O: back" : "X: OK   O: back";
  // FRAME DELAY and UNLOCK ALL only change when the game starts again
  int fd_pending = g_fast_applied >= 0 && g_fast != g_fast_applied, ul_pending = g_unlock != g_unlock_start;
  if (fd_pending || ul_pending)
    text(fd_pending && ul_pending ? "Restart the game to apply the changes" : fd_pending ? "Restart the game to apply FRAME DELAY" :
         "Restart the game to apply UNLOCK ALL", 26, PH - 34, 14, Y, 1);
  else text(help, 26, PH - 34, 14, G, 1);
}

// ---- Highscores screen (UNLOCK-ALL-y-pantalla-records.md: design approved by the user, build 2g) ----
// One page per difficulty (L/R) and mode (Left/Right); four rows: Reco Normal, Reco Abnormal, Palm Normal,
// Palm Abnormal, with the user's icons (app0:bezels/icon_*.png, 96x96, shown at 80x80), score, stage, continues
// and date (year/month/day, as the Xbox 360 replay list). All text white, as the user asked.
#define ICON_S 80
static uint8_t *g_icon[4]; static int g_icon_tried;
static void load_icons(void) {
  if (g_icon_tried) return; g_icon_tried = 1;
  extern unsigned char *stbi_load_from_memory(const unsigned char *b, int len, int *x, int *y, int *comp, int req);
  extern void stbi_image_free(void *p);
  static const char *const name[4] = {"icon_reco_normal", "icon_reco_abnormal", "icon_palm_normal", "icon_palm_abnormal"};
  for (int k = 0; k < 4; k++) {
    char path[96]; snprintf(path, sizeof path, "app0:bezels/%s.png", name[k]);
    SceUID fd = sceIoOpen(path, SCE_O_RDONLY, 0); if (fd < 0) { dslog("[warning] highscores: %s not found", path); continue; }
    int n = sceIoLseek(fd, 0, SCE_SEEK_END); sceIoLseek(fd, 0, SCE_SEEK_SET);
    unsigned char *buf = malloc(n); sceIoRead(fd, buf, n); sceIoClose(fd);
    int w, h, ch; unsigned char *src = stbi_load_from_memory(buf, n, &w, &h, &ch, 4); free(buf);
    if (!src) { dslog("[warning] highscores: %s not readable", path); continue; }
    // area-average reduction to ICON_S x ICON_S (premultiplied alpha, so the transparent edge stays clean)
    uint8_t *d = malloc(ICON_S * ICON_S * 4);
    float sx = (float)w / ICON_S, sy = (float)h / ICON_S;
    for (int y = 0; y < ICON_S; y++) for (int x = 0; x < ICON_S; x++) {
      float y0 = y * sy, y1 = y0 + sy, x0 = x * sx, x1 = x0 + sx, acc[4] = {0, 0, 0, 0}, wsum = 0;
      for (int yy = (int)y0; yy < (int)ceilf(y1) && yy < h; yy++) {
        float wy = fminf(y1, yy + 1) - fmaxf(y0, yy); if (wy <= 0) continue;
        for (int xx = (int)x0; xx < (int)ceilf(x1) && xx < w; xx++) {
          float wx = fminf(x1, xx + 1) - fmaxf(x0, xx); if (wx <= 0) continue;
          const uint8_t *q = src + (yy * w + xx) * 4; float a = q[3] / 255.0f, wt = wx * wy;
          acc[0] += q[0] * a * wt; acc[1] += q[1] * a * wt; acc[2] += q[2] * a * wt; acc[3] += a * wt; wsum += wt;
        }
      }
      uint8_t *o = d + (y * ICON_S + x) * 4;
      float A = wsum > 0 ? acc[3] / wsum : 0;
      for (int c = 0; c < 3; c++) o[c] = A > 0 ? (uint8_t)fminf(255, acc[c] / wsum / A + 0.5f) : 0;
      o[3] = (uint8_t)(A * 255 + 0.5f);
    }
    stbi_image_free(src); g_icon[k] = d;
  }
  dslog("highscores: icons %s", g_icon[0] && g_icon[1] && g_icon[2] && g_icon[3] ? "loaded" : "missing (see warnings)");
}
static void blit_icon(const uint8_t *ic, int ox, int oy) {
  for (int y = 0; y < ICON_S; y++) for (int x = 0; x < ICON_S; x++) {
    const uint8_t *q = ic + (y * ICON_S + x) * 4; if (!q[3]) continue;
    int px = ox + x, py = oy + y; if (px < 0 || py < 0 || px >= PW || py >= PH) continue;
    uint8_t *p = g_px + (py * PW + px) * 4; float a = q[3] / 255.0f;
    p[0] = p[0] + (q[0] - p[0]) * a; p[1] = p[1] + (q[1] - p[1]) * a; p[2] = p[2] + (q[2] - p[2]) * a;
    if (q[3] > p[3]) p[3] = q[3];
  }
}
// filled rounded rectangle (antialiased edge), blended over the panel
static void rrect(int x0, int y0, int x1, int y1, float rad, int r, int g, int b, float alpha) {
  for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) {
    float cx = fminf(x - x0, x1 - 1 - x), cy = fminf(y - y0, y1 - 1 - y);
    float e = (cx < rad && cy < rad) ? rad - sqrtf((rad - cx) * (rad - cx) + (rad - cy) * (rad - cy)) : fminf(cx, cy);
    float cov = e + 0.5f; if (cov <= 0) continue; if (cov > 1) cov = 1;
    put(x, y, r, g, b, cov * alpha);
  }
}
static void hline(int x0, int x1, int y, int r, int g, int b) { for (int x = x0; x < x1; x++) put(x, y, r, g, b, 1); }
// text whose line box is centred on cy; align 0 left of x, 1 centred on x, 2 right of x
static void text_at(const char *t, int x, int cy, float size, uint32_t rgba, int align) {
  int w = text_w(t, size, 1), y = cy - (int)(font_line_height(size) / 2);
  text(t, align == 1 ? x - w / 2 : align == 2 ? x - w : x, y, size, rgba, 1);
}
static void fmt_score(uint64_t v, char *b) {
  char t[32]; int n = snprintf(t, sizeof t, "%llu", (unsigned long long)v), o = 0;
  for (int i = 0; i < n; i++) { b[o++] = t[i]; if ((n - 1 - i) % 3 == 0 && i < n - 1) b[o++] = ','; }
  b[o] = 0;
}
static void fmt_date(double d, char *b, int n) {
  // seconds since 2001-01-01 UTC (as the game stores dates) -> local date and time of the Vita
  SceDateTime dt; SceRtcTick u, l;
  sceRtcSetTime_t(&dt, (time_t)(d + 978307200.0)); sceRtcGetTick(&dt, &u);
  if (sceRtcConvertUtcToLocalTime(&u, &l) >= 0) sceRtcSetTick(&dt, &l);
  snprintf(b, n, "%02d/%02d/%02d %02d:%02d", dt.year % 100, dt.month, dt.day, dt.hour, dt.minute);
}
// a row of tabs, right-aligned at x_right, centred on cy; the current one filled (gold, or the mode's colour)
static int tabs(const char *const *items, int n, int cur, int x_right, int cy, const uint8_t (*col)[3]) {
  int x = x_right;
  for (int i = n - 1; i >= 0; i--) {
    int w = text_w(items[i], 15, 1) + 20; x -= w;
    if (i == cur) {
      if (col) rrect(x, cy - 12, x + w, cy + 12, 5, col[i][0], col[i][1], col[i][2], 1);
      else rrect(x, cy - 12, x + w, cy + 12, 5, 196, 160, 92, 1);
      text_at(items[i], x + w / 2, cy, 15, col ? 0xFFFFFFFF : 0x141414FF, 1);
    } else text_at(items[i], x + w / 2, cy, 15, 0x9A9A9AFF, 1);
    x -= 6;
  }
  return x;   // left end of the row
}
static void render_hs(void) {
  load_icons();
  uint32_t W = 0xEDEDEDFF, G = 0x9A9A9AFF;
  text("HIGHSCORES  -  ALL STAGES", 24, 16, 19, W, 1);
  static const char *const dn[4] = {"NOVICE", "NORMAL", "HARD", "HELL"}, *const mn[3] = {"Original", "Maniac", "Ultra"};
  static const uint8_t mc[3][3] = {{40, 150, 60}, {160, 30, 30}, {30, 60, 170}};
  int lx = tabs(dn, 4, g_hd, PW - 36, 26, NULL);
  text_at("L", lx - 10, 26, 14, G, 1); text_at("R", PW - 20, 26, 14, G, 1);
  lx = tabs(mn, 3, g_hm, PW - 36, 62, mc);
  text_at("<", lx - 10, 62, 14, G, 1); text_at(">", PW - 20, 62, 14, G, 1);
  hline(20, PW - 20, 82, 150, 120, 66);
  // (no CONTINUE column since 2h: the game's record keeps which credit made the score, not the continues used;
  //  user, build 2g)
  text_at("SCORE", 430, 99, 13, G, 2); text_at("STAGE", 480, 99, 13, G, 0); text_at("DATE", 670, 99, 13, G, 0);
  int hs_get(int, int, int, uint64_t *, char *, int, int *, double *);
  for (int k = 0; k < 4; k++) {
    int ry = 114 + k * 88, cy = ry + 42;
    if (!(k & 1)) rrect(20, ry, PW - 20, ry + 84, 6, 24, 24, 24, 0.96f);
    if (g_icon[k]) blit_icon(g_icon[k], 34, ry + 2);
    uint64_t sc; char st[24], b[40]; int cont; double date;
    if (hs_get(g_hd, g_hm, k, &sc, st, sizeof st, &cont, &date)) {
      fmt_score(sc, b); text_at(b, 430, cy, 28, W, 2);
      text_at(st, 480, cy, 22, W, 0);
      fmt_date(date, b, sizeof b); text_at(b, 670, cy, 20, W, 0);
    } else text_at("---", 430, cy, 28, G, 2);
  }
  text("L/R: Difficulty    Left/Right: Mode    Triangle: Reset    O: Back", 24, PH - 30, 13, G, 1);
  if (g_hs == 2) {   // reset question, in a small framed box in the middle
    int bw = 440, bh = 190, bx = (PW - bw) / 2, by = (PH - bh) / 2;
    rrect(bx, by, bx + bw, by + bh, 8, 196, 160, 92, 1);
    rrect(bx + 3, by + 3, bx + bw - 3, by + bh - 3, 6, 6, 6, 6, 1);
    text_at("Reset highscores?", bx + bw / 2, by + 26, 18, W, 1);
    char o0[48]; snprintf(o0, sizeof o0, "This difficulty (%s)", dn[g_hd]);
    const char *opt[3] = {o0, "All difficulties", "Cancel"};
    for (int i = 0; i < 3; i++) text_at(opt[i], bx + bw / 2, by + 66 + i * 30, 17, i == g_hq ? 0xFFE628FF : W, 1);
    text_at("All Stages and Score Attack records", bx + bw / 2, by + 152, 12, G, 1);
    text_at("X: OK   O: Cancel", bx + bw / 2, by + 172, 12, G, 1);
  }
}
static void render(void) {
  if (!g_px) g_px = malloc(HS_W * HS_H * 4);
  frame_panel();
  if (g_hs) render_hs(); else render_menu();
}
const uint8_t *ov_pixels(int *w, int *h, int *dirty) {
  *dirty = 0;
  if (!g_open) { *w = PW; *h = PH; return NULL; }
  if (g_dirty) { render(); g_dirty = 0; *dirty = 1; }
  *w = PW; *h = PH;
  return g_px;
}
