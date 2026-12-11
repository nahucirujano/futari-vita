// Physical controls for Mushihimesama Futari (arcade pad bits + arcade movement), injected at the game's own input
// getters. Same design as Bug Princess (pad.c of that port); addresses of Futari 1.0.4 (disassembly, stage 4):
//  - Pad words per player: held 0x98e9b0, pressed 0x98ea34 (= held & ~previous, 0xd4b2), auto-repeat 0x98ea3c.
//    Getters: 0xc82c (held), 0xc83c (pressed; +[GameMain MainLoop] tests 0x200 = PAUSE at 0x22374), 0xc84c (repeat).
//    Bits: 0x10 = A (Shot; holding it = Focused Shot), 0x20 = B (Bomb), 0x40 = C (Rapid Shot: fires every other frame,
//    0x43f18), 0x80 = Shot Change (touch icon; Switch / Hold Down / Double Tap option at +0xba of the options object),
//    0x100 = Shot ON/OFF, 0x200 = PAUSE.
//  - Movement: the player update (0x433f4, player state at [sp, #0x18]) reads the finger drag with the getters 0xc80c
//    (dx, 0x98ea2c) and 0xc81c (dy, 0x98ea30) at 0x43958 / 0x4395e and divides it by a sensitivity (100, 120 or 133,
//    int behind the slot 0x302e40 = the Screen Size option). It keeps the arcade speed in state+0x18 (towards Shot speed +0x1c or Focused speed
//    +0x20, 0x4409c). A second reading (0x43e0a / 0x43e10) only tilts the ship sprite; a third one (0x4622a) is left alone.
// So a held direction is sent as a drag of exactly "current arcade speed" per frame (diagonals x 2896/4096), as in
// Bug Princess: arcade speeds and acceleration, slower while focused, and the touch screen keeps working.
#include <string.h>
#include <stdio.h>
#include <psp2/ctrl.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/io/fcntl.h>
#include <kubridge.h>
#include "objc.h"

#define G(a) (g_base + (a) - g_vmbase)
#define G32(a) (*(volatile int32_t *)G(a))

// ---- state written by input.c every frame ----
static uint32_t g_frame;               // input frames
static uint32_t g_play_tick = 0x80000000u;   // last frame the movement code ran (= gameplay, not paused)
static uint32_t g_held, g_trig;        // game pad bits from the Vita buttons (gameplay only)
static int g_dirx, g_diry;             // -1, 0, 1
static int32_t g_last_dx, g_last_dy;
static int32_t g_ship_shot_speed;
static uint8_t *g_oc_obj; static uint16_t g_oc_default; static int g_oc_valid;   // Shot Change flag (+0xbe)
int pad_run_active(void);
static int g_autoshot; void pad_set_autoshot(int on);   // g_last_dx/dy: drag added this frame (also given to the ship tilt reader)
int pad_in_play(void) { return g_frame - g_play_tick < 4; }
// Game state read from Futari's own globals (pause handling in +[GameMain MainLoop] at 0x22339):
//  - pause flag: int behind the pointer slot 0x302dec (0x98e87c; 0 = running, 1 = paused, 2 = ?; 0x24ae8 pauses,
//    0x2483c resumes)
//  - touch-button layout: byte at 0x877f74 (set by 0x23cb4 and 0x230c8; copied to the halfword 0x98ea20 of the input
//    module by 0xc7f8). 0x242c0 sets 4 (as Bug Princess: 4 = a run?), 0x2430c sets 0. To be confirmed with the log.
static int game_paused(void) {
  if (!PAD_READY) return 0;
  volatile int32_t *p = (volatile int32_t *)(uintptr_t)*(volatile uint32_t *)G(0x302dec);
  return p ? *p : 0;
}
static int game_layout(void) { return PAD_READY ? *(volatile uint8_t *)G(0x877f74) : 2; }
int pad_game_paused(void);
static int game_buttons_on(void) { return PAD_READY ? *(volatile uint16_t *)G(0x98ea20) : 0; }   // log only
// A run is in progress (from the first stage to the end of the game, deaths and stage results included) and not paused.
// Zoom (and later the bezel) stays for the whole run: play, pause, deaths, stage results, continue, Game Over and
// epilogue; it goes away only back in the menus (layout 2). (Build 10: pause, continue and Game Over without zoom.)
// Layouts seen: 2 = menus, 4 = run, 1 = epilogue, 0 = Continue / Game Over (build 11 log; 0 is also possible before
// any run, so it only counts after a run started). The run ends when the menus (2) come back.
int pad_run_active(void) {
  static int in_run;
  int l = game_layout();
  if (l == 4 || l == 1) in_run = 1; else if (l == 2) in_run = 0;
  return pad_in_play() || in_run;
}
int pad_can_pause(void) { return pad_in_play() || (game_layout() == 4 && !game_paused()); }
static void log_state_changes(void) {
  static int last = -1; static int n;
  int st = game_layout() | game_paused() << 8 | (game_buttons_on() ? 1 : 0) << 16 | pad_in_play() << 17;
  if (st != last && n < 200) { n++; last = st;
    dslog("game state: button layout %d, paused %d, input layout %s, player moving %s -> zoom %s", st & 0xff, (st >> 8) & 0xff,
          st & 0x10000 ? "set" : "0", st & 0x20000 ? "yes" : "no", pad_run_active() ? "on" : "off"); }
}

// ---- physical controls vs touch screen ----
// While the physical controls are used, the game's touch icons are hidden. Futari keeps 8 touch-icon records of
// 0x28 bytes at 0x877f50 + i * 0x28 (made by 0x22e84(i, enabled, x, y, w, h, ...)); the halfword +0x2c is "enabled"
// and 0x23868 draws the icon only when it is not 0. 0xc85c(i, v) copies it into two halfword arrays of the input
// module, 0x98ea50[i] (1P) and 0x98ea60[i] (2P), used for the touches (0xcb3c) and by some icons (getter 0xcb1c).
// Hiding = clearing the three during play; the values are kept and put back when the touch screen is used again
// (first touch) and outside play (pause, so its screen works as before).
// (1o/1p cleared the touch area size at 0x98ea00 instead: the icons stayed on screen.)
static int g_physical = 1;
static uint8_t g_hidden_mask; static uint16_t g_icon_en[8][3];
void pad_set_focus_delay(int arcade);
void pad_set_physical(int p) {
  if (p == g_physical) return;
  g_physical = p; dslog("controls: %s", p ? "physical (touch icons hidden)" : "touch screen (touch icons shown)");
  // 1.02: in TATE the Focused Shot delay follows what is used: buttons = arcade (16 frames), touch screen = iOS.
  extern int gfx_orient(void); if (gfx_orient()) pad_set_focus_delay(p);
}
int pad_physical(void) { return g_physical; }
static volatile uint16_t *icon_flag(int i, int k) {   // k = 0: record +0x2c, 1: 0x98ea50[i], 2: 0x98ea60[i]
  return k == 0 ? (volatile uint16_t *)G(0x877f7c + i * 0x28) : (volatile uint16_t *)G(k == 1 ? 0x98ea50 + i * 2 : 0x98ea60 + i * 2);
}
static void icons_update(void) {
  if (!PAD_READY) return;
  int play = game_layout() == 4 && !game_paused();
  extern int gfx_orient(void);
  // (up to 1.01: not in TATE. 1.02: also in TATE, for controllers and the turned d-pad/stick; the first touch brings
  // the icons back, as in YOKO)
  int phys = g_physical; (void)gfx_orient;
  static int last_layout = -1; int lay = game_layout();
  if (lay != last_layout) { last_layout = lay; g_hidden_mask = 0; }   // the game made new icons for this layout
  if (phys && play) {
    for (int i = 0; i < 8; i++) {
      int on = 0; for (int k = 0; k < 3; k++) if (*icon_flag(i, k)) on = 1;
      if (!on) continue;
      for (int k = 0; k < 3; k++) { uint16_t v = *icon_flag(i, k); if (v) g_icon_en[i][k] = v; *icon_flag(i, k) = 0; }
      g_hidden_mask |= 1 << i;
    }
  } else if (g_hidden_mask) {
    for (int i = 0; i < 8; i++) if (g_hidden_mask & (1 << i))
      for (int k = 0; k < 3; k++) if (!*icon_flag(i, k)) *icon_flag(i, k) = g_icon_en[i][k];
    g_hidden_mask = 0;
  }
  static uint8_t logged; if (g_hidden_mask != logged) { logged = g_hidden_mask; dslog("controls: touch icons hidden mask %#x", logged); }
}
int pad_game_paused(void) { return game_layout() == 4 && game_paused(); }
int pad_layout(void) { return game_layout(); }
// Menus (and pause, Continue, Game Over, epilogue): the physical controls drive an on-screen pointer (input.c).
int pad_pointer_mode(void) { extern int gfx_orient(void); return !gfx_orient() && !pad_in_play() && !(game_layout() == 4 && !game_paused()); }
// Gameplay screens without movement and without a menu (stage results "Touch Screen", deaths, stage intro).
int pad_idle_in_run(void) { return game_layout() == 4 && !game_paused() && !pad_in_play(); }
static int g_pause_req;
void pad_request_pause(void) { g_pause_req = 2; }

// SELECT + L (YOKO <-> TATE): Auto Shot off and the Shot Change state back to its value at the start of the run. In
// YOKO the touch icons are hidden, so a Focused Shot locked from touch play could not be undone (Bug Princess, build 19).
// Auto Shot follows the screen: ON in TATE (touch play, as on the iPhone, where the game's own Shot OFF option still
// works), OFF in YOKO (physical buttons). The Auto Shot button still toggles it in both.
void pad_set_focus_delay(int arcade);
void pad_orient_changed(void) {
  extern int gfx_orient(void);
  pad_set_autoshot(gfx_orient() ? 1 : 0);
  pad_set_focus_delay(!gfx_orient() || g_physical);   // YOKO: arcade; TATE: arcade with buttons, iOS with touch
  if (PAD_READY && g_oc_valid && g_oc_obj) *(volatile uint16_t *)(g_oc_obj + 0xbe) = g_oc_default;
  dslog("controls: orientation changed -> Auto Shot %s, Shot Change reset%s", g_autoshot ? "on" : "off", g_oc_valid ? "" : " (no run yet)");
}
// called by input.c once per frame
void pad_update(uint32_t buttons, int lx, int ly) {
  static uint32_t prev_held, prev_buttons;
  g_frame++;
  log_state_changes();
  int dx = 0, dy = 0, src = 0;
  uint32_t dpad = buttons & (SCE_CTRL_LEFT | SCE_CTRL_RIGHT | SCE_CTRL_UP | SCE_CTRL_DOWN);
  if (dpad) {                      // the d-pad has priority over the stick
    src = 1;
    if (buttons & SCE_CTRL_LEFT) dx = -1; else if (buttons & SCE_CTRL_RIGHT) dx = 1;
    if (buttons & SCE_CTRL_UP) dy = -1; else if (buttons & SCE_CTRL_DOWN) dy = 1;
  } else {                         // stick: 8 directions by angle (45 degree sectors), round dead zone
    int ax = lx - 128, ay = ly - 128, aax = ax < 0 ? -ax : ax, aay = ay < 0 ? -ay : ay;
    if (ax * ax + ay * ay > 56 * 56) {
      src = 2;
      if (aax * 1000 > aay * 414) dx = ax < 0 ? -1 : 1;   // tan(22.5) = 0.414
      if (aay * 1000 > aax * 414) dy = ay < 0 ? -1 : 1;
    }
  }
  if (dx != g_dirx || dy != g_diry) { static int n; if (n < 40) { n++;
    dslogv("controls: direction %+d,%+d (%s, stick %d,%d)", dx, dy, src == 1 ? "d-pad" : src == 2 ? "stick" : "released", lx, ly); } }
  g_dirx = dx; g_diry = dy;
  uint32_t h = 0;
  // Buttons from the Options menu (overlay.c, options.txt). Defaults: x Shot, o Bomb, [] Rapid Shot, /\ Auto Shot,
  // R Shot Change.
  extern uint32_t ov_btn(int);
  // Shot (A): sent as is (pressed edge = burst, held = Focused Shot after the game's own delay; see focus_delay_write).
  if (buttons & ov_btn(0)) h |= 0x10;
  if (buttons & ov_btn(1)) h |= 0x20;   // Bomb
  if (buttons & ov_btn(2)) h |= 0x40;   // Rapid Shot (the game's C)
  // Shot Change: only with Auto Shot on (user, 1p: with Auto Shot off it left a Focused Shot locked; see pad_set_autoshot)
  if ((buttons & ov_btn(4)) && g_autoshot) h |= 0x80;
  // Auto Shot on/off (the iOS automatic Rapid Shot), for tired fingers; no on-screen notice, not saved.
  { uint32_t ab = ov_btn(3);
    if (ab && (buttons & ab) && !(prev_buttons & ab) && !(buttons & SCE_CTRL_SELECT) && pad_in_play()) pad_set_autoshot(!g_autoshot); }
  if (buttons & SCE_CTRL_SELECT) h = 0;          // SELECT combos are for the port
  // "pressed this frame" edges are kept until the game has run a frame: with more input polls than game frames, an
  // edge seen by one poll was overwritten by the next one (short Rapid Shot presses could be lost).
  { extern volatile uint32_t g_mainloop_count; static uint32_t trig_ml;
    uint32_t e = h & ~prev_held;
    if (g_mainloop_count != trig_ml) { trig_ml = g_mainloop_count; g_trig = e; } else g_trig |= e; }
  g_held = h; prev_held = h; prev_buttons = buttons;
  // START = the game's own PAUSE button (bit 0x200 of the pressed word, read by +[GameMain MainLoop] at 0x22374);
  // works with the icon hidden. Before: a synthetic tap on the icon.
  if (g_pause_req > 0) { g_trig |= 0x200; g_pause_req--; }
  icons_update();
  // Input lag measurement (stage 5): for a new press of a direction during play (nothing held before), the time from
  // this poll to the vblank where the frame with the game's answer is first on the screen. The poll runs right after
  // a frame was handed to vitaGL (swap number g_swaps); the next +[GameMain MainLoop] moves the ship and draws it, so
  // the answer is frame g_swaps + 1. gl.c reads the number of the frame on the screen from a marker pixel painted in
  // every frame. Not included: the time between the physical press and this poll (0-16.7 ms, the same in all modes).
  { extern volatile uint32_t g_swaps, g_shown, g_mk_bad, g_mk_good; extern volatile uint64_t g_show_t[64];
    extern volatile int g_mk_valid; extern int g_fd_mode; extern uint32_t g_n_pace_to, g_n_paced, g_n_free, g_n_late, g_n_repace;
    static const char *const fdn[3] = {"1V", "2V", "3V"};
    static int prev_dir, pend; static uint32_t want, nlog, nwarn, cnt[8], nsum; static uint64_t t0, last_rep; static int32_t q0;
    static double sum;
    uint64_t now = sceKernelGetProcessTimeWide();
    int dir = (g_dirx || g_diry);
    if (dir && !prev_dir && !pend && pad_in_play() && g_mk_valid) {
      pend = 1; want = g_swaps + 1; t0 = now;
      q0 = (int32_t)(g_swaps - g_shown);   // our frames handed over but not yet on the screen
    }
    prev_dir = dir;
    if (pend && (int32_t)(g_shown - want) >= 0) {
      pend = 0;
      int32_t late = (int32_t)(g_shown - want);
      if (late < 60) {
        double ms = (int64_t)(g_show_t[want & 63] - t0) / 1000.0;
        int fr = (int)(ms / 16.683 + 0.5); cnt[fr < 0 ? 0 : fr > 7 ? 7 : fr]++; sum += ms; nsum++;
        if (nlog++ < 300) dslog("input lag (%s): direction pressed -> ship moved on the screen in %.1f ms (%.2f frames of 16.7 ms); "
                                "frames waiting for the display at the press: %d", fdn[g_fd_mode], ms, ms / 16.683, (int)q0);
      } else if (nwarn++ < 20) dslog("[warning] input lag: measurement dropped (frame %u already %d frames gone from the screen)", (unsigned)want, (int)late);
    } else if (pend && now - t0 > 1000000) {   // never stays silent
      pend = 0;
      if (nwarn++ < 20) dslog("[warning] input lag: the answer frame %u did not reach the screen in 1 s (handed over %u, on screen %u, marker %s)",
                              (unsigned)want, (unsigned)g_swaps, (unsigned)g_shown, g_mk_valid ? "read" : "not read");
    }
    if (now - last_rep > 5000000) {   // summary, every 5 s
      last_rep = now;
      dslogv("input lag summary (%s): %u presses, average %.1f ms; in frames 0:%u 1:%u 2:%u 3:%u 4:%u 5+:%u | frames handed over %u, on screen %u, "
            "waiting now %d | marker read %u, not read %u | frames paced %u, free %u (late %u, paced again %u), waits over 50 ms %u",
            fdn[g_fd_mode], (unsigned)nsum, nsum ? sum / nsum : 0.0, (unsigned)cnt[0], (unsigned)cnt[1], (unsigned)cnt[2], (unsigned)cnt[3], (unsigned)cnt[4],
            (unsigned)(cnt[5] + cnt[6] + cnt[7]), (unsigned)g_swaps, (unsigned)g_shown, (int)(g_swaps - g_shown),
            (unsigned)g_mk_good, (unsigned)g_mk_bad, (unsigned)g_n_paced, (unsigned)g_n_free, (unsigned)g_n_late, (unsigned)g_n_repace, (unsigned)g_n_pace_to);
    } }
}

// ---- replacements for the game's getters (reached through ARM thunks + realign_call) ----
uint32_t pad_held_c(int idx) {
  uint32_t v = (uint32_t)G32(0x98e9b0 + idx * 4);
  return idx == 0 && pad_in_play() ? v | g_held : v;
}
uint32_t pad_trig_c(int idx) {
  uint32_t v = (uint32_t)G32(0x98ea34 + idx * 4);
  if (idx != 0) return v;
  return v | (pad_in_play() ? g_trig : 0) | (g_trig & 0x200);   // START works also while Reco is not moving
}
// The divisor of the finger drag (0x4393a: "movw/movt r4, #0x2bf4fa; add r4, pc" at 0x43942 -> slot 0x302e40 ->
// int 0x35ba24): 1 -> 120, 2 -> 133, else 100. It is the Screen Size option (SMALL / MEDIUM / LARGE = the zoom of the
// playfield on the iPhone screen, x1.00 / x1.20 / x1.33): the drag of a finger in screen pixels is turned into game
// pixels. (Builds 1o-1t read the slot 0x303440 by an addition mistake -> always 100: with LARGE the ship moved at
// 100/133 = 0.752 of its speed, measured on the Vita in 1t.)
static int sens_scale(void) {
  if (!PAD_READY) return 100;
  volatile int32_t *p = (volatile int32_t *)(uintptr_t)*(volatile uint32_t *)G(0x302e40);
  int v = p ? *p : 0;
  return v == 1 ? 120 : v == 2 ? 133 : 100;
}
// The player update halves the finger drag when the game's device class is not 0 (0x43964: "bl 0x2c3d8; cmp r0, #0;
// movgt r1, #1; asr r4, r1"): 0x2c3d8 caches 0 = iPhone, 1 = Retina iPhone, 2 = iPad at 0x8b1a38 (3 = not decided).
// 1s log: 0 (not halved). Only logged.
static int drag_halved(void) { int v = *(volatile int32_t *)G(0x8b1a38); return v == 1 || v == 2; }
static int32_t drag_for(int dir, int other, int32_t speed) {
  if (!dir) return 0;
  // wanted movement in 16.16 game pixels: speed (1/16 px) x the arcade's sine table (4096 straight, 2896 diagonal)
  int64_t t = (int64_t)speed * (other ? 2896 : 4096), sc = sens_scale();
  // The game does "drag * 100 / divisor" with an integer division that truncates towards 0: the smallest drag whose
  // result is exactly t is ceil(t * divisor / 100) (since divisor >= 100, the result is t, not t + 1).
  int64_t d = (t * sc + 99) / 100;
  return (int32_t)(dir < 0 ? -d : d);
}
int32_t pad_dx_c(uint8_t *state, uint32_t lr) {
  int32_t v = G32(0x98ea2c);
  uint32_t site = GAMEADDR(lr);
  if (site == 0x4395d) {            // player update (0x433f4): gameplay frame
    g_play_tick = g_frame;
    int32_t speed = *(int32_t *)(state + 0x18);
    g_ship_shot_speed = *(int32_t *)(state + 0x1c);
    // Shot Change state of the player (halfword +0xbe of the options object at state+0x50, getter 0x54360; 1 at
    // start, 0x54724): its value at the start of each run is kept, to restore it when the screen orientation changes.
    { uint8_t *o = *(uint8_t **)(state + 0x50); static int run_seen;
      int run = pad_run_active();
      if (o && run && !run_seen) { g_oc_obj = o; g_oc_default = *(volatile uint16_t *)(o + 0xbe); g_oc_valid = 1;
        dslogv("controls: Shot Change state at run start %u", g_oc_default); }
      if (o) g_oc_obj = o;
      run_seen = run; }
    g_last_dx = drag_for(g_dirx, g_diry, speed); g_last_dy = -drag_for(g_diry, g_dirx, speed);   // the game's drag Y is inverted (build 7: up/down swapped)
    static int logged; if (!logged && (g_dirx || g_diry)) { logged = 1;
      dslog("controls: physical movement active (arcade speed %d/16 px per frame, sensitivity %d, drag halved by the game: %s)",
            speed, sens_scale(), drag_halved() ? "yes" : "no"); }
    // Measurement of each crossing (user, 1r/1s: Reco Normal crossed the screen in ~3 s / 5 s against ~2 s / 4 s on the
    // Xbox 360; the 1s average mixed directions). A crossing = a horizontal direction held without a vertical one, from
    // the press until it is released, reversed or the ship stops (border). Logged: player x (state+4, 16.16) travelled,
    // game frames (+[GameMain MainLoop] calls), player updates (calls of this site), drag injected, and frames where the
    // ship moved less than the injected drag. Expected for Reco Normal: 2.5 px per update (1.25 with Focused).
    { static int dir; static int32_t x0, lastx, prev_injd, spd0; static uint32_t ml0, upd, still, short_upd; static int64_t inj;
      extern volatile uint32_t g_mainloop_count;
      int32_t x = *(int32_t *)(state + 4);   // position after the previous update (this site runs before this update moves it)
      if (dir && upd) {
        int32_t moved = x - lastx;
        if (moved == 0) still++; else still = 0;
        if ((moved < 0 ? -moved : moved) + 64 < (prev_injd < 0 ? -prev_injd : prev_injd)) short_upd++;
      }
      int want = (g_dirx && !g_diry) ? g_dirx : 0;
      if (dir && (want != dir || still >= 3)) {
        uint32_t frames = g_mainloop_count - ml0; int32_t dist = x - x0; if (dist < 0) dist = -dist;
        if (upd >= 10) dslogv("controls: crossing %s: %.2f px in %u game frames / %u player updates = %.3f px per update, %.3f px per "
                             "frame; injected %.3f px per update (speed at start %d/16 = %.3f); updates that moved less than "
                             "injected: %u%s", dir > 0 ? "right" : "left", dist / 65536.0, frames, upd, dist / 65536.0 / upd,
                             frames ? dist / 65536.0 / frames : 0.0, (double)inj / 65536.0 / upd, spd0, spd0 / 16.0, short_upd,
                             still >= 3 ? " (stopped at the border)" : "");
        dir = 0;
      }
      if (!dir && want && still < 3) { dir = want; x0 = x; ml0 = g_mainloop_count; upd = 0; still = 0; short_upd = 0; inj = 0; spd0 = speed; }
      if (!want) still = 0;
      if (dir) { prev_injd = (int32_t)(((int64_t)g_last_dx * 100) / sens_scale()); inj += prev_injd < 0 ? -prev_injd : prev_injd; upd++; }
      lastx = x; }
    return v + g_last_dx;
  }
  if (site == 0x43e0f) return v + (pad_in_play() ? g_last_dx : 0);   // ship tilt
  return v;
}
int32_t pad_dy_c(uint8_t *state, uint32_t lr) {
  int32_t v = G32(0x98ea30);
  uint32_t site = GAMEADDR(lr);
  if (site == 0x43963) return v + (pad_in_play() ? g_last_dy : 0);
  if (site == 0x43e15) return v + (pad_in_play() ? g_last_dy : 0);   // ship tilt
  return v;
}

__asm__(
  ".arm\n .align 2\n"
  ".global pad_th_held\n pad_th_held:\n  ldr r12, =pad_held_c\n  b realign_call\n"
  ".global pad_th_trig\n pad_th_trig:\n  ldr r12, =pad_trig_c\n  b realign_call\n"
  // the player state is the caller's [sp, #0x18] (only used for the call site 0x43958, inside 0x433f4)
  ".global pad_th_dx\n pad_th_dx:\n  ldr r0, [sp, #0x18]\n  mov r1, lr\n  ldr r12, =pad_dx_c\n  b realign_call\n"
  ".global pad_th_dy\n pad_th_dy:\n  ldr r0, [sp, #0x18]\n  mov r1, lr\n  ldr r12, =pad_dy_c\n  b realign_call\n"
  ".ltorg\n .thumb\n");
void pad_th_held(void), pad_th_trig(void), pad_th_dx(void), pad_th_dy(void);

// Replaces a 16-byte getter with "ldr.w pc, [pc, #0]; .word target" (target in ARM state).
static int hook(uint32_t addr, void *target, const uint8_t *expect, int n) {
  uint8_t *p = (uint8_t *)G(addr);
  if (memcmp(p, expect, n)) { dslog("[warning] controls: unexpected code at game+%#x, hook not installed", addr); return 0; }
  static const uint8_t ldrpc[4] = {0xdf, 0xf8, 0x00, 0xf0};
  memcpy(p, ldrpc, 4); uint32_t t = (uint32_t)(uintptr_t)target; memcpy(p + 4, &t, 4);
  return 1;
}
// ---- auto shot ----
// iOS fires on its own: unless the Shot OFF state (+0xbc of the options object, getter 0x5434c) is set, the player
// update ORs 0x40 (C = Rapid Shot) into the pressed and held words: "orr.w sl, r4, #0x40" at 0x43e6a and
// "orr.w fp, r5, #0x40" at 0x43e6e. Turning auto shot off rewrites both immediates to 0 (a plain copy); everything
// else, including Shot ON/OFF and Shot Change, is untouched. With it off, the player fires with the buttons.
#define AUTOSHOT_FILE GAME_DIR "/autoshot.txt"
// g_autoshot (declared above): off at every start (physical controls)
static const uint32_t autoshot_sites[2] = {0x43e6a, 0x43e6e};
static int autoshot_write(int on) {
  if (!PAD_READY) return 0;
  for (int i = 0; i < 2; i++) {
    uint8_t *p = (uint8_t *)G(autoshot_sites[i]);
    if (p[0] != 0x44 + i || p[1] != 0xf0 || p[3] != 0x0a + i || (p[2] != 0x40 && p[2] != 0x00)) {
      dslog("[warning] auto shot: unexpected code at game+%#x, left as is", autoshot_sites[i]); return 0; }
  }
  for (int i = 0; i < 2; i++) ((uint8_t *)G(autoshot_sites[i]))[2] = on ? 0x40 : 0x00;
  return 1;
}
// ---- Focused Shot delay (arcade) ----
// Holding A turns the shot into the Focused Shot when the counter +0x9d of the player runs out (0x43fe6). The Xbox 360
// version (the arcade 1.5 code, reco_normal.xex 0x8814cd14) reloads it with 16 every frame A is up, so a tap gives the
// normal burst and the Focused Shot starts after 16 frames of holding. The iOS version reloads it with 0 (0x440d2:
// "movs r0, #0; strb.w r0, [r1, #0x9c]; strb.w r0, [r1, #0x9d]"): Focused at once, because on the iPhone A only comes
// from the Shot Change icon. Arcade mode rewrites it as "movs r0, #16; strb.w r5, [r1, #0x9c]; strb.w r0, [r1, #0x9d]"
// (r5 = held & 0x10 = 0 on this path, the only branch here is "ands r5, fp, #0x10; beq" at 0x43fea).
// YOKO = arcade. TATE (1.02): arcade while buttons are used, iOS while the touch screen is used (as on the iPhone).
static const uint8_t focus_ios[6] = {0x00, 0x20, 0x81, 0xf8, 0x9c, 0x00}, focus_arc[6] = {0x10, 0x20, 0x81, 0xf8, 0x9c, 0x50};
static int focus_delay_write(int arcade) {
  if (!PAD_READY) return 0;
  uint8_t *p = (uint8_t *)G(0x440d2);
  if (memcmp(p, focus_ios, 6) && memcmp(p, focus_arc, 6)) { dslog("[warning] focus delay: unexpected code at game+0x440d2, left as is"); return 0; }
  memcpy(p, arcade ? focus_arc : focus_ios, 6);
  return 1;
}
void pad_set_focus_delay(int arcade) {
  if (!focus_delay_write(arcade)) return;
  kuKernelFlushCaches((void *)G(0x440d2), 6);
  dslog("focus delay: %s", arcade ? "arcade (16 frames)" : "iOS (none)");
}
int pad_autoshot_on(void) { return g_autoshot; }
void pad_set_autoshot(int on) {   // at run time (triangle): patch and flush; not saved
  if (!autoshot_write(on)) return;
  for (int i = 0; i < 2; i++) kuKernelFlushCaches((void *)G(autoshot_sites[i]), 4);
  g_autoshot = on;
  // Auto Shot off: Shot Change back to the normal shot (flag +0xbe = 1, its value at the start of a run, 0x54724), so
  // no Focused Shot is left locked (R only works with Auto Shot on).
  if (!on && g_oc_obj) *(volatile uint16_t *)(g_oc_obj + 0xbe) = 1;
  dslog("auto shot: %s", on ? "on" : "off");
}
void pad_patch_code(void) {   // called by the loader before the instruction cache is flushed
  if (!PAD_READY) { dslog("controls: physical controls not ready for Futari yet (stage 4): touch screen only"); return; }
  // original bytes of each getter in Futari 1.0.4 (checked before patching)
  static const uint8_t dx[16] = {0x42,0xf2,0x14,0x20,0xc0,0xf2,0x98,0x00,0x78,0x44,0x00,0x68,0x70,0x47,0x00,0xbf};
  static const uint8_t dy[16] = {0x42,0xf2,0x08,0x20,0xc0,0xf2,0x98,0x00,0x78,0x44,0x00,0x68,0x70,0x47,0x00,0xbf};
  static const uint8_t ph[16] = {0x42,0xf2,0x78,0x11,0xc0,0xf2,0x98,0x01,0x79,0x44,0x51,0xf8,0x20,0x00,0x70,0x47};
  static const uint8_t pp[16] = {0x42,0xf2,0xec,0x11,0xc0,0xf2,0x98,0x01,0x79,0x44,0x51,0xf8,0x20,0x00,0x70,0x47};
  int ok = hook(0xc80c, pad_th_dx, dx, 16) + hook(0xc81c, pad_th_dy, dy, 16) +
           hook(0xc82c, pad_th_held, ph, 16) + hook(0xc83c, pad_th_trig, pp, 16);
  sceIoRemove(AUTOSHOT_FILE);   // (builds 9-13 saved it; now always off at start)
  // off in YOKO, on in TATE (touch play, as on the iPhone); input_init has already read the orientation
  { extern int gfx_orient(void); g_autoshot = gfx_orient() ? 1 : 0;
    if (autoshot_write(g_autoshot)) dslog("auto shot: %s at start (Auto Shot button to change)", g_autoshot ? "on" : "off"); }
  { extern int gfx_orient(void); int arc = !gfx_orient() || g_physical;
    if (focus_delay_write(arc)) dslog("focus delay: %s at start", arc ? "arcade (16 frames)" : "iOS (none)"); }
  dslog("controls: %d of 4 input hooks installed (d-pad/stick move, buttons from the Options menu)", ok);
}
