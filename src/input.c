#include <math.h>
// Input for Bug Princess: front touch screen -> UITouch/UIEvent (the game is touch-only: drag to move Reco,
// on-screen buttons). Physical buttons: only L+R+SELECT = PNG screenshot (GAME_DIR/shots/) for now.
// Physical controls (arcade pad mode found in the executable) come in a later build.
#include <stdlib.h>
#include <string.h>
#include <psp2/touch.h>
#include <psp2/ctrl.h>
#include <stdio.h>
#include <psp2/io/fcntl.h>
#include "objc.h"
#include "gfx.h"
#include "ds.h"

typedef struct { float x, y; } CGPoint;

// ---------------- NSSet (minimal) ----------------
typedef struct { Class_t *isa; uint32_t n; id v[8]; } Set;
static Class_t *C_Set, *C_Touch, *C_Event;
static Set *set_new(void) { return (Set *)objc_alloc(C_Set, 0); }
IMPL static id Set_newAuto(Class_t *cl, SEL c) { return objc_autorelease_((id)set_new()); }
IMPL static id Set_any(Set *s, SEL c) { return s->n ? s->v[0] : NULL; }
IMPL static uint32_t Set_count(Set *s, SEL c) { return s->n; }
IMPL static id Set_all(Set *s, SEL c) {
  id a = MSG((id)objc_getClass("NSMutableArray"), "array");
  for (uint32_t i = 0; i < s->n; i++) MSG(a, "addObject:", s->v[i]);
  return a;
}
IMPL static int Set_contains(Set *s, SEL c, id o) { for (uint32_t i = 0; i < s->n; i++) if (s->v[i] == o) return 1; return 0; }
typedef struct { uint32_t state; id *items; uint32_t *mut; uint32_t extra[5]; } FastEnum;
static uint32_t g_mut;
IMPL static uint32_t Set_enum(Set *s, SEL c, FastEnum *st, id *buf, uint32_t len) {
  if (st->state) return 0; st->state = 1; st->items = s->v; st->mut = &g_mut; return s->n;
}
IMPL static void Set_dealloc(Set *s, SEL c) { for (uint32_t i = 0; i < s->n; i++) objc_release_(s->v[i]); objc_free_object((id)s); }
static void set_add(Set *s, id o) { if (s->n < 8) s->v[s->n++] = objc_retain_(o); }
IMPL static void Set_addObj(Set *s, SEL c, id o) { set_add(s, o); }

// ---------------- UITouch / UIEvent ----------------
typedef struct { Class_t *isa; int phase, taps; float x, y, px, py; double ts; id view; } Touch;
enum { PH_BEGAN, PH_MOVED, PH_STATIONARY, PH_ENDED, PH_CANCELLED };
// Game coordinates: 320x480 portrait, origin top-left (same as the window: no rotation in this game).
int ui_view_origin(id view, float *ox, float *oy);
id ui_touch_target(float x, float y, id fallback);
static CGPoint loc_in(float x, float y, id view) {
  float ox, oy;
  if (view && ui_view_origin(view, &ox, &oy)) { CGPoint p = {x - ox, y - oy}; return p; }
  CGPoint w = {x, y}; return w;      // window / nil
}
IMPL static CGPoint Touch_loc(Touch *t, SEL c, id view) { return loc_in(t->x, t->y, view); }
IMPL static CGPoint Touch_prev(Touch *t, SEL c, id view) { return loc_in(t->px, t->py, view); }
IMPL static int Touch_phase(Touch *t, SEL c) { return t->phase; }
IMPL static int Touch_taps(Touch *t, SEL c) { return t->taps; }
IMPL static double Touch_ts(Touch *t, SEL c) { return t->ts; }
IMPL static id Touch_view(Touch *t, SEL c) { return t->view; }
typedef struct { Class_t *isa; id all; } Event;
IMPL static id Event_all(Event *e, SEL c) { return e->all; }
IMPL static id Event_forView(Event *e, SEL c, id v) { return e->all; }

#define MAXT 6
static struct { int active, id; Touch *t; } g_tp[MAXT];
static id g_touch_view;
id view_find_responder(const char *sel);
float gfx_scale(void), gfx_scale_y(void); int gfx_ox(void), gfx_oy(void);
double cf_now(void);
void ui_cursor_set_hidden(int h);

// UIEvent allTouches must hold EVERY finger on the screen (also the ones that did not move). Build 4: with
// "Option Control: Hold Down", holding the Open/Close icon with one finger and moving with another reverted
// to Shot, because the event of the moving finger only listed that finger.
static Set *g_all;
static float g_px = 160, g_py = 240; static int g_pvis, g_pdown, g_quit_dlg;   // menu pointer (see pointer_update)
// synthetic tap
static int g_syn_frames; static float g_syn_x, g_syn_y;
static void syn_tap(float x, float y, const char *why) { g_syn_x = x; g_syn_y = y; g_syn_frames = 3; dslogv("controls: %s -> tap (%d,%d)", why, (int)x, (int)y); }
static void send_touches(const char *sel, Set *set) {
  if (!g_touch_view) return;
  int done[8] = {0};
  for (uint32_t i = 0; i < set->n; i++) {
    if (done[i]) continue;
    id target = ((Touch *)set->v[i])->view;
    Set *sub = set_new();
    for (uint32_t j = i; j < set->n; j++) if (!done[j] && ((Touch *)set->v[j])->view == target) { set_add(sub, set->v[j]); done[j] = 1; }
    Event *e = (Event *)objc_alloc(C_Event, 0); e->all = g_all ? (id)g_all : (id)sub;
    MSG(target, sel, (id)sub, (id)e);
    objc_free_object((id)e); objc_release_((id)sub);
  }
}
void input_poll_touch(void) {
  static int init;
  if (!init) { sceTouchSetSamplingState(SCE_TOUCH_PORT_FRONT, SCE_TOUCH_SAMPLING_STATE_START); init = 1; }
  if (!g_touch_view) g_touch_view = view_find_responder("touchesBegan:withEvent:");
  SceTouchData td; if (sceTouchPeek(SCE_TOUCH_PORT_FRONT, &td, 1) < 1) return;

  Set *began = set_new(), *moved = set_new(), *ended = set_new();
  int seen[MAXT] = {0};
  static double last_tap_t; static float last_tap_x, last_tap_y; static int last_taps;
  extern int gfx_visible_h(void);
  float maxy = gfx_visible_h() - 1;
  int nrep = td.reportNum < MAXT ? td.reportNum : MAXT;
  float rx[MAXT + 1], ry[MAXT + 1]; int rids[MAXT + 1];
  for (int r = 0; r < nrep; r++) {
    float gx, gy; extern void gfx_screen_to_game(float, float, float *, float *);
    gfx_screen_to_game(td.report[r].x / 2.0f, td.report[r].y / 2.0f, &gx, &gy);   // panel 1920x1088 -> 960x544 -> game (rotated in TATE)
    // A finger dragged into the black side areas stays on the nearest edge of the game screen (on the iPhone the
    // finger can never leave the game screen; build 6: the game dropped the drag and needed a new touch).
    if (gx < 0) gx = 0; if (gx > 319) gx = 319; if (gy < 0) gy = 0; if (gy > maxy) gy = maxy;
    rx[r] = gx; ry[r] = gy; rids[r] = td.report[r].id;
  }
  { extern int ov_is_open(void); extern void ov_touch(float, float), gfx_screen_to_panel(float, float, float *, float *);
    static int was_down;
    if (ov_is_open()) {   // the Options menu takes the touches; nothing reaches the game
      if (td.reportNum > 0 && !was_down) { float px, py; gfx_screen_to_panel(td.report[0].x / 2.0f, td.report[0].y / 2.0f, &px, &py); ov_touch(px, py); }
      was_down = td.reportNum > 0; nrep = 0;
    } else was_down = 0; }
  if (nrep > 0) { extern void pad_set_physical(int); pad_set_physical(0); g_pvis = 0; g_pdown = 0; }
  if (g_pdown && nrep < MAXT) { rx[nrep] = g_px; ry[nrep] = g_py; rids[nrep] = 0x10002; nrep++; }
  if (g_syn_frames > 0 && nrep < MAXT + 1) { rx[nrep] = g_syn_x; ry[nrep] = g_syn_y; rids[nrep] = 0x10001; nrep++; g_syn_frames--; }
  for (int r = 0; r < nrep; r++) {
    float gx = rx[r], gy = ry[r];
    int rid = rids[r], slot = -1;
    for (int k = 0; k < MAXT; k++) if (g_tp[k].active && g_tp[k].id == rid) slot = k;
    if (slot < 0) {
      for (int k = 0; k < MAXT; k++) if (!g_tp[k].active) { slot = k; break; }
      if (slot < 0) continue;
      Touch *t = (Touch *)objc_alloc(C_Touch, 0);
      { static int nlog; if (nlog < 20) { nlog++; dslogv("touch in game (%d,%d)", (int)gx, (int)gy); } }
      t->phase = PH_BEGAN; t->x = t->px = gx; t->y = t->py = gy; t->ts = cf_now();
      // tapCount: a new touch shortly after the previous one ended, close to it, counts as a double (triple...) tap
      { float dx = gx - last_tap_x, dy = gy - last_tap_y;
        t->taps = (t->ts - last_tap_t < 0.35 && dx * dx + dy * dy < 40 * 40) ? last_taps + 1 : 1; }
      t->view = objc_retain_(ui_touch_target(gx, gy, g_touch_view));   // retained while the touch lasts
      g_tp[slot].active = 1; g_tp[slot].id = rid; g_tp[slot].t = t;
      set_add(began, (id)t);
    } else {
      Touch *t = g_tp[slot].t;
      t->px = t->x; t->py = t->y;
      if (gx != t->x || gy != t->y) { t->x = gx; t->y = gy; t->phase = PH_MOVED; t->ts = cf_now(); set_add(moved, (id)t); }
      else t->phase = PH_STATIONARY;
    }
    seen[slot] = 1;
  }
  for (int k = 0; k < MAXT; k++) if (g_tp[k].active && !seen[k]) {
    Touch *t = g_tp[k].t; t->phase = PH_ENDED; t->ts = cf_now(); set_add(ended, (id)t);
    last_tap_t = t->ts; last_tap_x = t->x; last_tap_y = t->y; last_taps = t->taps;
    g_tp[k].active = 0; objc_release_((id)t);
  }
  // every touch of this report (began, moved, stationary and ended) for -[UIEvent allTouches]
  Set *all = set_new();
  for (int k = 0; k < MAXT; k++) if (g_tp[k].active) set_add(all, (id)g_tp[k].t);
  for (uint32_t i = 0; i < ended->n; i++) set_add(all, ended->v[i]);
  g_all = all;
  if (began->n) send_touches("touchesBegan:withEvent:", began);
  if (moved->n) send_touches("touchesMoved:withEvent:", moved);
  if (ended->n) {
    send_touches("touchesEnded:withEvent:", ended);
    for (uint32_t i = 0; i < ended->n; i++) { Touch *t = (Touch *)ended->v[i]; objc_release_(t->view); t->view = NULL; }
  }
  g_all = NULL;
  objc_release_((id)began); objc_release_((id)moved); objc_release_((id)ended); objc_release_((id)all);
}

// ---------------- buttons ----------------
// Gameplay zoom: the decorative strip under the playfield (game rows 426-479, with the Open/Close icon) is cut and the
// playfield fills the 544 lines of the Vita (x1.277 instead of x1.133). Only during gameplay; SELECT + R toggles it.
#define ZOOM_FILE GAME_DIR "/zoom.txt"
static int g_zoom_on = 1;
int input_zoom_on(void) { return g_zoom_on; }
#define ORIENT_FILE GAME_DIR "/orient.txt"
static void orient_save(int o) { SceUID fd = sceIoOpen(ORIENT_FILE, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0777); if (fd >= 0) { char b[2] = {(char)('0' + o), '\n'}; sceIoWrite(fd, b, 2); sceIoClose(fd); } }
static void orient_load(void) {
  char b[4] = {0}; SceUID fd = sceIoOpen(ORIENT_FILE, SCE_O_RDONLY, 0);
  if (fd >= 0) { sceIoRead(fd, b, 3); sceIoClose(fd); }
  int o = (b[0] >= '0' && b[0] <= '2') ? b[0] - '0' : 0;
  extern void gfx_set_orient(int); gfx_set_orient(o);
  static const char *names[3] = {"YOKO", "TATE 1", "TATE 2"}; dslog("screen: %s (SELECT + L to change)", names[o]);
}
static void zoom_load(void) { g_zoom_on = 1; sceIoRemove(ZOOM_FILE); }   // always on in landscape (zoom.txt of older builds ignored)
static uint32_t g_buttons; static int g_shot_requested;
// ---- on-screen pointer for menus (physical controls) ----
// The game has no cursor or button navigation of its own (Deathsmiles had one): in menus, pause, Continue, Game Over
// and the epilogue, the left stick / d-pad move a pointer and x is a finger at the pointer (tap; hold and move =
// drag, e.g. to scroll History or move a slider). The pointer is hidden while the touch screen is used.
int input_pointer(float *x, float *y) { *x = g_px; *y = g_py; return g_pvis ? (g_pdown ? 2 : 1) : 0; }
static void pointer_update(int active, uint32_t b, uint32_t pressed, int lx, int ly) {
  static int dpad_frames;
  if (!active) { g_pvis = 0; g_pdown = 0; return; }
  float dx = 0, dy = 0;
  int ax = lx - 128, ay = ly - 128; float m = sqrtf((float)(ax * ax + ay * ay));
  if (m > 28) { float sp = (m - 28) / 100.0f; if (sp > 1) sp = 1; sp = sp * sp * 7.0f + 0.6f; dx = ax / m * sp; dy = ay / m * sp; }
  uint32_t dp = b & (SCE_CTRL_LEFT | SCE_CTRL_RIGHT | SCE_CTRL_UP | SCE_CTRL_DOWN);
  if (dp) {   // d-pad: slow first (precise), faster when held
    float sp = dpad_frames < 12 ? 1.5f : dpad_frames < 40 ? 3.5f : 6.0f; dpad_frames++;
    if (b & SCE_CTRL_LEFT) dx = -sp; if (b & SCE_CTRL_RIGHT) dx = sp; if (b & SCE_CTRL_UP) dy = -sp; if (b & SCE_CTRL_DOWN) dy = sp;
  } else dpad_frames = 0;
  // The first x (or a move) only shows the pointer: build 13, x on the Continue screen chose "Yes" at once (the hidden
  // pointer rested on it). In the pause menu it appears on "Quit" (Resume is START / circle).
  static int swallow;
  if (!g_pvis && (dx || dy || (pressed & SCE_CTRL_CROSS))) {
    extern int pad_game_paused(void);
    if (pad_game_paused()) { g_px = 160; g_py = 316; dx = dy = 0; }
    g_pvis = 1; swallow = (b & SCE_CTRL_CROSS) != 0; dslogv("controls: pointer shown");
  }
  if (!(b & SCE_CTRL_CROSS)) swallow = 0;
  extern int gfx_visible_h(void);
  g_px += dx; g_py += dy;
  if (g_px < 0) g_px = 0; if (g_px > 319) g_px = 319; if (g_py < 0) g_py = 0; if (g_py > gfx_visible_h() - 1) g_py = gfx_visible_h() - 1;
  int was_down = g_pdown;
  g_pdown = g_pvis && (b & SCE_CTRL_CROSS) && !swallow;
  // released on "Quit" in the pause menu -> the "Quit Game?" dialog opens
  { extern int pad_game_paused(void);
    if (was_down && !g_pdown && pad_game_paused() && g_px > 90 && g_px < 230 && g_py > 300 && g_py < 332) {
      g_quit_dlg = 1; g_pvis = 0; dslogv("controls: Quit Game? dialog (x = YES, circle = NO)"); } }
}
void input_poll_buttons(void) {
  SceCtrlData pad; sceCtrlPeekBufferPositive(0, &pad, 1);
  extern int gfx_orient(void);
  // 1.02: in TATE, the Vita's own left stick and d-pad (port 0) are turned with the screen. Ports 1-4 are never turned.
  // Plugins that merge a Bluetooth controller into port 0 cannot be told apart: SELECT + triangle switches it off.
  { extern int ov_tate_rotate(void); int o = gfx_orient();
    if (o && ov_tate_rotate()) {
      // viewer frame from the Vita's: TATE 1 (turned right, d-pad on top): x' = -y, y' = x; TATE 2 (turned left): x' = y, y' = -x
      int ax = pad.lx - 128, ay = pad.ly - 128, nx = o == 1 ? -ay : ay, ny = o == 1 ? ax : -ax;
      nx += 128; ny += 128; pad.lx = nx < 0 ? 0 : nx > 255 ? 255 : nx; pad.ly = ny < 0 ? 0 : ny > 255 ? 255 : ny;
      uint32_t b = pad.buttons, d = 0;
      if (o == 1) { if (b & SCE_CTRL_LEFT) d |= SCE_CTRL_UP; if (b & SCE_CTRL_RIGHT) d |= SCE_CTRL_DOWN;
                    if (b & SCE_CTRL_UP) d |= SCE_CTRL_RIGHT; if (b & SCE_CTRL_DOWN) d |= SCE_CTRL_LEFT; }
      else        { if (b & SCE_CTRL_RIGHT) d |= SCE_CTRL_UP; if (b & SCE_CTRL_LEFT) d |= SCE_CTRL_DOWN;
                    if (b & SCE_CTRL_DOWN) d |= SCE_CTRL_RIGHT; if (b & SCE_CTRL_UP) d |= SCE_CTRL_LEFT; }
      pad.buttons = (b & ~(SCE_CTRL_UP | SCE_CTRL_DOWN | SCE_CTRL_LEFT | SCE_CTRL_RIGHT)) | d;
    } }
  // External controllers that a plugin puts on ports 1-4 (ds34vita / VitaControl / X1Vita, "PS TV way") are merged.
  // Their directions are never turned in TATE: a Bluetooth controller is held upright.
  {
    static SceCtrlPortInfo pi; static int pi_t;
    if (pi_t-- <= 0) { pi_t = 60; if (sceCtrlGetControllerPortInfo(&pi) < 0) memset(&pi, 0, sizeof pi); }   // once a second
    for (int port = 1; port <= 4; port++) {
      if (!pi.port[port]) continue;   // SCE_CTRL_TYPE_UNPAIRED
      SceCtrlData e; if (sceCtrlPeekBufferPositive2(port, &e, 1) < 1) continue;
      pad.buttons |= e.buttons;
      int ex = e.lx - 128, ey = e.ly - 128, vx = pad.lx - 128, vy = pad.ly - 128;
      if (ex * ex + ey * ey > vx * vx + vy * vy) { pad.lx = e.lx; pad.ly = e.ly; }
      static int seen; if (!seen && (e.buttons || ex * ex + ey * ey > 60 * 60)) { seen = 1; dslog("controls: external controller on port %d", port); }
    }
  }
  uint32_t prev = g_buttons; g_buttons = pad.buttons;
  extern void pad_update(uint32_t, int, int); extern int pad_can_pause(void);
  { uint32_t sc = SCE_CTRL_LTRIGGER | SCE_CTRL_RTRIGGER | SCE_CTRL_SELECT;   // screenshot, also with the Options menu open
    if ((g_buttons & sc) == sc && (prev & sc) != sc) g_shot_requested = 1; }
  { uint32_t dc = SCE_CTRL_LTRIGGER | SCE_CTRL_RTRIGGER | SCE_CTRL_TRIANGLE;   // frame dump (diagnostics, gl.c)
    if (DS_VERBOSE && (g_buttons & dc) == dc && (prev & dc) != dc) { extern void gfx_request_dump(void); gfx_request_dump(); } }   // test builds only (1.03)
  // ---- Options menu: SELECT pressed and released alone opens it (SELECT combos keep working) ----
  extern int ov_is_open(void), ov_buttons(uint32_t, uint32_t); extern void ov_open(void);
  { uint32_t pr = g_buttons & ~prev; static int clean;
    if (pr & SCE_CTRL_SELECT) clean = !(g_buttons & ~SCE_CTRL_SELECT);
    else if ((g_buttons & SCE_CTRL_SELECT) && (pr & ~SCE_CTRL_SELECT)) clean = 0;
    if (!(g_buttons & SCE_CTRL_SELECT) && (prev & SCE_CTRL_SELECT) && clean && !ov_is_open()) {
      clean = 0;
      extern void pad_request_pause(void);
      if (pad_can_pause()) pad_request_pause();   // in play: the game is paused first
      ov_open(); g_pvis = 0; g_pdown = 0;
      pad_update(0, 128, 128); return;
    }
    if (ov_is_open()) { ov_buttons(g_buttons, pr); g_pvis = 0; g_pdown = 0; pad_update(0, 128, 128);
      if (!ov_is_open()) g_buttons |= SCE_CTRL_CIRCLE | SCE_CTRL_CROSS;   // the closing press is not used again
      return; }
  }
  extern void pad_request_pause(void), pad_set_physical(int); extern int pad_pointer_mode(void), pad_idle_in_run(void);
  uint32_t pressed = g_buttons & ~prev;
  int ax = pad.lx - 128, ay = pad.ly - 128;
  if (pressed || ax * ax + ay * ay > 50 * 50) pad_set_physical(1);
  if ((pressed & SCE_CTRL_START) && !(g_buttons & SCE_CTRL_SELECT) && pad_can_pause()) pad_request_pause();
  // Dialogs with YES / NO (same place in both, measured on build 14 screenshots: YES at game 82,254, NO at 238,254):
  //  - "Continue?" (button layout 0 during a run): START or x = YES, circle = NO; no pointer.
  //  - "Quit Game?" (opened from the pause menu by tapping Quit): x = YES, circle = NO.
  // Pause menu: START or circle = "Resume" (game 160,235); x shows the pointer on "Quit" (160,316).
  extern int pad_game_paused(void), pad_run_active(void), pad_layout(void);
  int cont = pad_run_active() && pad_layout() == 0;
  if (!pad_game_paused()) g_quit_dlg = 0;
  int sel = (g_buttons & SCE_CTRL_SELECT) != 0;
  if (cont && !sel) {
    if (pressed & (SCE_CTRL_START | SCE_CTRL_CROSS)) syn_tap(82, 254, "Continue: START / x = YES");
    else if (pressed & SCE_CTRL_CIRCLE) syn_tap(238, 254, "Continue: circle = NO");
  } else if (g_quit_dlg && !sel) {
    if (pressed & SCE_CTRL_CROSS) { syn_tap(82, 254, "Quit Game: x = YES"); g_quit_dlg = 0; }
    else if (pressed & SCE_CTRL_CIRCLE) { syn_tap(238, 254, "Quit Game: circle = NO"); g_quit_dlg = 0; }
  } else if ((pressed & (SCE_CTRL_START | SCE_CTRL_CIRCLE)) && !sel && pad_game_paused() && pad_run_active()) {
    syn_tap(160, 235, "START / circle = Resume"); g_pvis = 0;
  }
  pointer_update(pad_pointer_mode() && !cont && !g_quit_dlg && !sel, g_buttons, pressed, pad.lx, pad.ly);
  // stage results ("Touch Screen") and other gameplay screens without movement: x = tap on the screen
  { static int idle; idle = pad_idle_in_run() ? idle + 1 : 0;
    if (idle > 100 && (pressed & SCE_CTRL_CROSS)) syn_tap(160, 200, "x on a gameplay screen without movement"); }
  pad_update(g_buttons, pad.lx, pad.ly);
  // SELECT + R: next bezel (or none). (Build 12 and before: zoom on/off; the zoom is now always on in landscape,
  // the switch is kept in the code for the future portrait (tate) mode.)
  if ((g_buttons & SCE_CTRL_SELECT) && (pressed & SCE_CTRL_RTRIGGER) && !(g_buttons & SCE_CTRL_LTRIGGER)) {
    extern void gfx_bezel_next(void); extern int gfx_orient(void); if (!gfx_orient()) gfx_bezel_next();   // not in TATE
  }
  // SELECT + triangle (TATE): the Vita's own stick and d-pad turned with the screen or not; kept in options.txt.
  if ((g_buttons & SCE_CTRL_SELECT) && (pressed & SCE_CTRL_TRIANGLE) && gfx_orient()) {
    extern int ov_tate_rotate(void); extern void ov_set_tate_rotate(int), gfx_toast(const char *);
    int v = !ov_tate_rotate(); ov_set_tate_rotate(v);
    gfx_toast(v ? "TATE controls: rotated" : "TATE controls: not rotated");
    dslog("controls: TATE stick and d-pad %s (SELECT + triangle)", v ? "turned with the screen" : "not turned");
  }
  // SELECT + L: YOKO -> TATE 1 (Vita turned right, d-pad up) -> TATE 2 (turned left) -> YOKO; kept in orient.txt.
  if ((g_buttons & SCE_CTRL_SELECT) && (pressed & SCE_CTRL_LTRIGGER) && !(g_buttons & SCE_CTRL_RTRIGGER)) {
    extern int gfx_orient(void); extern void gfx_set_orient(int), gfx_toast(const char *);
    int o = (gfx_orient() + 1) % 3; gfx_set_orient(o); orient_save(o);
    { extern void pad_orient_changed(void); pad_orient_changed(); }
    static const char *names[3] = {"YOKO", "TATE 1", "TATE 2"};
    gfx_toast(names[o]);
    { extern int ov_tate_rotate(void); dslog("screen: %s%s", names[o], !o ? "" : ov_tate_rotate() ? " (Vita stick and d-pad turned with the screen)" : " (Vita stick and d-pad not turned)"); }
  }
}
int input_take_shot_request(void) { int r = g_shot_requested; g_shot_requested = 0; return r; }
void input_announce_controller(void) {}
int ui_cursor_visible(void);

void input_init(void) {
  zoom_load(); orient_load(); { extern void ov_init(void); ov_init(); }
  Class_t *O = g_cls_NSObject;
  C_Set = objc_class_new("NSSet", O, sizeof(Set)); objc_class_new("NSMutableSet", C_Set, sizeof(Set));
  class_add(C_Set, "anyObject", Set_any); class_add(C_Set, "count", Set_count); class_add(C_Set, "allObjects", Set_all);
  class_add(C_Set, "containsObject:", Set_contains); class_add(C_Set, "member:", Set_contains);
  class_add(C_Set, "countByEnumeratingWithState:objects:count:", Set_enum); class_add(C_Set, "dealloc", Set_dealloc);
  class_add_meta(C_Set, "set", Set_newAuto); class_add(C_Set, "addObject:", Set_addObj);
  C_Touch = objc_class_new("UITouch", O, sizeof(Touch));
  class_add(C_Touch, "locationInView:", Touch_loc); class_add(C_Touch, "previousLocationInView:", Touch_prev);
  class_add(C_Touch, "phase", Touch_phase); class_add(C_Touch, "tapCount", Touch_taps);
  class_add(C_Touch, "timestamp", Touch_ts); class_add(C_Touch, "view", Touch_view);
  C_Event = objc_class_new("UIEvent", O, sizeof(Event));
  class_add(C_Event, "allTouches", Event_all); class_add(C_Event, "touchesForView:", Event_forView);
  sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG);
}
