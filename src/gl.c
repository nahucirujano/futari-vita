#include <psp2/display.h>
#include <stdarg.h>
// OpenGL ES 1.1 (iOS) -> vitaGL bridge.
// The game's "screen" framebuffer (the one EAGL attaches to the layer) is redirected to vitaGL's
// framebuffer 0, and viewport/scissor are scaled to centre the game image on 960x544.
#include <vitaGL.h>
#include <string.h>
#include <math.h>
#include <stdlib.h>
#include <math.h>
#include <stdio.h>
#include <psp2/kernel/sysmem.h>
#include <kubridge.h>
#include <psp2/io/stat.h>
#include <psp2/io/fcntl.h>
#include "ds.h"
#include "gfx.h"

static int g_gl_ready;
struct VP { GLint sz; GLenum ty; GLsizei st; const void *p; }; static struct VP g_vp_[3];   // the game's vertex, color, texcoord
static GLuint g_fbB;   // FBO where the game composes the 480x320 screen
static float g_pf_x0 = 27, g_pf_x1 = 453;
static float g_skip_r[4], g_skip_dx; static unsigned g_skip_frame, g_frame_no = 100;
// tap on the moved SKIP button -> original button position (480x320 game coordinates)
// ---- CPU at 444 MHz only while loading ----
// Stage loads spend 0.5–0.8 s per texture in the game's own loader (measured).
// 444 MHz is an official Vita clock speed (no plugins). It is raised when the main thread stops producing
// frames (>60 ms) or when a large texture is uploaded, and goes back to the base speed 0.5 s later.
// If the base speed is already >=444 (user overclock), nothing is changed.
#include <psp2/power.h>
static volatile uint64_t g_boost_until; static int g_cpu_play;
static volatile int g_clock_reapply;   // set after the Vita wakes up: the clock thread sets the speed again
void gfx_clock_reapply(void) { g_clock_reapply = 1; }
void gfx_boost_hint(void) { g_boost_until = sceKernelGetProcessTimeWide() + 500000; }
static int clock_thread(SceSize n, void *p) {
  int base = scePowerGetArmClockFrequency();
  dslog("CPU clock at start: %d MHz%s", base, base >= 444 ? " (>=444: load boost disabled)" : "");
  if (base >= 444) return sceKernelExitDeleteThread(0);
  unsigned last = g_frame_no; uint64_t last_t = sceKernelGetProcessTimeWide(), b0 = 0; int boosted = 0;
  for (;;) {
    sceKernelDelayThread(20000);
    uint64_t now = sceKernelGetProcessTimeWide();
    if (g_frame_no != last) { last = g_frame_no; last_t = now; }
    else if (now - last_t > 60000 && now - last_t < 6000000) g_boost_until = now + 500000;   // main thread stalled (loading)
    // Build 2b (test): also 444 MHz during gameplay. Build 2a at 333 MHz: our work 17-20 ms per frame in stages 4-5.
    extern int pad_in_play(void);
    int play = pad_in_play();
    if (play != g_cpu_play) { g_cpu_play = play; dslog("CPU: %d MHz (%s)", play ? 444 : base, play ? "gameplay" : "menus"); }
    int want = now < g_boost_until || play;
    int again = g_clock_reapply; if (again) { g_clock_reapply = 0; boosted = !want; }   // the Vita woke up at its default speed
    if (want != boosted) {
      int r = scePowerSetArmClockFrequency(want ? 444 : base); boosted = want;
      if (again) dslog("CPU: %d MHz set again after waking up (%08x)", want ? 444 : base, r);
      if (want) b0 = now;
      else if (!g_cpu_play) dslogv("[CPU-bound] load boost: CPU at 444 MHz for %.0f ms, back to %d MHz (%08x) [CPU-bound: game decompressor on the loader thread]",
                 (now - b0) / 1000.0, base, r);
    }
  }
  return 0;
}
void gfx_boost_start(void) {
  SceUID t = sceKernelCreateThread("mh_clock", clock_thread, 0x10000100 - 0x20, 0x4000, 0, 0x40000 /* core 2 */, NULL);
  if (t >= 0) sceKernelStartThread(t, 0, NULL);
}
void gfx_skip_remap(float *x, float *y) {
  if (g_frame_no - g_skip_frame > 10) return;
  if (*x >= g_skip_r[0] - 6 && *x <= g_skip_r[2] + 6 && *y >= g_skip_r[1] - 6 && *y <= g_skip_r[3] + 6) *x += g_skip_dx;
}   // playfield inside the 480x320 composed screen
#define TEXNAMES 512
static char g_tex_file[TEXNAMES][16]; static uint16_t g_tex_w[TEXNAMES], g_tex_h[TEXNAMES];   // texture -> source data*.bin
static int g_draw_dump_quads;
extern int ui_touch_mode(void);
static int ui_touch_mode_c(void) { return ui_touch_mode(); }
int g_draw_dump;   // diagnostics: 2 = requested, 1 = dumping this frame
// ---- frame dump (L + R + TRIANGLE): everything the game draws in one frame, to find missing pieces ----
// ux0:data/futari/dump/dump_NNN.txt (one line per draw call and per piece: framebuffer, texture and the data*.bin it
// came from, screen rectangle, texture rectangle, colour, blending, alpha test), dump_NNN.png (the screen) and
// tex_NNN_<id>.png (each texture used, with its alpha). The game freezes 5-20 s while the files are written.
static char *g_dump_buf; static int g_dump_len, g_dump_cap; static int g_dump_no;
static GLuint g_dump_tex[48]; static int g_dump_ntex;
static void dump_printf(const char *fmt, ...) {
  if (!g_dump_buf) return;
  if (g_dump_len > g_dump_cap - 512) return;
  va_list ap; va_start(ap, fmt); g_dump_len += vsnprintf(g_dump_buf + g_dump_len, g_dump_cap - g_dump_len, fmt, ap); va_end(ap);
}
void gfx_request_dump(void) { if (!g_draw_dump) { g_draw_dump = 2; dslog("frame dump: requested (L + R + TRIANGLE)"); } }
static GLenum g_mm = GL_MODELVIEW; static float g_col[4] = {1, 1, 1, 1}; static GLenum g_bs = GL_ONE, g_bd = GL_ZERO;
int g_gfx_active;
static void apply_vp_sc(void);
#include "tstate.h"
static TState *vpts(void) {
  TState *t = ts_get();
  if (!t->vp_init) { t->vp_init = 1; t->vp[2] = t->sc[2] = 320; t->vp[3] = t->sc[3] = 480; }
  return t;
}
#define g_vp (vpts()->vp)
#define g_sc (vpts()->sc)

#include <psp2/kernel/threadmgr.h>
#include "tstate.h"
// vitaGL is not thread-safe: all the game's GL calls go through a recursive mutex.
// On iOS each game thread uses its own EAGLContext; we emulate the minimum of that state
// (bound texture and framebuffer) and restore it when the thread using GL changes.
static SceKernelLwMutexWork g_glmx; static int g_glmx_ok; static SceUID g_gl_owner;
static void gl_bind_fb_raw(GLuint fb);
static uint64_t g_main_wait, g_main_wait_max;   // µs the main thread waited for the GL lock
void gfx_lock_report(void) {
  if (g_main_wait > 50000)
    dslogv("[CPU-bound] main thread waited %.0f ms for the GL lock in 5 s (longest %.0f ms) [CPU-bound: texture uploads on the loader thread block the main thread]",
          g_main_wait / 1000.0, g_main_wait_max / 1000.0);
  g_main_wait = g_main_wait_max = 0;
}
// ---- drawing detail (stage 6, performance; build 2a) ----
// Every GL call the game makes on the main thread, counted per frame and split in two phases: inside
// +[GameMain MainLoop] (phase 1) and the rest of drawView: (phase 0, the "drawing" of the frame-time lines). One frame
// in 8 is also timed: time inside our GL wrappers (vitaGL included) and inside vitaGL's glDrawArrays alone; the rest
// of the drawing phase is the game's own code between GL calls. The cost of the clock calls themselves is measured at
// start and subtracted. "Batchable" draws: a draw with the same mode as the previous one and no change of texture,
// GL state, colour or matrix in between (only vertex data changes) - the draws a batching layer could join.
enum { GC_CALLS, GC_DRAW, GC_VERT, GC_TRI, GC_STRIP, GC_BIND, GC_BINDCHG, GC_PTR, GC_STATE, GC_COLOR, GC_MATRIX, GC_BATCH, GC_CONTIG,
       GC_MSG, GC_RC, GC_RCMIS, GC_RCGAME, GC_RCNC, GC_N };   // (build 2b) objc_msgSend lookups, calls through realign_call, of them with a misaligned stack
static int g_gc_ph = -1;              // -1 = not counting (other threads, presenting), 0 = drawing, 1 = inside MainLoop
static uint32_t g_gcf[2][GC_N];       // current frame
static uint64_t g_gcw[2][GC_N];       // 5 s window, gameplay frames only
static uint32_t g_gcw_frames;
static int g_pd;                      // depth of counted GL wrappers (main thread)
static int g_prof;                    // this frame is timed
static uint64_t g_pt0, g_pt_gl[2], g_pt_draw, g_pt_ph0_start, g_pt_ml;   // timed frame (us)
static uint32_t g_pt_pairs, g_pt_ndraw;   // clock-call pairs in the timed frame: around GL wrappers / around glDrawArrays
static uint64_t g_pw_gl[2], g_pw_draw, g_pw_phase0, g_pw_pairs, g_pw_ndraw; static uint32_t g_pw_frames;   // 5 s window, timed frames
static double g_clock_pair_us = -1;   // measured cost of one pair of clock calls
// Build 2b: what the game's code does between GL calls. Every Objective-C message goes through our runtime (lookup in
// objc.c, then realign_call) and every call to one of our functions (imports, hooks) through realign_call, which
// copies 96 bytes of stack when the game's stack is misaligned. Counted per phase from global counters (objc.c,
// loader.c; all threads, so a few calls of other threads can be included); lookup time measured in timed frames;
// realign_call cost per call measured at start.
extern volatile uint32_t g_msg_calls, g_rc_calls, g_rc_mis, g_rc_game, g_rc_nocopy; extern volatile int g_msg_prof; extern uint64_t g_msg_prof_us; extern uint32_t g_msg_prof_n;
static uint32_t g_snap_msg, g_snap_rc, g_snap_mis, g_snap_game, g_snap_nc;
static uint64_t g_pw_msg_us, g_pw_msg_n;
static double g_rc_cost_al = -1, g_rc_cost_mis = -1;   // us per call through realign_call, minus a direct call
static void cnt_flush(int ph) {   // adds the counters since the last flush to phase ph (or drops them, ph < 0)
  uint32_t m = g_msg_calls, r = g_rc_calls, x = g_rc_mis, gm = g_rc_game, nc = g_rc_nocopy;
  if (ph >= 0) { g_gcf[ph][GC_MSG] += m - g_snap_msg; g_gcf[ph][GC_RC] += r - g_snap_rc; g_gcf[ph][GC_RCMIS] += x - g_snap_mis;
                 g_gcf[ph][GC_RCGAME] += gm - g_snap_game; g_gcf[ph][GC_RCNC] += nc - g_snap_nc; }
  g_snap_msg = m; g_snap_rc = r; g_snap_mis = x; g_snap_game = gm; g_snap_nc = nc;
}
void rc_bench_call(void *fn, int misalign);
static int __attribute__((noinline)) rc_nop(void) { return 0; }
static void rc_calibrate(void) {
  int (*volatile direct)(void) = rc_nop; const int N = 20000;
  uint64_t t0 = sceKernelGetProcessTimeWide();
  for (int i = 0; i < N; i++) direct();
  uint64_t t1 = sceKernelGetProcessTimeWide();
  for (int i = 0; i < N; i++) rc_bench_call((void *)rc_nop, 0);
  uint64_t t2 = sceKernelGetProcessTimeWide();
  for (int i = 0; i < N; i++) rc_bench_call((void *)rc_nop, 1);
  uint64_t t3 = sceKernelGetProcessTimeWide();
  double d = (double)(t1 - t0) / N;
  g_rc_cost_al = (double)(t2 - t1) / N - d; g_rc_cost_mis = (double)(t3 - t2) / N - d;
  if (g_rc_cost_al < 0) g_rc_cost_al = 0; if (g_rc_cost_mis < 0) g_rc_cost_mis = 0;
  g_rc_calls -= 2 * N; g_rc_mis -= N;   // (not the game's calls)
  dslogv("drawing detail: one call through realign_call costs %.3f us with the stack aligned, %.3f us misaligned (96-byte copy), "
        "measured at %d MHz", g_rc_cost_al, g_rc_cost_mis, scePowerGetArmClockFrequency());
}
static int g_gl_dirty = 1; static GLenum g_last_mode; static GLint g_last_end = -1; static GLuint g_last_tex;
static inline void gc(int k, uint32_t v) { if (g_pd && g_gc_ph >= 0) g_gcf[g_gc_ph][k] += v; }
static inline void gc_dirty(void) { if (g_pd && g_gc_ph >= 0) g_gl_dirty = 1; }
static void clock_calibrate(void) {
  uint64_t t0 = sceKernelGetProcessTimeWide(), x = 0;
  for (int i = 0; i < 1000; i++) { x += sceKernelGetProcessTimeWide(); x -= sceKernelGetProcessTimeWide(); }
  g_clock_pair_us = (sceKernelGetProcessTimeWide() - t0) / 1000.0 + (x ? 0 : 0);
  dslogv("drawing detail: one pair of clock calls costs %.2f us (subtracted from the timed frames)", g_clock_pair_us);
}
// called by the run loop right before drawView: (uikit.c) and by +[GameMain MainLoop] (mushi.c)
void gfx_phase_frame_start(void) {
  extern int threads_is_main(void);
  static uint32_t n; g_prof = (++n & 7) == 0;
  if (g_clock_pair_us < 0) { clock_calibrate(); g_prof = 0; }
  memset(g_gcf, 0, sizeof g_gcf); g_pt_gl[0] = g_pt_gl[1] = g_pt_draw = g_pt_ml = 0; g_pt_pairs = g_pt_ndraw = 0;
  g_gl_dirty = 1; g_last_end = -1; g_pd = 0;
  cnt_flush(-1); g_msg_prof_us = 0; g_msg_prof_n = 0;
  g_gc_ph = 0; g_msg_prof = g_prof; g_pt_ph0_start = sceKernelGetProcessTimeWide();
}
void gfx_phase_mainloop(int inside, uint64_t ml_us) {
  if (g_gc_ph < 0) return;
  cnt_flush(g_gc_ph);
  g_gc_ph = inside ? 1 : 0; g_msg_prof = inside ? 0 : g_prof;   // lookup time only in the drawing phase
  if (!inside) g_pt_ml += ml_us;
}
static void gfx_phase_frame_end(void) {   // gfx_present, before composing (main thread)
  if (g_gc_ph < 0) return;
  uint64_t now = sceKernelGetProcessTimeWide();
  cnt_flush(g_gc_ph); g_msg_prof = 0;
  g_gc_ph = -1;
  extern int pad_in_play(void);
  if (!pad_in_play()) return;
  { static int pf; if (++pf == 120) {   // measured again during gameplay, at the gameplay CPU clock (444 MHz in build 2b)
      clock_calibrate(); rc_calibrate(); } }
  for (int p = 0; p < 2; p++) for (int k = 0; k < GC_N; k++) g_gcw[p][k] += g_gcf[p][k];
  g_gcw_frames++;
  if (g_prof) {
    g_pw_gl[0] += g_pt_gl[0]; g_pw_gl[1] += g_pt_gl[1]; g_pw_draw += g_pt_draw; g_pw_pairs += g_pt_pairs; g_pw_ndraw += g_pt_ndraw;
    g_pw_msg_us += g_msg_prof_us; g_pw_msg_n += g_msg_prof_n;
    uint64_t ph0 = now - g_pt_ph0_start; g_pw_phase0 += ph0 > g_pt_ml ? ph0 - g_pt_ml : 0; g_pw_frames++;
  }
}
static void gfx_drawing_report(void) {   // every 5 s, from gfx_present
  if (g_gcw_frames >= 30) {
    double f = g_gcw_frames, c0 = g_gcw[0][GC_CALLS] / f, c1 = g_gcw[1][GC_CALLS] / f, dr = g_gcw[0][GC_DRAW] / f;
    dslogv("drawing detail (per gameplay frame, %u frames): %.0f GL calls while drawing + %.0f inside MainLoop | draws %.0f "
          "(%.0f triangles-lists, %.0f strips; %.1f vertices each) | texture binds %.0f (%.0f changes) | pointer sets %.0f | "
          "state changes %.0f | colour %.0f | matrix %.0f | batchable draws %.0f (%.0f with contiguous vertices)",
          (unsigned)g_gcw_frames, c0, c1, dr, g_gcw[0][GC_TRI] / f, g_gcw[0][GC_STRIP] / f, dr > 0 ? g_gcw[0][GC_VERT] / f / dr : 0.0,
          g_gcw[0][GC_BIND] / f, g_gcw[0][GC_BINDCHG] / f, g_gcw[0][GC_PTR] / f, g_gcw[0][GC_STATE] / f, g_gcw[0][GC_COLOR] / f,
          g_gcw[0][GC_MATRIX] / f, g_gcw[0][GC_BATCH] / f, g_gcw[0][GC_CONTIG] / f);
    if (g_gcw[1][GC_CALLS]) dslogv("drawing detail: inside MainLoop %.0f GL calls per frame (draws %.0f)", c1, g_gcw[1][GC_DRAW] / f);
    dslogv("drawing detail (per gameplay frame): Objective-C messages %.0f while drawing + %.0f inside MainLoop | calls through "
          "the call bridge %.0f + %.0f; with a misaligned stack: 96-byte copies %.0f + %.0f, game code entered directly %.0f + %.0f, "
          "our register-only functions aligned without copy %.0f + %.0f",
          g_gcw[0][GC_MSG] / f, g_gcw[1][GC_MSG] / f, g_gcw[0][GC_RC] / f, g_gcw[1][GC_RC] / f, g_gcw[0][GC_RCMIS] / f, g_gcw[1][GC_RCMIS] / f,
          g_gcw[0][GC_RCGAME] / f, g_gcw[1][GC_RCGAME] / f, g_gcw[0][GC_RCNC] / f, g_gcw[1][GC_RCNC] / f);
  }
  if (g_pw_frames >= 4) {
    // Clock cost: each measured interval contains about one clock call (half a pair); the drawing phase contains all
    // of them (GL wrapper pairs, glDrawArrays pairs inside them, message lookup pairs).
    double f = g_pw_frames, ov = g_clock_pair_us > 0 ? g_clock_pair_us : 0;
    double pairs = g_pw_pairs / f, nd = g_pw_ndraw / f, nm = g_pw_msg_n / f;
    double dw = g_pw_draw / f / 1000.0 - nd * ov / 2000.0;
    double gl = g_pw_gl[0] / f / 1000.0 - pairs * ov / 2000.0 - nd * ov / 1000.0;
    double lk = g_pw_msg_us / f / 1000.0 - nm * ov / 2000.0;
    double ph = g_pw_phase0 / f / 1000.0 - (pairs + nd + nm) * ov / 1000.0;
    if (dw < 0) dw = 0; if (gl < dw) gl = dw; if (lk < 0) lk = 0; if (ph < gl + lk) ph = gl + lk;
    // realign_call cost of the drawing phase (all gameplay frames of the window, per frame)
    double gf = g_gcw_frames ? g_gcw_frames : 1, rc_all = g_gcw[0][GC_RC] / gf, rc_mis = g_gcw[0][GC_RCMIS] / gf;
    double rc = g_rc_cost_al >= 0 ? ((rc_all - rc_mis) * g_rc_cost_al + rc_mis * g_rc_cost_mis) / 1000.0 : 0;
    double other_gl = gl - dw, game = ph - gl - lk - rc; if (game < 0) game = 0;
    double rt = lk + rc;   // our Objective-C runtime and call bridge
    const char *why = ph <= 8.0 ? "[OK]"
                    : (rt >= dw && rt >= other_gl && rt >= game) ? "[CPU-bound: our Objective-C runtime and call bridge (message lookup, stack realignment) on the main thread]"
                    : (dw >= other_gl && dw >= game) ? "[CPU-bound: vitaGL draw-call cost on the main thread (one core doing the work)]"
                    : (other_gl >= game) ? "[CPU-bound: GL state calls through vitaGL and our wrappers on the main thread]"
                    : "[CPU-bound: the game's own sprite code between GL calls, main thread]";
    dslogv("%s drawing time (%u timed gameplay frames): %.2f ms = vitaGL glDrawArrays %.2f + other GL calls and our wrappers %.2f "
          "+ message lookup %.2f (%.0f messages) + realign_call %.2f (estimated) + game code %.2f "
          "| clock cost removed %.2f ms (%.0f + %.0f + %.0f pairs at %.2f us) | GL calls inside MainLoop %.2f ms",
          why, (unsigned)g_pw_frames, ph, dw, other_gl, lk, nm, rc, game, (pairs + nd + nm) * ov / 1000.0, pairs, nd, nm, ov,
          g_pw_gl[1] / f / 1000.0);
  }
  {   // build 2d: who still needs the 96-byte stack copy (last 256 copies; our functions by name, others by address)
    extern volatile uint32_t g_rc_ring[256]; const char *imp_name_of(uint32_t);
    uint32_t t[256]; memcpy(t, (const void *)g_rc_ring, sizeof t);
    uint32_t u[256]; int c[256], nu = 0;
    for (int i = 0; i < 256; i++) { if (!t[i]) continue; int k; for (k = 0; k < nu && u[k] != t[i]; k++); if (k == nu) { u[nu] = t[i]; c[nu++] = 0; } c[k]++; }
    char line[700]; int n = 0;
    for (int r = 0; r < 10 && nu; r++) {
      int b = 0; for (int k = 1; k < nu; k++) if (c[k] > c[b]) b = k;
      if (!c[b]) break;
      const char *nm = imp_name_of(u[b]);
      if (nm) n += snprintf(line + n, sizeof line - n, " %s %d", nm, c[b]);
      else n += snprintf(line + n, sizeof line - n, " eboot:%08x %d", (unsigned)u[b], c[b]);
      c[b] = 0; if (n > (int)sizeof line - 60) break;
    }
    if (n) dslogv("[CPU-bound: 96-byte stack copies in the call bridge] most frequent destinations of the last 256 copies:%s", line);
  }
  memset(g_gcw, 0, sizeof g_gcw); g_gcw_frames = 0;
  g_pw_gl[0] = g_pw_gl[1] = g_pw_draw = g_pw_phase0 = g_pw_pairs = g_pw_ndraw = 0; g_pw_frames = 0; g_pw_msg_us = g_pw_msg_n = 0;
}
int threads_main_uid(void);
static void gl_enter(void) {
  if (!g_glmx_ok) { sceKernelCreateLwMutex(&g_glmx, "gl", 2, 0, NULL); g_glmx_ok = 1; }
  // Measures how long the main thread waits for the GL lock (texture uploads on another thread).
  extern int threads_is_main(void);
  if (threads_is_main() && sceKernelTryLockLwMutex(&g_glmx, 1) < 0) {
    uint64_t t0 = sceKernelGetProcessTimeWide();
    sceKernelLockLwMutex(&g_glmx, 1, NULL);
    uint64_t w = sceKernelGetProcessTimeWide() - t0; g_main_wait += w; if (w > g_main_wait_max) g_main_wait_max = w;
  } else if (!threads_is_main()) sceKernelLockLwMutex(&g_glmx, 1, NULL);
  SceUID me = sceKernelGetThreadId();
  if (me != g_gl_owner) {
    TState *t = ts_get();
    if (g_gl_owner) { glBindTexture(GL_TEXTURE_2D, t->tex); gl_bind_fb_raw(t->fb); }
    g_gl_owner = me;
  }
  if (g_gc_ph >= 0 && me == (SceUID)threads_main_uid()) {   // drawing detail: count (and time) the outermost call
    if (!g_pd++) { g_gcf[g_gc_ph][GC_CALLS]++; if (g_prof) { g_pt0 = sceKernelGetProcessTimeWide(); if (g_gc_ph == 0) g_pt_pairs++; } }
  }
}
static void gl_leave(void) {
  if (g_pd && sceKernelGetThreadId() == (SceUID)threads_main_uid() && !--g_pd && g_prof && g_gc_ph >= 0)
    g_pt_gl[g_gc_ph] += sceKernelGetProcessTimeWide() - g_pt0;
  sceKernelUnlockLwMutex(&g_glmx, 1);
}
static GLuint g_cur_fb, g_cur_rb;
static GLuint g_screen_rb;               // renderbuffer attached to the screen
static int g_game_w = 320, g_game_h = 480;
static float g_sx = 544.0f / 480, g_sy = 544.0f / 480; static int g_ox = 299, g_oy;
#define MAXFB 64
static struct { GLuint fb, color_rb, color_tex; } g_fbs[MAXFB];
#define MAXRB 64
static struct { GLuint id; int w, h; } g_rbs[MAXRB];
static GLuint g_next_rb = 0x1000;

static GLboolean splash_none(const vglSplashDetails *d);
// ---- the game's "screen" is an offscreen 320x480 target ----
// The game draws its screen at native resolution (as on the iPhone) and the frame is scaled once to the Vita
// screen in gfx_present. Before (build 2) the game's viewport was scaled straight onto the 960x544 screen:
// geometry outside the viewport stayed visible on the sides (GXM does not clip to the viewport), menu fades did
// not cover those strips, and tiled pictures showed seams from filtering at a 1.13x scale.
static GLuint g_main_fbo, g_main_tex; static int g_main_w, g_main_h;
// Gameplay zoom: visible game rows (480 = whole screen; 426 = everything above the decorative strip at the bottom,
// measured on build 7 screenshots: the ornament starts at Vita line 483 of 544 = game row 426; the Bomb icon row stays)
#define ZOOM_ROWS 426
static int g_vis_h = 480;
int gfx_visible_h(void) { return g_vis_h; }
static void layout_for(int vis_h) {   // scale and position of the game image on the Vita screen
  float s = 960.0f / g_game_w; if (544.0f / vis_h < s) s = 544.0f / vis_h;
  g_sx = g_sy = s; g_ox = (int)((960 - g_game_w * s) / 2); g_oy = (int)((544 - vis_h * s) / 2);
  // Zoom: 320 x 544/426 = 408.6 px wide, not a whole number (sides of 275 and 276.4 px). The width is rounded to
  // 408 px (x 1.275 horizontally, x 1.277 vertically: 0.16 %, not visible) so the game covers x 276-683 exactly and
  // each bezel side is 276 px.
  if (vis_h < g_game_h && g_game_w == 320) { g_sx = 408.0f / 320.0f; g_ox = 276; }
  // Without zoom (menus): 320 x 544/480 = 362.7 px; rounded to 362 (x 1.131 / x 1.133) -> x 299-660, sides of 299 px.
  else if (g_game_w == 320 && vis_h == 480) { g_sx = 362.0f / 320.0f; g_ox = 299; }
  g_vis_h = vis_h;
}
// ---- orientation: 0 YOKO (landscape), 1 TATE 1 (Vita turned right, d-pad up), 2 TATE 2 (turned left) ----
// In TATE the whole game screen (320x480, bottom strip and touch icons included) is shown at x1.7 = 544x816,
// centred on the 960-line long side: portrait rows 72-887, with 72-line bands above and below (bezel_vertical.png).
// "Portrait" coordinates: x 0-543 left to right, y 0-959 top to bottom, as the player holds the Vita.
static int g_orient;
int gfx_orient(void) { return g_orient; }
#define TATE_S 1.7f
#define TATE_Y0 72.0f
static void portrait_to_screen(float px, float py, float *X, float *Y) {
  if (g_orient == 1) { *X = py; *Y = 544 - px; }          // turned right: portrait top = screen left
  else { *X = 960 - py; *Y = px; }                        // turned left: portrait top = screen right
}
static void map_pt(float gx, float gy, float *X, float *Y) {   // game point -> Vita screen
  if (!g_orient) { *X = g_ox + gx * g_sx; *Y = g_oy + gy * g_sy; return; }
  portrait_to_screen(gx * TATE_S, TATE_Y0 + gy * TATE_S, X, Y);
}
void gfx_screen_to_game(float X, float Y, float *gx, float *gy) {   // Vita screen (960x544) -> game point
  if (!g_orient) { *gx = (X - g_ox) / g_sx; *gy = (Y - g_oy) / g_sy; return; }
  float px, py;
  if (g_orient == 1) { px = 544 - Y; py = X; } else { px = Y; py = 960 - X; }
  *gx = px / TATE_S; *gy = (py - TATE_Y0) / TATE_S;
}
static void map_rect(float gx0, float gy0, float gx1, float gy1, float v[8]) {   // strip order TL, TR, BL, BR
  map_pt(gx0, gy0, &v[0], &v[1]); map_pt(gx1, gy0, &v[2], &v[3]); map_pt(gx0, gy1, &v[4], &v[5]); map_pt(gx1, gy1, &v[6], &v[7]);
}
void gfx_set_orient(int o) { g_orient = o; }
static float g_cc[4];   // the game's glClearColor (restored after presenting)
static GLuint main_fbo(void) {
  if (g_main_fbo && g_main_w == g_game_w && g_main_h == g_game_h) return g_main_fbo;
  if (!g_main_tex) glGenTextures(1, &g_main_tex);
  if (!g_main_fbo) glGenFramebuffers(1, &g_main_fbo);
  glBindTexture(GL_TEXTURE_2D, g_main_tex);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, g_game_w, g_game_h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glBindFramebuffer(GL_FRAMEBUFFER, g_main_fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_main_tex, 0);
  glBindTexture(GL_TEXTURE_2D, ts_get()->tex);
  g_main_w = g_game_w; g_main_h = g_game_h;
  dslog("[VMEM-bound] game screen rendered offscreen at %dx%d (%d KiB of VRAM), scaled x%.3f to the Vita screen",
        g_main_w, g_main_h, g_main_w * g_main_h * 4 / 1024, g_sx);
  return g_main_fbo;
}
// ---- display measurement: which of our frames is on the screen (stage 5) ----
// Builds 1v-1x counted display flips (changes of the shown buffer): with 3 buffers the count drifted (missed flips,
// queues of 5-8 frames that cannot exist). Now every frame carries its own number: compose_frame paints a 2x2 dark
// square in the top left corner of the screen (under the bezel) whose color encodes the swap number (6 bits, 2 per
// color channel, each channel 18/22/26/30 out of 255 so a rounding error of +-1 still decodes). A thread waits for
// every vblank, asks the display which buffer it is showing (sceDisplayGetFrameBuf, IMMEDIATE) and reads that pixel
// from it: the number of the frame on the screen, with no counting to go wrong.
int g_fd_mode = 2; uint64_t g_t_pace; uint32_t g_n_pace, g_n_pace_to;   // frame delay mode, 2V wait time
volatile uint32_t g_swaps, g_shown, g_mk_bad, g_mk_good; volatile uint64_t g_show_t[64]; volatile int g_mk_valid;
static volatile int g_mk_row = -1;   // framebuffer row where the marker was found (0 = top), -1 = not yet
#define MK_SIZE 2
static float mk_level(uint32_t bits) { return (18 + 4 * (bits & 3)) / 255.0f; }
int mk_decode(uint32_t px) {   // A8B8G8R8: R in the low byte; -1 = not a marker
  uint32_t c[3] = {px & 255, (px >> 8) & 255, (px >> 16) & 255};
  for (int i = 0; i < 3; i++) if (c[i] < 16 || c[i] > 31) return -1;
  return (int)(((c[0] - 16) >> 2) | (((c[1] - 16) >> 2) << 2) | (((c[2] - 16) >> 2) << 4));
}
static void compose_begin(void);
static void marker_draw(void) {   // called by compose_frame, the last thing drawn before vglSwapBuffers
  uint32_t id = (g_swaps + 1) & 63;   // this frame becomes swap number g_swaps + 1
  float v[8] = {0, 0, MK_SIZE, 0, 0, MK_SIZE, MK_SIZE, MK_SIZE};
  compose_begin(); glDisable(GL_SCISSOR_TEST); glDisable(GL_TEXTURE_2D); glDisable(GL_BLEND);
  glDisableClientState(GL_TEXTURE_COORD_ARRAY);
  glColor4f(mk_level(id), mk_level(id >> 2), mk_level(id >> 4), 1);
  glVertexPointer(2, GL_FLOAT, 0, v); glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  glColor4f(1, 1, 1, 1); glEnableClientState(GL_TEXTURE_COORD_ARRAY); glEnable(GL_TEXTURE_2D); glEnable(GL_BLEND); glEnable(GL_SCISSOR_TEST);
}
static int vblank_monitor(SceSize args, void *argp) {
  (void)args; (void)argp;
  int first = 1, logged = 0, misses = 0; uint32_t adv[3] = {0, 0, 0}, nchk = 0; uint64_t t_start = sceKernelGetProcessTimeWide();
  for (;;) {
    sceDisplayWaitVblankStart();
    uint64_t t = sceKernelGetProcessTimeWide();
    SceDisplayFrameBuf fb; memset(&fb, 0, sizeof fb); fb.size = sizeof fb;
    if (sceDisplayGetFrameBuf(&fb, SCE_DISPLAY_SETBUF_IMMEDIATE) < 0 || !fb.base || fb.pitch <= 0 || fb.height <= 0) continue;
    int id = -1, row = -1;
    const int rows[2] = {0, (int)fb.height - 1};   // top left (expected) or bottom left (if the buffer is stored upside down)
    for (int k = 0; k < 2 && id < 0; k++) {
      if (g_mk_row >= 0 && rows[k] != g_mk_row) continue;
      if (g_mk_row < 0 && k == 1 && misses < 300) continue;   // the bottom row only if the top one never had it (5 s)
      const uint32_t *p = (const uint32_t *)fb.base + (size_t)rows[k] * fb.pitch;
      kuKernelFlushCaches(p, 64);   // the GPU wrote it: never read a stale cached copy
      id = mk_decode(*p); row = rows[k];
    }
    if (id < 0) {
      g_mk_bad++; g_mk_valid = 0; if (g_mk_row < 0 && g_gl_ready) misses++;
      if (!logged && g_gl_ready && t - t_start > 15000000) { logged = 1;
        uint32_t px = *(const uint32_t *)fb.base;
        dslog("[warning] display: frame marker not found after 15 s (pixel %08x, format %#x, pitch %d, %dx%d) - no input lag measurement, 2V works like 3V",
              (unsigned)px, (unsigned)fb.pixelformat, fb.pitch, fb.width, fb.height); }
      continue;
    }
    if (g_mk_row < 0) { g_mk_row = row;
      dslog("display: frame marker found at framebuffer row %d (format %#x, pitch %d, %dx%d)", row, (unsigned)fb.pixelformat, fb.pitch, fb.width, fb.height); logged = 1; }
    uint32_t s = g_swaps + 1;   // (a frame can reach the display just before its swap is counted)
    uint32_t full = s - ((s - (uint32_t)id) & 63);
    if (first || full != g_shown) {
      if (!first && nchk < 600) { int32_t d = (int32_t)(full - g_shown); adv[d <= 0 ? 0 : d == 1 ? 1 : 2]++;
        if (++nchk == 600) dslog("display: frame marker check - in 600 changes of the frame on the screen it advanced by 1 frame %u times, "
                                 "by more %u, went back %u (expected: almost all by 1)", (unsigned)adv[1], (unsigned)adv[2], (unsigned)adv[0]); }
      uint32_t u = first || (int32_t)(full - g_shown) > 63 ? full : g_shown + 1;
      if ((int32_t)(full - u) >= 0) for (; (int32_t)(full - u) >= 0; u++) g_show_t[u & 63] = t;   // skipped frames: same time
      g_shown = full; first = 0;
    }
    g_mk_good++; g_mk_valid = 1;
  }
  return 0;
}
static void vblank_monitor_start(void) {
  SceUID th = sceKernelCreateThread("vblank_mon", vblank_monitor, 0x40, 0x2000, 0, 0, NULL);
  int r = th >= 0 ? sceKernelStartThread(th, 0, NULL) : th;
  dslog("display: vblank monitor %s (%#x) - frame marker reader", r >= 0 ? "started" : "[error] not started", r);
}
void gfx_init(void) {
  if (g_gl_ready) return;
  // The "#c76f…" number at the bottom left was the vitaGL commit (c76f75e) that its splash screen
  // draws next to the spinning logo. It is painted black on the logo's black background.
  vglSetCustomSplashscreenHashColor(0.0f, 0.0f, 0.0f, 0.0f);
  // No spinning vitaGL logo; a black screen while loading. vitaGL's own splash screen API is used
  // with empty callbacks: init does not load the logo's 3D model and main only clears the screen
  // to black and reports it is done, so it ends as soon as the game draws its first frame.
  vglSetupCustomSplashscreen(splash_none, NULL, splash_none, GL_TRUE);
  // FRAME DELAY (Options menu, applied at start): 1V = 2 display buffers; 2V = 3 buffers, gfx_present waits until at
  // most 1 finished frame is queued; 3V = 3 buffers (vitaGL's default), up to 2 finished frames queued.
  { extern int ov_frame_delay(void); extern const char *ov_frame_delay_name(void); extern void ov_mark_applied(void);
    g_fd_mode = ov_frame_delay(); ov_mark_applied();
    // Build 1y measured 2 buffers (old 1V) = 2 frames, the same as 2V, with stutter: vitaGL only blocks when the next
    // frame starts drawing, after the buttons were read. All modes now use 3 buffers; the delay is set by pacing.
    vglSetDisplayBufferCount(3);
    dslog("display: 3 buffers, frame delay %s (%s)", ov_frame_delay_name(),
          g_fd_mode == 0 ? "next frame starts when the screen shows the last one: 1 frame" :
          g_fd_mode == 1 ? "at most 1 frame waiting for the display: 2 frames" : "up to 2 frames waiting: 3 frames"); }
  vglInitExtended(0, 960, 544, 0x1000000, SCE_GXM_MULTISAMPLE_NONE);
  g_gl_ready = 1; g_gfx_active = 1;
  vblank_monitor_start();
  { void gfx_boost_start(void); gfx_boost_start(); }
  SceKernelFreeMemorySizeInfo mi = {sizeof(mi)};
  sceKernelGetFreeMemorySize(&mi);
  dslog("[GPU-bound] vitaGL started 960x544. Free: RAM %u MiB, CDRAM(VMEM) %u MiB, phycont %u MiB",
        mi.size_user >> 20, mi.size_cdram >> 20, mi.size_phycont >> 20);
}
// The screen framebuffer is the one whose colour attachment is a renderbuffer (the EAGL layer's).
// Bug Princess binds it and even draws a test quad into it BEFORE renderbufferStorage:fromDrawable: gives the
// renderbuffer its storage; before this check it went to vitaGL as an FBO without colour -> crash in scene_reset.
static int fb_is_screen(GLuint fb) {
  if (fb == 0) return 1;
  for (int i = 0; i < MAXFB; i++) if (g_fbs[i].fb == fb)
    return g_fbs[i].color_rb && (!g_screen_rb || g_fbs[i].color_rb == g_screen_rb);
  return 0;
}
// An FBO with nothing to draw into (no colour texture, not the screen): iOS drops those draws; so do we.
static int fb_drawable(GLuint fb) {
  if (fb_is_screen(fb)) return 1;
  for (int i = 0; i < MAXFB; i++) if (g_fbs[i].fb == fb) return g_fbs[i].color_tex != 0;
  return 0;
}
static int fb_skip(const char *what) {
  if (fb_drawable(g_cur_fb)) return 0;
  static int n; if (n++ < 5) dslog("[GPU-bound] [warning] %s on framebuffer %u without colour attachment: skipped (as on iOS)", what, g_cur_fb);
  return 1;
}
static int screen_bound(void) { return fb_is_screen(g_cur_fb); }

void gfx_set_screen(int w, int h) {
  int changed = g_screen_rb != g_cur_rb || g_game_w != w || g_game_h != h;
  g_screen_rb = g_cur_rb; g_game_w = w; g_game_h = h;
  layout_for(h); float s = g_sx;
  for (int i = 0; i < MAXRB; i++) if (g_rbs[i].id == g_cur_rb) { g_rbs[i].w = w; g_rbs[i].h = h; }
  if (changed) dslogv("[GPU-bound] game screen %dx%d -> %dx%d at (%d,%d) scale x1000=%d", w, h, (int)(w * s), (int)(h * s), g_ox, g_oy, (int)(s * 1000));
  if (screen_bound()) gl_bind_fb_raw(g_cur_fb);
}
float gfx_scale(void) { return g_sx; }
float gfx_scale_y(void) { return g_sy; }
int gfx_ox(void) { return g_ox; }
int gfx_oy(void) { return g_oy; }
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO
#include "stb_image_write.h"
#include <psp2/io/fcntl.h>
#include "font.h"
#include <psp2/io/stat.h>
static void shot_write(void *ctx, void *data, int size) { sceIoWrite(*(SceUID *)ctx, data, size); }
static void take_screenshot(void) {
  static int n;
  uint8_t *px = malloc(960 * 544 * 4);
  if (!px) return;
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glReadPixels(0, 0, 960, 544, GL_RGBA, GL_UNSIGNED_BYTE, px);
  for (int y = 0; y < 272; y++) for (int x = 0; x < 960 * 4; x++) { uint8_t t = px[y * 3840 + x]; px[y * 3840 + x] = px[(543 - y) * 3840 + x]; px[(543 - y) * 3840 + x] = t; }
  for (int i = 0; i < 960 * 544; i++) px[i * 4 + 3] = 255;
  char path[96]; sceIoMkdir(GAME_DIR "/shots", 0777);
  snprintf(path, sizeof path, GAME_DIR "/shots/shot_%03d.png", n++);
  SceUID fd = sceIoOpen(path, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0777);
  if (fd >= 0) { stbi_write_png_to_func(shot_write, &fd, 960, 544, 4, px, 960 * 4); sceIoClose(fd); dslog("captura guardada: %s", path); }
  free(px);
  gl_bind_fb_raw(g_cur_fb);
}
// ---- composition of UIKit views (text, windows) on top of the game frame ----
void gfx_upload_view(uint32_t *tex, const uint8_t *rgba, int w, int h) {
  if (!*tex) glGenTextures(1, tex);
  glBindTexture(GL_TEXTURE_2D, *tex);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
}
static int g_composing;
static void compose_begin(void) {
  if (!g_composing) {
    g_composing = 1;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, 960, 544); glDisable(GL_ALPHA_TEST);
    // clip to the visible game area: text/cursor must not spill into the side strips
    int sx0 = g_ox < 0 ? 0 : g_ox, sy0 = g_oy < 0 ? 0 : g_oy;
    int sx1 = g_ox + (int)(g_game_w * g_sx), sy1 = g_oy + (int)(g_vis_h * g_sy);
    if (g_orient) { float v[8]; map_rect(0, 0, g_game_w, g_vis_h, v);
      float a = v[0], b = v[0], c = v[1], d = v[1];
      for (int i = 0; i < 8; i += 2) { if (v[i] < a) a = v[i]; if (v[i] > b) b = v[i]; if (v[i+1] < c) c = v[i+1]; if (v[i+1] > d) d = v[i+1]; }
      sx0 = (int)a; sx1 = (int)(b + 0.5f); sy0 = (int)c; sy1 = (int)(d + 0.5f); }
    if (g_game_w <= 0) { sx1 = 960; sy1 = 544; }
    if (sx1 > 960) sx1 = 960; if (sy1 > 544) sy1 = 544;
    glEnable(GL_SCISSOR_TEST); glScissor(sx0, 544 - sy1, sx1 - sx0, sy1 - sy0);
    glMatrixMode(GL_PROJECTION); glPushMatrix(); glLoadIdentity(); glOrthof(0, 960, 544, 0, -1, 1);
    glMatrixMode(GL_MODELVIEW); glPushMatrix(); glLoadIdentity();
    glEnable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA); glEnable(GL_TEXTURE_2D);
    glEnableClientState(GL_VERTEX_ARRAY); glEnableClientState(GL_TEXTURE_COORD_ARRAY); glDisableClientState(GL_COLOR_ARRAY);
  }
}
void gfx_draw_view_tex(uint32_t tex, int w, int h, float x, float y, float alpha) {
  compose_begin();
  float v[8], t[8] = {0, 0, 1, 0, 0, 1, 1, 1};
  map_rect(x, y, x + w, y + h, v);   // (also rotated in TATE)
  glBindTexture(GL_TEXTURE_2D, tex); glColor4f(1, 1, 1, alpha);
  glVertexPointer(2, GL_FLOAT, 0, v); glTexCoordPointer(2, GL_FLOAT, 0, t);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}
static void compose_end(GLboolean blend, GLboolean tex2d, GLboolean scis, GLboolean alpha, GLboolean va, GLboolean ca, GLboolean ta) {
  if (!g_composing) return;
  g_composing = 0;
  glMatrixMode(GL_PROJECTION); glPopMatrix(); glMatrixMode(GL_MODELVIEW); glPopMatrix(); glMatrixMode(g_mm);
  if (!blend) glDisable(GL_BLEND); glBlendFunc(g_bs, g_bd);
  if (!tex2d) glDisable(GL_TEXTURE_2D); if (!scis) glDisable(GL_SCISSOR_TEST); if (alpha) glEnable(GL_ALPHA_TEST);
  if (!va) glDisableClientState(GL_VERTEX_ARRAY); if (!ta) glDisableClientState(GL_TEXTURE_COORD_ARRAY); if (ca) glEnableClientState(GL_COLOR_ARRAY);
  if (g_vp_[0].p) glVertexPointer(g_vp_[0].sz, g_vp_[0].ty, g_vp_[0].st, g_vp_[0].p);
  if (g_vp_[1].p) glColorPointer(g_vp_[1].sz, g_vp_[1].ty, g_vp_[1].st, g_vp_[1].p);
  if (g_vp_[2].p) glTexCoordPointer(g_vp_[2].sz, g_vp_[2].ty, g_vp_[2].st, g_vp_[2].p);
  glColor4f(g_col[0], g_col[1], g_col[2], g_col[3]);
  glBindTexture(GL_TEXTURE_2D, ts_get()->tex);
  gl_bind_fb_raw(g_cur_fb);
}
void ui_compose(void);
// ---- Bezel: 960x544 PNG images. During gameplay the game's own frame is removed
// (see w_glDrawArrays) and the two side strips of the image (118 px each) are drawn beside
// the playfield (x 118–842). The centre of the image is not used.
#define BEZEL_W 118
extern unsigned char *stbi_load_from_memory(const unsigned char *b, int len, int *x, int *y, int *comp, int req);
// If the image is not in ux0:data/futari/, the copy included in the VPK (app0:bezels/) is used.
// So the bezels come with the installation and can be replaced by placing a PNG in ux0:data/deathsmiles/.
static GLboolean splash_none(const vglSplashDetails *d) { (void)d; return GL_TRUE; }
static unsigned char *load_png(const char *path, int *w, int *h) {
  SceUID fd = sceIoOpen(path, SCE_O_RDONLY, 0);
  if (fd < 0 && !strncmp(path, GAME_DIR "/", sizeof(GAME_DIR))) {
    char alt[160]; snprintf(alt, sizeof alt, "app0:bezels/%s", path + sizeof(GAME_DIR)); fd = sceIoOpen(alt, SCE_O_RDONLY, 0);
    if (fd >= 0) dslogv("bezel: using the VPK copy %s", alt);
  }
  if (fd < 0) return NULL;
  int n = sceIoLseek(fd, 0, SCE_SEEK_END); sceIoLseek(fd, 0, SCE_SEEK_SET);
  unsigned char *buf = malloc(n); sceIoRead(fd, buf, n); sceIoClose(fd);
  int ch; unsigned char *px = stbi_load_from_memory(buf, n, w, h, &ch, 4); free(buf); return px;
}
extern void stbi_image_free(void *p);
static GLuint g_bezel_tex; static int g_bezel_state, g_bezel_w, g_bezel_h;   // state: 0 not tried, 1 loaded, -1 missing
static int g_cursor_vis;   // menu cursor visible (pause, Continue): do not hide small pieces (Yes/No, Resume…)
static int g_play_frame;   // in this frame the game composed the gameplay screen
static int g_since_play = 1000;   // frames since the last gameplay screen
int gfx_in_gameplay(void) { return g_since_play < 30; }   // gameplay (includes pause and Continue, which draw the game behind them)
// Per-character bezel: the game stores the current character in a global integer (game 0x3439dc, written at
// game+0x61eb2 next to the "*** CharaNo : %d" log). Order of the names in the executable: WINDIA, CASPER,
// FOLLETT, ROSA (0..3). Files: bezel_<name>.png;
// if missing, bezel.png. The textures are kept (up to 5 × ~2 MiB of VRAM).
extern uintptr_t g_base; extern uint32_t g_vmbase;
// 4 = unused slot; 5 = Tiara (Smartphone mode)
static const char *g_chara_names[6] = {"windia", "casper", "follett", "rosa", "personaje4", "tiara"};
#define NCHARA 6
static GLuint g_btex[NCHARA + 1]; static int g_bstate[NCHARA + 1];   // 0 not tried, 1 loaded, -1 missing; last = bezel.png
static int g_cur_chara = -2;
static GLuint bezel_tex_for(int k) {
  if (!g_bstate[k]) {
    char path[96];
    if (k < NCHARA) snprintf(path, sizeof path, GAME_DIR "/bezel_%s.png", g_chara_names[k]);
    else snprintf(path, sizeof path, GAME_DIR "/bezel.png");
    int w, h; unsigned char *px = load_png(path, &w, &h);
    if (!px) { g_bstate[k] = -1; dslogv("bezel: %s not found", path); }
    else {
      glGenTextures(1, &g_btex[k]); glBindTexture(GL_TEXTURE_2D, g_btex[k]);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
      glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
      free(px); g_bstate[k] = 1;
      dslogv("[VMEM-bound] bezel loaded: %s %dx%d (%d KiB of VRAM)", path, w, h, w * h * 4 / 1024);
    }
  }
  return g_bstate[k] == 1 ? g_btex[k] : 0;
}
static void bezel_load(void) {   // picks the bezel for the current character (checked on every gameplay frame)
  int c = *(volatile int32_t *)(g_base + 0x3439dc - g_vmbase);
  if (c == g_cur_chara && g_bezel_state) return;
  g_cur_chara = c;
  GLuint t = (c >= 0 && c < NCHARA) ? bezel_tex_for(c) : 0;
  if (!t) t = bezel_tex_for(NCHARA);
  g_bezel_tex = t; g_bezel_state = t ? 1 : -1;
  dslogv("bezel: personaje %d (%s) -> %s", c, (c >= 0 && c < NCHARA) ? g_chara_names[c] : "?", t ? "character bezel" : "game's own frame");
}
// Outside gameplay the game only draws its central rectangle and never clears the sides of the screen:
// without this the last bezel image stayed "stuck" in menus and loading screens. The side strips are painted black.
static int g_sides_clean;
static void sides_clear(void) {
  if (g_sides_clean >= 3) return;   // 3 frames are enough (vitaGL uses up to 3 screen buffers)
  g_sides_clean++;
  int xl = g_ox > 0 ? g_ox : 0, xr = g_ox + (int)(g_game_w * g_sx); if (xr > 960) xr = 960;
  compose_begin(); glDisable(GL_SCISSOR_TEST); glDisable(GL_TEXTURE_2D); glDisable(GL_BLEND);
  glDisableClientState(GL_TEXTURE_COORD_ARRAY); glColor4f(0, 0, 0, 1);
  float vL[8] = {0, 0, xl, 0, 0, 544, xl, 544}, vR[8] = {xr, 0, 960, 0, xr, 544, 960, 544};
  if (xl > 0) { glVertexPointer(2, GL_FLOAT, 0, vL); glDrawArrays(GL_TRIANGLE_STRIP, 0, 4); }
  if (xr < 960) { glVertexPointer(2, GL_FLOAT, 0, vR); glDrawArrays(GL_TRIANGLE_STRIP, 0, 4); }
  glEnableClientState(GL_TEXTURE_COORD_ARRAY); glEnable(GL_TEXTURE_2D); glEnable(GL_BLEND); glEnable(GL_SCISSOR_TEST);
}
// Menu bezel (bezel_menu.png, 960x544): outside gameplay the game uses x 72–888, leaving 72 px per side.
static GLuint g_menu_tex; static int g_menu_state;
static void menu_bezel_draw(void) {
  if (!g_menu_state) {
    int w, h; unsigned char *px = load_png(GAME_DIR "/bezel_menu.png", &w, &h);
    if (!px) { g_menu_state = -1; dslogv("bezel: bezel_menu.png not found (menus with black strips)"); }
    else {
      glGenTextures(1, &g_menu_tex); glBindTexture(GL_TEXTURE_2D, g_menu_tex);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
      glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, px); free(px); g_menu_state = 1;
      dslogv("[VMEM-bound] menu bezel loaded: %dx%d (%d KiB of VRAM)", w, h, w * h * 4 / 1024);
    }
  }
  int xl = g_ox > 0 ? g_ox : 0, xr = g_ox + (int)(g_game_w * g_sx); if (xr > 960) xr = 960;
  if (g_menu_state != 1) { if (g_bezel_state == 1) sides_clear(); return; }
  compose_begin(); glDisable(GL_SCISSOR_TEST); glDisable(GL_BLEND);
  glBindTexture(GL_TEXTURE_2D, g_menu_tex); glColor4f(1, 1, 1, 1);
  float uL = xl / 960.0f, uR = xr / 960.0f;
  float vL[8] = {0, 0, xl, 0, 0, 544, xl, 544}, tL[8] = {0, 0, uL, 0, 0, 1, uL, 1};
  float vR[8] = {xr, 0, 960, 0, xr, 544, 960, 544}, tR[8] = {uR, 0, 1, 0, uR, 1, 1, 1};
  if (xl > 0) { glVertexPointer(2, GL_FLOAT, 0, vL); glTexCoordPointer(2, GL_FLOAT, 0, tL); glDrawArrays(GL_TRIANGLE_STRIP, 0, 4); }
  if (xr < 960) { glVertexPointer(2, GL_FLOAT, 0, vR); glTexCoordPointer(2, GL_FLOAT, 0, tR); glDrawArrays(GL_TRIANGLE_STRIP, 0, 4); }
  glEnable(GL_BLEND); glEnable(GL_SCISSOR_TEST);
}
static void bezel_draw(void) {
  extern int ui_talk_active(void);
  static int talk_was;
  int talk = g_play_frame && ui_talk_active();
  if (talk != talk_was) { talk_was = talk; dslogv("bezel: %s", talk ? "dialogue scene -> menu bezel + original frame" : "back to character bezel"); }
  if (talk) { menu_bezel_draw(); return; }
  if (!g_play_frame) { g_sides_clean = (g_menu_state == 1) ? g_sides_clean : g_sides_clean; menu_bezel_draw(); return; }
  if (g_bezel_state != 1 || !g_play_frame) return;
  g_sides_clean = 0;
  compose_begin(); glDisable(GL_SCISSOR_TEST);
  float uL = (float)BEZEL_W / 960.0f, uR = (960.0f - BEZEL_W) / 960.0f;   // proportional: works even if the image is not 960 wide
  float vL[8] = {0, 0, BEZEL_W, 0, 0, 544, BEZEL_W, 544}, tL[8] = {0, 0, uL, 0, 0, 1, uL, 1};
  float vR[8] = {960 - BEZEL_W, 0, 960, 0, 960 - BEZEL_W, 544, 960, 544}, tR[8] = {uR, 0, 1, 0, uR, 1, 1, 1};
  glBindTexture(GL_TEXTURE_2D, g_bezel_tex); glColor4f(1, 1, 1, 1); glDisable(GL_BLEND);
  glVertexPointer(2, GL_FLOAT, 0, vL); glTexCoordPointer(2, GL_FLOAT, 0, tL); glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  glVertexPointer(2, GL_FLOAT, 0, vR); glTexCoordPointer(2, GL_FLOAT, 0, tR); glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  glEnable(GL_BLEND); glEnable(GL_SCISSOR_TEST);
}
// ---- Bug Princess bezels ----
// ux0:data/futari/bezel1.png ... bezel16.png (960x544), else app0:bezels/. Shown exactly while the gameplay zoom is on: the
// game covers x 276-683 (408 px wide), the image's left 276 px and right 276 px are drawn beside it.
// SELECT + R: next bezel, then "no bezel"; the choice is kept in bezel.txt. Only the bezel in use is in VRAM (2 MiB).
#define BZ_MAX 16
static int g_bz_sel = -1, g_bz_loaded = -1; static GLuint g_bz_tex; static int g_bz_have[BZ_MAX + 1], g_bz_scanned;
static void bz_path(int k, char *b, int n) { snprintf(b, n, GAME_DIR "/bezel%d.png", k); }
static void bz_scan(void) {
  if (g_bz_scanned) return; g_bz_scanned = 1;
  int n = 0;
  for (int k = 1; k <= BZ_MAX; k++) {
    char p[96], alt[96]; bz_path(k, p, sizeof p); snprintf(alt, sizeof alt, "app0:bezels/bezel%d.png", k);
    SceIoStat st; g_bz_have[k] = sceIoGetstat(p, &st) >= 0 || sceIoGetstat(alt, &st) >= 0; n += g_bz_have[k];
  }
  char b[8] = {0}; SceUID fd = sceIoOpen(GAME_DIR "/bezel.txt", SCE_O_RDONLY, 0);
  int saved = -1; if (fd >= 0) { sceIoRead(fd, b, 7); sceIoClose(fd); saved = atoi(b); }
  if (saved == 0) g_bz_sel = 0;
  else if (saved > 0 && saved <= BZ_MAX && g_bz_have[saved]) g_bz_sel = saved;
  else { g_bz_sel = 0; for (int k = 1; k <= BZ_MAX; k++) if (g_bz_have[k]) { g_bz_sel = k; break; } }
  dslog("bezels: %d found (bezel1-16.png), using %d", n, g_bz_sel);
}
static volatile int g_bz_next_req;
void gfx_bezel_next(void) { g_bz_next_req = 1; }   // input thread -> applied in compose (GL thread)
static void bz_apply_next(void) {
  bz_scan();
  int k = g_bz_sel;
  do { k = (k + 1) % (BZ_MAX + 1); } while (k != 0 && !g_bz_have[k]);
  g_bz_sel = k;
  SceUID fd = sceIoOpen(GAME_DIR "/bezel.txt", SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0777);
  if (fd >= 0) { char b[8]; int n = snprintf(b, sizeof b, "%d\n", k); sceIoWrite(fd, b, n); sceIoClose(fd); }
  char t[48]; if (k) snprintf(t, sizeof t, "Wallpaper %d", k); else snprintf(t, sizeof t, "Wallpaper OFF");
  void gfx_toast(const char *); gfx_toast(t);
  dslog("bezel: %d", k);
}
static GLuint bz_make_tex(int w, int h, const unsigned char *px) {
  GLuint t; glGenTextures(1, &t); glBindTexture(GL_TEXTURE_2D, t);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
  return t;
}
// background decoding: job 0 = none, 1 = decoding, 2 = decoded (uploading), 3 = failed
static volatile int g_bz_job; static int g_bz_job_sel, g_bz_job_w, g_bz_job_h, g_bz_job_row; static unsigned char *volatile g_bz_job_px;
static GLuint g_bz_new_tex; static uint64_t g_bz_job_t0;
static int bz_decode_thread(SceSize n, void *a) {
  char p[96]; bz_path(g_bz_job_sel, p, sizeof p);
  int w = 0, h = 0; unsigned char *px = load_png(p, &w, &h);
  g_bz_job_w = w; g_bz_job_h = h; g_bz_job_px = px; g_bz_job = px ? 2 : 3;
  return sceKernelExitDeleteThread(0);
}
static void bz_start_job(int sel) {
  g_bz_job_sel = sel; g_bz_job_row = 0; g_bz_job = 1; g_bz_job_t0 = sceKernelGetProcessTimeWide();
  // core 1, lower priority than the game's threads: the decoding never takes time from the main thread (core 0)
  // (build 14: priority 0x10000130 = 208 is outside the user range 64-191 -> 0x80028023, no thread, no wallpaper)
  SceUID t = sceKernelCreateThread("mh_bezel", bz_decode_thread, 0x10000100 + 0x10, 0x40000, 0, 0x20000, NULL);
  if (t < 0 || sceKernelStartThread(t, 0, NULL) < 0) { g_bz_job = 0; g_bz_loaded = sel; dslog("[CPU-bound] [error] bezel: decoding thread not started (%08x)", t); }
}
static void bz_upload_step(void) {   // one strip per frame (68 lines = 255 KiB)
  int w = g_bz_job_w, h = g_bz_job_h;
  if (g_bz_job_row == 0) {
    glGenTextures(1, &g_bz_new_tex); glBindTexture(GL_TEXTURE_2D, g_bz_new_tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
  }
  int rows = h - g_bz_job_row < 68 ? h - g_bz_job_row : 68;
  glBindTexture(GL_TEXTURE_2D, g_bz_new_tex);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, g_bz_job_row, w, rows, GL_RGBA, GL_UNSIGNED_BYTE, g_bz_job_px + (size_t)g_bz_job_row * w * 4);
  g_bz_job_row += rows;
  if (g_bz_job_row >= h) {
    if (g_bz_tex) glDeleteTextures(1, &g_bz_tex);
    g_bz_tex = g_bz_new_tex; g_bz_new_tex = 0; free(g_bz_job_px); g_bz_job_px = NULL;
    g_bz_loaded = g_bz_job_sel; g_bz_job = 0;
    dslog("[OK] bezel %d ready in %.0f ms, decoded on core 1 and uploaded in strips (no main-thread stall)", g_bz_loaded,
          (sceKernelGetProcessTimeWide() - g_bz_job_t0) / 1000.0);
  }
}
static void bp_bezel_draw(void) {
  bz_scan();
  if (g_bz_next_req) { g_bz_next_req = 0; bz_apply_next(); }
  // Wallpaper change: the PNG (960x544) is decoded on another core and uploaded in strips of 68 lines per frame;
  // the previous wallpaper stays until the new one is complete. (Build 13: decoded on the main thread, 0.7-2.6 s
  // stalls when changing it during play.) The first one, at start, is loaded directly.
  if (g_bz_sel != g_bz_loaded && !g_bz_job) {
    if (g_bz_sel <= 0 || g_bz_loaded < 0) {   // OFF, or the first load at start
      if (g_bz_tex) { glDeleteTextures(1, &g_bz_tex); g_bz_tex = 0; }
      g_bz_loaded = g_bz_sel;
      if (g_bz_sel > 0) {
        char p[96]; bz_path(g_bz_sel, p, sizeof p); int w, h; unsigned char *px = load_png(p, &w, &h);
        if (px) { g_bz_tex = bz_make_tex(w, h, px); free(px); dslog("[VMEM-bound] bezel %d loaded: %dx%d (%d KiB of VRAM)", g_bz_sel, w, h, w * h * 4 / 1024); }
        else dslog("[warning] bezel: %s could not be read", p);
      }
    } else bz_start_job(g_bz_sel);
  }
  if (g_bz_job == 2) bz_upload_step();
  else if (g_bz_job == 3) { g_bz_job = 0; g_bz_loaded = g_bz_job_sel; dslog("[warning] bezel %d could not be read", g_bz_job_sel); }
  // TATE: bezel_vertical.png (544x960, portrait): only its top and bottom bands (72 lines each) are drawn, in menus and
  // in play; the landscape wallpapers and the menu bezel are not used.
  if (g_orient) {
    static GLuint vt; static int vs;
    if (!vs) {
      int w, h; unsigned char *px = load_png(GAME_DIR "/bezel_vertical.png", &w, &h);
      if (!px) { vs = -1; dslog("bezel: bezel_vertical.png not found (black bands)"); }
      else { vt = bz_make_tex(w, h, px); free(px); vs = 1; dslog("[VMEM-bound] vertical bezel loaded: %dx%d (%d KiB of VRAM)", w, h, w * h * 4 / 1024); }
    }
    if (vs != 1) return;
    compose_begin(); glDisable(GL_SCISSOR_TEST); glDisable(GL_BLEND);
    glBindTexture(GL_TEXTURE_2D, vt); glColor4f(1, 1, 1, 1);
    float bands[2][2] = {{0, TATE_Y0}, {960 - TATE_Y0, 960}};
    for (int i = 0; i < 2; i++) {
      float y0 = bands[i][0], y1 = bands[i][1], v[8], t[8] = {0, y0 / 960, 1, y0 / 960, 0, y1 / 960, 1, y1 / 960};
      portrait_to_screen(0, y0, &v[0], &v[1]); portrait_to_screen(544, y0, &v[2], &v[3]);
      portrait_to_screen(0, y1, &v[4], &v[5]); portrait_to_screen(544, y1, &v[6], &v[7]);
      glVertexPointer(2, GL_FLOAT, 0, v); glTexCoordPointer(2, GL_FLOAT, 0, t); glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }
    glEnable(GL_BLEND); glEnable(GL_SCISSOR_TEST);
    return;
  }
  // Menus (no zoom): bezel_menu.png (960x544; the game covers x 299-660, sides of 299 px), always (the user's choice:
// fixed in menus; SELECT + R only changes the gameplay wallpaper, 1-16 and OFF).
  static GLuint menu_tex; static int menu_state;   // 0 not tried, 1 loaded, -1 missing
  if (g_vis_h >= g_game_h) {
    if (!menu_state) {
      int w, h; unsigned char *px = load_png(GAME_DIR "/bezel_menu.png", &w, &h);
      if (!px) { menu_state = -1; dslog("bezel: bezel_menu.png not found (menus with black sides)"); }
      else {
        glGenTextures(1, &menu_tex); glBindTexture(GL_TEXTURE_2D, menu_tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, px); free(px); menu_state = 1;
        dslog("[VMEM-bound] menu bezel loaded: %dx%d (%d KiB of VRAM)", w, h, w * h * 4 / 1024);
      }
    }
    if (menu_state != 1) return;
    float xl = g_ox, xr = g_ox + g_game_w * g_sx;
    compose_begin(); glDisable(GL_SCISSOR_TEST); glDisable(GL_BLEND);
    glBindTexture(GL_TEXTURE_2D, menu_tex); glColor4f(1, 1, 1, 1);
    float uL = xl / 960.0f, uR = xr / 960.0f;
    float vL[8] = {0, 0, xl, 0, 0, 544, xl, 544}, tL[8] = {0, 0, uL, 0, 0, 1, uL, 1};
    float vR[8] = {xr, 0, 960, 0, xr, 544, 960, 544}, tR[8] = {uR, 0, 1, 0, uR, 1, 1, 1};
    glVertexPointer(2, GL_FLOAT, 0, vL); glTexCoordPointer(2, GL_FLOAT, 0, tL); glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glVertexPointer(2, GL_FLOAT, 0, vR); glTexCoordPointer(2, GL_FLOAT, 0, tR); glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glEnable(GL_BLEND); glEnable(GL_SCISSOR_TEST);
    return;
  }
  if (!g_bz_tex) return;   // gameplay bezel: only together with the gameplay zoom
  float xl = g_ox, xr = g_ox + g_game_w * g_sx;
  compose_begin(); glDisable(GL_SCISSOR_TEST); glDisable(GL_BLEND);
  glBindTexture(GL_TEXTURE_2D, g_bz_tex); glColor4f(1, 1, 1, 1);
  float uL = xl / 960.0f, uR = xr / 960.0f;
  float vL[8] = {0, 0, xl, 0, 0, 544, xl, 544}, tL[8] = {0, 0, uL, 0, 0, 1, uL, 1};
  float vR[8] = {xr, 0, 960, 0, xr, 544, 960, 544}, tR[8] = {uR, 0, 1, 0, uR, 1, 1, 1};
  glVertexPointer(2, GL_FLOAT, 0, vL); glTexCoordPointer(2, GL_FLOAT, 0, tL); glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  glVertexPointer(2, GL_FLOAT, 0, vR); glTexCoordPointer(2, GL_FLOAT, 0, tR); glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  glEnable(GL_BLEND); glEnable(GL_SCISSOR_TEST);
}
// ---- menu pointer (input.c): white arrow with a dark outline; slightly smaller while x is held ----
static void pointer_draw(void) {
  extern int input_pointer(float *, float *);
  float gx, gy; int st = input_pointer(&gx, &gy);
  if (!st || g_orient) return;
  float X = g_ox + gx * g_sx, Y = g_oy + gy * g_sy, k = st == 2 ? 0.8f : 1.0f;
  float out[6] = {X - 2 * k, Y - 3 * k, X - 2 * k, Y + 27 * k, X + 21 * k, Y + 20 * k};
  float in[6] = {X, Y, X, Y + 22 * k, X + 16 * k, Y + 17 * k};
  compose_begin(); glDisable(GL_SCISSOR_TEST); glDisable(GL_TEXTURE_2D); glDisableClientState(GL_TEXTURE_COORD_ARRAY);
  glColor4f(0.1f, 0.05f, 0.0f, 0.9f); glVertexPointer(2, GL_FLOAT, 0, out); glDrawArrays(GL_TRIANGLES, 0, 3);
  if (st == 2) glColor4f(1.0f, 0.85f, 0.3f, 1); else glColor4f(1, 1, 1, 1);
  glVertexPointer(2, GL_FLOAT, 0, in); glDrawArrays(GL_TRIANGLES, 0, 3);
  glColor4f(1, 1, 1, 1); glEnableClientState(GL_TEXTURE_COORD_ARRAY); glEnable(GL_TEXTURE_2D); glEnable(GL_SCISSOR_TEST);
}
// ---- Short on-screen notice (control type change) ----
// gfx_toast can be called from any thread: it only copies the text; the texture is built in compose_frame (main thread).
#define TOAST_W 320
#define TOAST_H 40
static char g_toast_txt[64]; static volatile int g_toast_new; static int g_toast_frames; static GLuint g_toast_tex;
void gfx_toast(const char *t) { snprintf(g_toast_txt, sizeof g_toast_txt, "%s", t); g_toast_new = 1; }
static void toast_draw(void) {
  if (g_toast_new) {
    g_toast_new = 0;
    uint8_t *px = malloc(TOAST_W * TOAST_H * 4);
    if (px) {
      for (int i = 0; i < TOAST_W * TOAST_H; i++) { px[i*4] = px[i*4+1] = px[i*4+2] = 0; px[i*4+3] = 190; }
      font_draw(px, TOAST_W, TOAST_H, TOAST_W * 4, g_toast_txt, 0, (TOAST_H - font_line_height(22)) / 2, TOAST_W, 22,
                0xFFFFFFFF, 1, TOAST_W, 1);
      if (!g_toast_tex) glGenTextures(1, &g_toast_tex);
      glBindTexture(GL_TEXTURE_2D, g_toast_tex);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
      glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, TOAST_W, TOAST_H, 0, GL_RGBA, GL_UNSIGNED_BYTE, px); free(px);
      g_toast_frames = 120;   // ~2 s a 60 FPS
    }
  }
  if (g_toast_frames <= 0) return;
  g_toast_frames--;
  float a = g_toast_frames < 30 ? g_toast_frames / 30.0f : 1.0f;
  float x0 = (960 - TOAST_W) / 2, y0 = 24;
  float v[8] = {x0, y0, x0 + TOAST_W, y0, x0, y0 + TOAST_H, x0 + TOAST_W, y0 + TOAST_H}, t[8] = {0, 0, 1, 0, 0, 1, 1, 1};
  if (g_orient) {   // TATE: upright for the player, in the top band (portrait)
    float px0 = (544 - TOAST_W) / 2.0f, py0 = (TATE_Y0 - TOAST_H) / 2.0f;
    portrait_to_screen(px0, py0, &v[0], &v[1]); portrait_to_screen(px0 + TOAST_W, py0, &v[2], &v[3]);
    portrait_to_screen(px0, py0 + TOAST_H, &v[4], &v[5]); portrait_to_screen(px0 + TOAST_W, py0 + TOAST_H, &v[6], &v[7]);
  }
  compose_begin(); glDisable(GL_SCISSOR_TEST); glEnable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  glBindTexture(GL_TEXTURE_2D, g_toast_tex); glColor4f(1, 1, 1, a);
  glVertexPointer(2, GL_FLOAT, 0, v); glTexCoordPointer(2, GL_FLOAT, 0, t); glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  glColor4f(1, 1, 1, 1); glEnable(GL_SCISSOR_TEST);
}
// ---- Options menu (overlay.c draws the panel into an RGBA image; shown centred, upright in YOKO and TATE) ----
static float ov_tate_scale(int w, int h) { float k = 1; if (w > 540) k = 540.0f / w; if (h * k > 956) k = 956.0f / h; return k; }
static void overlay_draw(void) {
  extern const uint8_t *ov_pixels(int *, int *, int *);
  static GLuint tex; int w, h, dirty; const uint8_t *px = ov_pixels(&w, &h, &dirty);
  if (!px) return;
  if (!tex) { glGenTextures(1, &tex); glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE); dirty = 1; }
  glBindTexture(GL_TEXTURE_2D, tex);
  if (dirty) glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
  float v[8], t[8] = {0, 0, 1, 0, 0, 1, 1, 1};
  if (!g_orient) { float x0 = (960 - w) / 2.0f, y0 = (544 - h) / 2.0f;
    v[0] = x0; v[1] = y0; v[2] = x0 + w; v[3] = y0; v[4] = x0; v[5] = y0 + h; v[6] = x0 + w; v[7] = y0 + h; }
  else { float k = ov_tate_scale(w, h), sw = w * k, sh = h * k, px0 = (544 - sw) / 2.0f, py0 = (960 - sh) / 2.0f;   // (Highscores: 900 px wide, scaled down)
    portrait_to_screen(px0, py0, &v[0], &v[1]); portrait_to_screen(px0 + sw, py0, &v[2], &v[3]);
    portrait_to_screen(px0, py0 + sh, &v[4], &v[5]); portrait_to_screen(px0 + sw, py0 + sh, &v[6], &v[7]); }
  compose_begin(); glDisable(GL_SCISSOR_TEST); glEnable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA); glColor4f(1, 1, 1, 1);
  glVertexPointer(2, GL_FLOAT, 0, v); glTexCoordPointer(2, GL_FLOAT, 0, t); glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  glEnable(GL_SCISSOR_TEST);
}
// Vita screen point -> controls panel point (for touches on the menu)
void gfx_screen_to_panel(float X, float Y, float *px, float *py) {
  int w, h; extern void ov_size(int *, int *); ov_size(&w, &h);   // panel size (overlay.c PW x PH)
  if (!g_orient) { *px = X - (960 - w) / 2.0f; *py = Y - (544 - h) / 2.0f; return; }
  float qx, qy; if (g_orient == 1) { qx = 544 - Y; qy = X; } else { qx = Y; qy = 960 - X; }
  float k = ov_tate_scale(w, h);
  *px = (qx - (544 - w * k) / 2.0f) / k; *py = (qy - (960 - h * k) / 2.0f) / k;
}
static void compose_frame(void) {
  GLboolean blend = glIsEnabled(GL_BLEND), tex2d = glIsEnabled(GL_TEXTURE_2D), scis = glIsEnabled(GL_SCISSOR_TEST),
            alpha = glIsEnabled(GL_ALPHA_TEST), va = glIsEnabled(GL_VERTEX_ARRAY), ca = glIsEnabled(GL_COLOR_ARRAY),
            ta = glIsEnabled(GL_TEXTURE_COORD_ARRAY);
  uint64_t t0 = sceKernelGetProcessTimeWide();
  GLboolean depth = glIsEnabled(GL_DEPTH_TEST);
  { // game frame (offscreen 320x480) -> Vita screen, scaled once
    extern int pad_run_active(void), input_zoom_on(void);
    int want = (!g_orient && pad_run_active() && input_zoom_on() && g_game_h == 480) ? ZOOM_ROWS : g_game_h;
    if (want != g_vis_h) { layout_for(want); dslogv("zoom: %d visible rows, scale x%.3f", want, g_sx); }
    glBindFramebuffer(GL_FRAMEBUFFER, 0); glDisable(GL_SCISSOR_TEST); glDisable(GL_DEPTH_TEST); glViewport(0, 0, 960, 544);
    glClearColor(0, 0, 0, 1); glClear(GL_COLOR_BUFFER_BIT); glClearColor(g_cc[0], g_cc[1], g_cc[2], g_cc[3]);
    if (g_main_tex) {
      compose_begin(); glDisable(GL_BLEND);
      float vb = 1.0f - (g_vis_h < g_game_h ? g_vis_h - 0.5f : (float)g_vis_h) / g_game_h;
      // (zoomed: the last Vita line samples game row 425 only; with the full 426 rows, bilinear filtering blended in
      //  row 426, the first row of the ornament, as a faint line at the bottom; build 9 epilogue)
      float v[8], t[8] = {0, 1, 1, 1, 0, vb, 1, vb};
      map_rect(0, 0, g_game_w, g_vis_h, v);
      glBindTexture(GL_TEXTURE_2D, g_main_tex); glColor4f(1, 1, 1, 1);
      glVertexPointer(2, GL_FLOAT, 0, v); glTexCoordPointer(2, GL_FLOAT, 0, t);
      glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
      glEnable(GL_BLEND);
    }
  }
#if GAME_DS
  if (g_play_frame) bezel_load(); else if (!g_bezel_state) bezel_load();
  { extern int ui_cursor_visible(void); g_cursor_vis = ui_cursor_visible(); }
  bezel_draw();
#endif
#if !GAME_DS
  bp_bezel_draw();
#endif
  g_frame_no++; g_play_frame = 0; if (g_since_play < 1000) g_since_play++;
  ui_compose();
#if !GAME_DS
  pointer_draw();
#endif
  toast_draw();
#if !GAME_DS
  overlay_draw();
#endif
  marker_draw();
  compose_end(blend, tex2d, scis, alpha, va, ca, ta);
  if (depth) glEnable(GL_DEPTH_TEST);
  static uint64_t acc, n; acc += sceKernelGetProcessTimeWide() - t0;
  if (++n == 300) { void ui_render_report(void); ui_render_report(); dslogv("%s UIKit composition: %.2f ms per frame", acc / n > 2000 ? "[CPU-bound]" : "[OK]", acc / 1000.0 / n); acc = n = 0; }
}
// writes one texture as PNG (drawn 1:1 into a temporary framebuffer and read back, alpha included)
static void dump_texture(GLuint tex, int w, int h, const char *path) {
  if (w <= 0 || h <= 0 || w > 2048 || h > 2048) return;
  uint8_t *px = malloc(w * h * 4); if (!px) return;
  GLuint ct, fbo; glGenTextures(1, &ct); glBindTexture(GL_TEXTURE_2D, ct);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
  glGenFramebuffers(1, &fbo); glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, ct, 0);
  glViewport(0, 0, w, h); glDisable(GL_SCISSOR_TEST); glDisable(GL_BLEND); glDisable(GL_ALPHA_TEST); glEnable(GL_TEXTURE_2D);
  glMatrixMode(GL_PROJECTION); glPushMatrix(); glLoadIdentity(); glOrthof(0, w, 0, h, -1, 1);
  glMatrixMode(GL_MODELVIEW); glPushMatrix(); glLoadIdentity();
  glClearColor(0, 0, 0, 0); glClear(GL_COLOR_BUFFER_BIT);
  float v[8] = {0, 0, (float)w, 0, 0, (float)h, (float)w, (float)h}, t[8] = {0, 0, 1, 0, 0, 1, 1, 1};
  glEnableClientState(GL_VERTEX_ARRAY); glEnableClientState(GL_TEXTURE_COORD_ARRAY); glDisableClientState(GL_COLOR_ARRAY);
  glBindTexture(GL_TEXTURE_2D, tex); glColor4f(1, 1, 1, 1);
  glVertexPointer(2, GL_FLOAT, 0, v); glTexCoordPointer(2, GL_FLOAT, 0, t); glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px);
  glMatrixMode(GL_PROJECTION); glPopMatrix(); glMatrixMode(GL_MODELVIEW); glPopMatrix();
  glBindFramebuffer(GL_FRAMEBUFFER, 0); glDeleteFramebuffers(1, &fbo); glDeleteTextures(1, &ct);
  SceUID fd = sceIoOpen(path, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0777);
  if (fd >= 0) { stbi_write_png_to_func(shot_write, &fd, w, h, 4, px, w * 4); sceIoClose(fd); }
  free(px);
}
static void dump_finish(void) {
  char path[128]; sceIoMkdir(GAME_DIR "/dump", 0777);
  uint64_t t0 = sceKernelGetProcessTimeWide();
  // screen (as composed by the port, before the swap)
  { uint8_t *px = malloc(960 * 544 * 4);
    if (px) { glBindFramebuffer(GL_FRAMEBUFFER, 0); glReadPixels(0, 0, 960, 544, GL_RGBA, GL_UNSIGNED_BYTE, px);
      for (int y = 0; y < 272; y++) for (int x = 0; x < 960 * 4; x++) { uint8_t t = px[y * 3840 + x]; px[y * 3840 + x] = px[(543 - y) * 3840 + x]; px[(543 - y) * 3840 + x] = t; }
      for (int i = 0; i < 960 * 544; i++) px[i * 4 + 3] = 255;
      snprintf(path, sizeof path, GAME_DIR "/dump/dump_%03d.png", g_dump_no);
      SceUID fd = sceIoOpen(path, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0777);
      if (fd >= 0) { stbi_write_png_to_func(shot_write, &fd, 960, 544, 4, px, 960 * 4); sceIoClose(fd); }
      free(px); } }
  // textures used in the frame
  GLboolean blend = glIsEnabled(GL_BLEND), tex2d = glIsEnabled(GL_TEXTURE_2D), scis = glIsEnabled(GL_SCISSOR_TEST), alpha = glIsEnabled(GL_ALPHA_TEST),
            va = glIsEnabled(GL_VERTEX_ARRAY), ca = glIsEnabled(GL_COLOR_ARRAY), ta = glIsEnabled(GL_TEXTURE_COORD_ARRAY);
  for (int k = 0; k < g_dump_ntex; k++) {
    GLuint id = g_dump_tex[k]; if (id >= TEXNAMES || !g_tex_w[id]) continue;
    snprintf(path, sizeof path, GAME_DIR "/dump/tex_%03d_%u.png", g_dump_no, id);
    dump_texture(id, g_tex_w[id], g_tex_h[id], path);
    dump_printf("texture %u: %s %ux%u -> %s\n", id, g_tex_file[id], g_tex_w[id], g_tex_h[id], path);
  }
  if (!blend) glDisable(GL_BLEND); else glEnable(GL_BLEND); glBlendFunc(g_bs, g_bd);
  if (!tex2d) glDisable(GL_TEXTURE_2D); if (scis) glEnable(GL_SCISSOR_TEST); if (alpha) glEnable(GL_ALPHA_TEST);
  if (!va) glDisableClientState(GL_VERTEX_ARRAY); if (!ta) glDisableClientState(GL_TEXTURE_COORD_ARRAY); if (ca) glEnableClientState(GL_COLOR_ARRAY);
  if (g_vp_[0].p) glVertexPointer(g_vp_[0].sz, g_vp_[0].ty, g_vp_[0].st, g_vp_[0].p);
  if (g_vp_[1].p) glColorPointer(g_vp_[1].sz, g_vp_[1].ty, g_vp_[1].st, g_vp_[1].p);
  if (g_vp_[2].p) glTexCoordPointer(g_vp_[2].sz, g_vp_[2].ty, g_vp_[2].st, g_vp_[2].p);
  glColor4f(g_col[0], g_col[1], g_col[2], g_col[3]); glClearColor(g_cc[0], g_cc[1], g_cc[2], g_cc[3]);
  glBindTexture(GL_TEXTURE_2D, ts_get()->tex); glViewport(0, 0, 960, 544);
  snprintf(path, sizeof path, GAME_DIR "/dump/dump_%03d.txt", g_dump_no);
  SceUID fd = sceIoOpen(path, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0777);
  if (fd >= 0) { sceIoWrite(fd, g_dump_buf, g_dump_len); sceIoClose(fd); }
  dslog("frame dump %d written: %s (%d KiB, %d textures) in %.1f s", g_dump_no, path, g_dump_len >> 10, g_dump_ntex,
        (sceKernelGetProcessTimeWide() - t0) / 1e6);
  free(g_dump_buf); g_dump_buf = NULL; g_dump_no++;
  gl_bind_fb_raw(g_cur_fb);
}
static uint32_t g_frames, g_t0;
int input_take_shot_request(void);
uint64_t g_t_compose, g_t_swap;   // µs per 5 s, reported by uikit.c (frame time breakdown)
// ---- FRAME DELAY pacing (stage 5) ----
// Before the next frame starts (button poll, then +[GameMain MainLoop]), wait until at most q of our frames are
// waiting for the display: 1V q = 0 (the answer to a press is on the screen 1 refresh later), 2V q = 1 (2 refreshes,
// like the arcade board), 3V no wait (up to 2 queued, 3 refreshes).
// A frame whose work does not fit is shown a refresh late; waiting after it would round every slow frame up to a
// whole refresh and cost frame rate (build 1y, 2V in heavy parts). So:
//  - "paced": frames start right after the wait, aligned to a vblank. Such a frame is late if it reaches the screen
//    later than start + intended slowdown + (q + 1) refreshes (+ half a refresh: lateness comes in whole refreshes).
//    A late frame switches to "free" (one more frame may wait: 1V works like 2V, 2V like 3V) and the largest work time that was on time is learned
//    (lowered when a frame with less work was late).
//  - "free": back to "paced" after 30 frames in a row whose work fits that learned time (or after 300 frames).
// "Work" = from the frame start to the end of vglSwapBuffers, minus the game's intended slowdown (Wait Control).
#define REFRESH_US 16683
volatile uint32_t g_isleep_frame;   // intended slowdown slept in the current frame (us)
uint64_t g_t_isleep; uint32_t g_isleep_hist[4];   // per 5 s: total, frames held 0 / +1 / +2 / +3 or more refreshes
uint32_t g_n_paced, g_n_free, g_n_late, g_n_repace;
void slowdown_note(unsigned us, int n) {   // after every +[GameMain MainLoop] (mushi.c); n = 0 when it did not decide
  if (n <= 0) return;
  g_isleep_frame += us; g_t_isleep += us;
  g_isleep_hist[n - 1 > 3 ? 3 : n - 1]++;
}
static uint64_t g_fstart, g_start_of[64]; static uint32_t g_sleep_of[64], g_work_of[64]; static uint8_t g_paced_of[64];
static int g_free; static uint32_t g_ok_work, g_light, g_eval;
static void pace_frame(uint64_t now) {
  uint32_t k = g_swaps;   // the frame just handed over
  g_start_of[k & 63] = g_fstart; g_sleep_of[k & 63] = g_isleep_frame;
  uint64_t w = now - g_fstart; w = w > g_isleep_frame ? w - g_isleep_frame : 0;
  g_work_of[k & 63] = (uint32_t)(w > 0xffffffffu ? 0xffffffffu : w); g_paced_of[k & 63] = g_fstart && !g_free;
  if (g_fd_mode < 2 && g_mk_valid) {
    uint32_t q = (uint32_t)g_fd_mode;
    // judge the paced frames that reached the screen since the last call
    if ((int32_t)(g_shown - g_eval) > 60) g_eval = g_shown - 60;
    for (; (int32_t)(g_shown - g_eval) > 0; ) {
      uint32_t j = ++g_eval;
      if (!g_paced_of[j & 63] || (int32_t)(k - j) >= 60) continue;
      uint64_t lim = g_start_of[j & 63] + g_sleep_of[j & 63] + (q + 1) * REFRESH_US + REFRESH_US / 2;
      // Late by itself only if a refresh went by with no new frame just before it. A frame shown on the refresh
      // right after the previous one only inherited that one's delay (build 2a: one late frame made the following
      // ones count as late too, lowered the learned time and kept the mode "free" 55 % of the time).
      int own = g_show_t[j & 63] > g_show_t[(j - 1) & 63] + REFRESH_US + REFRESH_US / 2;
      if (g_show_t[j & 63] > lim && own) {
        g_n_late++; if (!g_free) g_free = 1; g_light = 0;
        if (g_work_of[j & 63] <= g_ok_work) g_ok_work = g_work_of[j & 63] > 500 ? g_work_of[j & 63] - 500 : 0;
      } else if (g_work_of[j & 63] > g_ok_work) g_ok_work = g_work_of[j & 63];
      g_paced_of[j & 63] = 0;
    }
    if (g_free) {   // (also a retry every 300 free frames, so a wrong learned time cannot keep it free forever)
      if (g_work_of[k & 63] <= g_ok_work) ++g_light; else g_light = 0;
      if (g_light >= 30 || ++g_free > 300) { g_free = 0; g_light = 0; g_n_repace++; }
    }
    uint32_t qe = g_free ? q + 1 : q;   // free: one more frame may wait (1V works like 2V, 2V like 3V)
    if (qe < 2) {
      uint64_t w0 = sceKernelGetProcessTimeWide(), t = w0;
      while ((int32_t)(g_swaps - g_shown) > (int32_t)qe && g_mk_valid && t - w0 < 50000) { sceKernelDelayThread(200); t = sceKernelGetProcessTimeWide(); }
      g_t_pace += t - w0; g_n_pace++; if (t - w0 >= 50000) g_n_pace_to++;
    }
    if (g_free) g_n_free++; else g_n_paced++;
  }
  g_fstart = sceKernelGetProcessTimeWide(); g_isleep_frame = 0;
}
void gfx_present(void) {
  gfx_phase_frame_end();
  gl_enter();
  extern int threads_is_main(void);
  uint64_t p0 = sceKernelGetProcessTimeWide();
  if (threads_is_main()) compose_frame();
  if (input_take_shot_request()) take_screenshot();
  if (g_draw_dump == 1) dump_finish();
  uint64_t p1 = sceKernelGetProcessTimeWide();
  vglSwapBuffers(GL_FALSE); g_swaps++;
  gl_leave();
  uint64_t p2 = sceKernelGetProcessTimeWide();   // (the 2V wait below is reported apart, not as swap time)
  pace_frame(p2);
  g_t_compose += p1 - p0; g_t_swap += p2 - p1;
  if (g_draw_dump == 1) { g_draw_dump = 0; g_draw_dump_quads = 0; }
  else if (g_draw_dump == 2) {
    g_dump_cap = 8 << 20; g_dump_buf = malloc(g_dump_cap); g_dump_len = 0; g_dump_ntex = 0;
    if (g_dump_buf) { g_draw_dump = 1; dump_printf("frame dump %d: game screen %dx%d, frame %u\n", g_dump_no, g_game_w, g_game_h, g_frame_no); }
    else { g_draw_dump = 0; dslog("[RAM-bound] frame dump: no memory for the buffer"); }
  }
  g_frames++;
  uint32_t now = sceKernelGetProcessTimeLow();
  if (!g_t0) g_t0 = now;
  if (now - g_t0 >= 5000000) {
    float fps = g_frames * 1e6f / (now - g_t0);
    extern const char *g_frame_bound;   // tag of the latest frame-time breakdown (uikit.c)
    (void)fps; (void)g_frame_bound;   // the FPS line is printed by uikit.c with the frame-time line of the same window (build 2b)
    gfx_drawing_report();
    g_frames = 0; g_t0 = now;
  }
}

// ---- framebuffers / renderbuffers OES ----
static void ios_glGenFramebuffersOES(GLsizei n, GLuint *ids) { gl_enter(); glGenFramebuffers(n, ids); gl_leave(); }
static void ios_glDeleteFramebuffersOES(GLsizei n, const GLuint *ids) {
  for (int k = 0; k < n; k++) for (int i = 0; i < MAXFB; i++) if (g_fbs[i].fb == ids[k]) g_fbs[i].fb = 0;
  glDeleteFramebuffers(n, ids);
}
static void gl_bind_fb_raw(GLuint fb) { g_cur_fb = fb; glBindFramebuffer(GL_FRAMEBUFFER, fb_is_screen(fb) ? main_fbo() : fb); apply_vp_sc(); }
static void ios_glBindFramebufferOES(GLenum t, GLuint fb) { gl_enter(); gc(GC_STATE, 1); gc_dirty(); ts_get()->fb = fb; gl_bind_fb_raw(fb); gl_leave(); }
static void ios_glGenRenderbuffersOES(GLsizei n, GLuint *ids) {
  for (int k = 0; k < n; k++) {
    ids[k] = g_next_rb++;
    for (int i = 0; i < MAXRB; i++) if (!g_rbs[i].id) { g_rbs[i].id = ids[k]; break; }
  }
}
static void ios_glBindRenderbufferOES(GLenum t, GLuint rb) { g_cur_rb = rb; ts_get()->rb = rb; }
static void ios_glRenderbufferStorageOES(GLenum t, GLenum fmt, GLsizei w, GLsizei h) {
  for (int i = 0; i < MAXRB; i++) if (g_rbs[i].id == g_cur_rb) { g_rbs[i].w = w; g_rbs[i].h = h; }
  dslogv("[VMEM-bound] glRenderbufferStorageOES fmt=%#x %dx%d (ignorado)", fmt, w, h);
}
static void ios_glFramebufferRenderbufferOES(GLenum t, GLenum att, GLenum rbt, GLuint rb) {
  if (att != 0x8CE0) return;   // only COLOR_ATTACHMENT0 matters
  for (int i = 0; i < MAXFB; i++) if (g_fbs[i].fb == g_cur_fb) { g_fbs[i].color_rb = rb; g_fbs[i].color_tex = 0; gl_enter(); gl_bind_fb_raw(g_cur_fb); gl_leave(); return; }
  for (int i = 0; i < MAXFB; i++) if (!g_fbs[i].fb) { g_fbs[i].fb = g_cur_fb; g_fbs[i].color_rb = rb; g_fbs[i].color_tex = 0; gl_enter(); gl_bind_fb_raw(g_cur_fb); gl_leave(); return; }
}
static GLuint g_rt_tex[8]; static int g_rt_n;   // textures used as render targets (playfield FBO "A")
static int is_rt_tex(GLuint t) { for (int i = 0; i < g_rt_n; i++) if (g_rt_tex[i] == t) return 1; return 0; }
static void ios_glFramebufferTexture2DOES(GLenum t, GLenum att, GLenum tt, GLuint tex, GLint lvl) {
  if (screen_bound()) { dslog("[error] render-to-texture on the screen framebuffer"); return; }
  if (tex && !is_rt_tex(tex) && g_rt_n < 8) g_rt_tex[g_rt_n++] = tex;
  if (att == 0x8CE0) {   // COLOR_ATTACHMENT0: remember that this FBO has a colour texture
    int done = 0;
    for (int i = 0; i < MAXFB && !done; i++) if (g_fbs[i].fb == g_cur_fb) { g_fbs[i].color_tex = tex; done = 1; }
    for (int i = 0; i < MAXFB && !done; i++) if (!g_fbs[i].fb) { g_fbs[i].fb = g_cur_fb; g_fbs[i].color_rb = 0; g_fbs[i].color_tex = tex; done = 1; }
  }
  gl_enter(); glFramebufferTexture2D(GL_FRAMEBUFFER, att, tt, tex, lvl); gl_leave();
}
static GLenum ios_glCheckFramebufferStatusOES(GLenum t) { return screen_bound() ? GL_FRAMEBUFFER_COMPLETE : glCheckFramebufferStatus(GL_FRAMEBUFFER); }
static void ios_glGetRenderbufferParameterivOES(GLenum t, GLenum p, GLint *v) {
  for (int i = 0; i < MAXRB; i++) if (g_rbs[i].id == g_cur_rb) {
    if (p == 0x8D42) { *v = g_rbs[i].w; return; }      // WIDTH
    if (p == 0x8D43) { *v = g_rbs[i].h; return; }      // HEIGHT
  }
  *v = 0;
}
static void ios_glGetIntegerv(GLenum p, GLint *v) {
  if (p == 0x8CA6) { *v = g_cur_fb; return; }           // FRAMEBUFFER_BINDING_OES
  if (p == 0x0BA2) { memcpy(v, g_vp, 16); return; }     // GL_VIEWPORT (game values)
  if (p == 0x0C10) { memcpy(v, g_sc, 16); return; }     // GL_SCISSOR_BOX
  if (p == 0x8CA7) { *v = g_cur_rb; return; }           // RENDERBUFFER_BINDING_OES
  glGetIntegerv(p, v);
}

// ---- viewport / scissor scaled when the target is the screen ----
// In GL, viewport and scissor are global state, not per framebuffer. The game sets the viewport
// BEFORE binding its intermediate FBO, so the "game" values are stored and translated
// every time the target changes (screen -> scaled and centred; FBO -> as is).
static void apply_vp_sc(void) {   // the screen is an offscreen target at the game's resolution: no scaling here
  glViewport(g_vp[0], g_vp[1], g_vp[2], g_vp[3]);
  glScissor(g_sc[0], g_sc[1], g_sc[2], g_sc[3]);
}
static void ios_glViewport(GLint x, GLint y, GLsizei w, GLsizei h) {
  gl_enter(); gc(GC_STATE, 1); gc_dirty(); g_vp[0] = x; g_vp[1] = y; g_vp[2] = w; g_vp[3] = h; apply_vp_sc(); gl_leave();
}
static void ios_glScissor(GLint x, GLint y, GLsizei w, GLsizei h) {
  { static int n; if (n < 30 && !(x == 0 && y == 0 && (w == 320 || w == 512 || w == 1024))) { n++;
      dslogv("diag: glScissor(%d,%d,%d,%d) on fb %u%s from game+%#x", x, y, w, h, g_cur_fb, screen_bound() ? " (screen)" : "",
            GAMEADDR(__builtin_return_address(0))); } }
  // History: the game clips its scrolling text to (0,91,320,373) = game rows 16-389, under the "HISTORY" title.
  // On the iPhone/iPad the text is never seen over the title or under the bottom bar: it shows only between the two
  // gold lines (rows ~57-407 measured on the user's iPad 4 video). The same window is used here.
  if (x == 0 && y == 91 && w == 320 && h == 373) {
    static int once; if (!once) { once = 1; dslog("History: text window rows 57-407 (as on iOS)"); }
    y = 480 - 407; h = 407 - 57;
  }
  gl_enter(); gc(GC_STATE, 1); gc_dirty(); g_sc[0] = x; g_sc[1] = y; g_sc[2] = w; g_sc[3] = h; apply_vp_sc(); gl_leave();
}

// ---- functions with float: iOS convention (floats in integer registers) ----
SOFTFP static void ios_glClearColor(float r, float g, float b, float a) { gl_enter(); g_cc[0] = r; g_cc[1] = g; g_cc[2] = b; g_cc[3] = a; glClearColor(r, g, b, a); gl_leave(); }
SOFTFP static void ios_glColor4f(float r, float g, float b, float a) { gl_enter(); gc(GC_COLOR, 1); if (r != g_col[0] || g != g_col[1] || b != g_col[2] || a != g_col[3]) gc_dirty(); g_col[0] = r; g_col[1] = g; g_col[2] = b; g_col[3] = a; glColor4f(r, g, b, a); gl_leave(); }
SOFTFP static void ios_glOrthof(float l, float r, float b, float t, float n, float f) { gl_enter(); gc(GC_MATRIX, 1); gc_dirty(); glOrthof(l, r, b, t, n, f); gl_leave(); }
SOFTFP static void ios_glTranslatef(float x, float y, float z) { gl_enter(); gc(GC_MATRIX, 1); gc_dirty(); glTranslatef(x, y, z); gl_leave(); }
SOFTFP static void ios_glTexParameterf(GLenum t, GLenum p, float v) { gl_enter(); gc(GC_STATE, 1); gc_dirty(); glTexParameterf(t, p, v); gl_leave(); }
SOFTFP static void ios_glAlphaFunc(GLenum f, float r) { gl_enter(); gc(GC_STATE, 1); gc_dirty(); glAlphaFunc(f, r); gl_leave(); }

#define WV(name, params, args) static void w_##name params { gl_enter(); name args; gl_leave(); }
#define WR(ret, name, params, args) static ret w_##name params { gl_enter(); ret r = name args; gl_leave(); return r; }
static void w_glBindTexture(GLenum t, GLuint tex) { gl_enter(); gc(GC_BIND, 1); if (tex != g_last_tex) { g_last_tex = tex; gc(GC_BINDCHG, 1); gc_dirty(); }
  if (t == GL_TEXTURE_2D) ts_get()->tex = tex; glBindTexture(t, tex); gl_leave(); }
WV(glBindBuffer, (GLenum a, GLuint b), (a, b))
static void w_glBlendFunc(GLenum a, GLenum b) { gl_enter(); gc(GC_STATE, 1); if (a != g_bs || b != g_bd) gc_dirty(); g_bs = a; g_bd = b; glBlendFunc(a, b); gl_leave(); }
static void w_glClear(GLbitfield a) { gl_enter(); if (!fb_skip("glClear")) glClear(a); gl_leave(); }
static void w_glColorPointer(GLint a, GLenum b, GLsizei c, const void *d) { gl_enter(); gc(GC_PTR, 1); if (g_vp_[1].sz != a || g_vp_[1].ty != b || g_vp_[1].st != c) gc_dirty(); g_vp_[1].sz = a; g_vp_[1].ty = b; g_vp_[1].st = c; g_vp_[1].p = d; glColorPointer(a, b, c, d); gl_leave(); }
static uint32_t g_tex_bytes, g_tex_count;
static void tex_log(const char *what, GLenum fmt, GLenum type, int w, int h, uint32_t bytes) {
  GLenum e = glGetError();
  g_tex_count++; g_tex_bytes += bytes;
  TState *t = ts_get();
  if (e) dslog("[VMEM-bound] [error] texture upload failed: %s tex=%u %dx%d fmt=%#x type=%#x err=%#x (VRAM exhaustion?) free VRAM %u KiB, RAM %u KiB",
               what, t->tex, w, h, fmt, type, e, (unsigned)(vglMemFree(VGL_MEM_VRAM) >> 10), (unsigned)(vglMemFree(VGL_MEM_RAM) >> 10));
  // load trace (diagnostics build): every texture the game uploads, with the data*.bin it came from
  extern volatile int g_cur_loadid;
  dslog("[VMEM-bound] texture %u <- loadId %d %dx%d type=%#x (%u KiB) | %u textures, %u KiB | free VRAM %u KiB, RAM %u KiB",
        t->tex, g_cur_loadid, w, h, type, bytes >> 10, g_tex_count, g_tex_bytes >> 10,
        (unsigned)(vglMemFree(VGL_MEM_VRAM) >> 10), (unsigned)(vglMemFree(VGL_MEM_RAM) >> 10));
  if (0)
    dslogv("%s%s tex=%u %dx%d fmt=%#x type=%#x thread=%#x err=%#x | total %u textures, %u KiB (free VRAM %u KiB)",
          e ? "[VMEM-bound] [error] " : "", what, t->tex, w, h, fmt, type, t->tid, e, g_tex_count, g_tex_bytes >> 10,
          (unsigned)(vglMemFree(VGL_MEM_VRAM) >> 10));
}
static void w_glCompressedTexImage2D(GLenum a, GLint b, GLenum c, GLsizei d, GLsizei e, GLint f, GLsizei g, const void *h) {
  gl_enter(); glCompressedTexImage2D(a, b, c, d, e, f, g, h); if (!b) tex_log("glCompressedTexImage2D", c, 0, d, e, g); gl_leave();
}
static void w_glDeleteTextures(GLsizei a, const GLuint *b) {
  gl_enter(); if (a > 0) dslogv("glDeleteTextures %d (first=%u) thread=%#x", a, b[0], ts_get()->tid); glDeleteTextures(a, b); gl_leave();
}
static void w_glDisable(GLenum a) { gl_enter(); gc(GC_STATE, 1); gc_dirty(); glDisable(a); gl_leave(); }
static void w_glDisableClientState(GLenum a) { gl_enter(); gc(GC_STATE, 1); gc_dirty(); glDisableClientState(a); gl_leave(); }
// ---- dump of one frame's draw calls (diagnostics: SELECT+TRIANGLE, verbose builds) to locate touch buttons and frame pieces ----

static float vget(const struct VP *v, int i, int k) {
  const uint8_t *b = (const uint8_t *)v->p; int st = v->st ? v->st : v->sz * (v->ty == GL_FLOAT ? 4 : v->ty == GL_SHORT ? 2 : 1);
  const uint8_t *e = b + i * st;
  if (v->ty == GL_FLOAT) return ((const float *)e)[k];
  if (v->ty == GL_SHORT) return ((const int16_t *)e)[k];
  if (v->ty == GL_FIXED) return ((const int32_t *)e)[k] / 65536.0f;
  return ((const uint8_t *)e)[k];
}
static void w_glDrawArrays(GLenum a, GLint b, GLsizei c) {
  gl_enter();
  if (g_pd && g_gc_ph >= 0) {   // drawing detail
    gc(GC_DRAW, 1); gc(GC_VERT, (uint32_t)c); gc(a == GL_TRIANGLES ? GC_TRI : a == GL_TRIANGLE_STRIP ? GC_STRIP : GC_STATE, a == GL_TRIANGLES || a == GL_TRIANGLE_STRIP ? 1 : 0);
    if (!g_gl_dirty && a == g_last_mode) { gc(GC_BATCH, 1); if (b == g_last_end) gc(GC_CONTIG, 1); }
    g_gl_dirty = 0; g_last_mode = a; g_last_end = b + c;
  }
  if (fb_skip("glDrawArrays")) { gl_leave(); return; }
  if (g_draw_dump == 1 && g_vp_[0].p) {
    float x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9, u0 = 1e9, v0 = 1e9, u1 = -1e9, v1 = -1e9;
    for (int i = b; i < b + c && i < b + 4096; i++) {
      float x = vget(&g_vp_[0], i, 0), y = vget(&g_vp_[0], i, 1);
      if (x < x0) x0 = x; if (x > x1) x1 = x; if (y < y0) y0 = y; if (y > y1) y1 = y;
      if (g_vp_[2].p) { float u = vget(&g_vp_[2], i, 0), v = vget(&g_vp_[2], i, 1); if (u < u0) u0 = u; if (u > u1) u1 = u; if (v < v0) v0 = v; if (v > v1) v1 = v; }
    }
    uint32_t tx = ts_get()->tex;
    GLboolean bl = glIsEnabled(GL_BLEND), at = glIsEnabled(GL_ALPHA_TEST), te = glIsEnabled(GL_TEXTURE_2D), ca = glIsEnabled(GL_COLOR_ARRAY);
    { int k; for (k = 0; k < g_dump_ntex && g_dump_tex[k] != tx; k++); if (k == g_dump_ntex && k < 48 && te && tx) g_dump_tex[g_dump_ntex++] = tx; }
    dump_printf("draw mode=%u n=%d fb=%u tex=%u(%s %ux%u)%s blend=%d(%#x,%#x) atest=%d colarray=%d col=%.2f,%.2f,%.2f,%.2f xy=(%.1f,%.1f)-(%.1f,%.1f) uv=(%.4f,%.4f)-(%.4f,%.4f)\n",
          a, c, g_cur_fb, tx, tx < TEXNAMES ? g_tex_file[tx] : "?", tx < TEXNAMES ? g_tex_w[tx] : 0, tx < TEXNAMES ? g_tex_h[tx] : 0,
          te ? "" : " (texturing off)", bl, g_bs, g_bd, at, ca, g_col[0], g_col[1], g_col[2], g_col[3], x0, y0, x1, y1, u0, v0, u1, v1);
    // each piece (quad) separately, to rebuild illustrations made of several pieces
    int step = a == GL_TRIANGLES ? 6 : 4;
    if ((a == GL_TRIANGLES && c % 6 == 0) || (a == GL_TRIANGLE_STRIP && c == 4)) {
      static int nq; if (g_draw_dump_quads == 0) nq = 0;
      for (int q = b; q + step <= b + c && nq < 30000; q += step, nq++) {
        float qx0 = 1e9, qy0 = 1e9, qx1 = -1e9, qy1 = -1e9, qu0 = 1e9, qv0 = 1e9, qu1 = -1e9, qv1 = -1e9;
        for (int i = q; i < q + step; i++) {
          float x = vget(&g_vp_[0], i, 0), y = vget(&g_vp_[0], i, 1);
          if (x < qx0) qx0 = x; if (x > qx1) qx1 = x; if (y < qy0) qy0 = y; if (y > qy1) qy1 = y;
          if (g_vp_[2].p) { float u = vget(&g_vp_[2], i, 0), v = vget(&g_vp_[2], i, 1); if (u < qu0) qu0 = u; if (u > qu1) qu1 = u; if (v < qv0) qv0 = v; if (v > qv1) qv1 = v; }
        }
        // orientation: u of the first and second vertex (to detect rotated or mirrored pieces)
        float ua = g_vp_[2].p ? vget(&g_vp_[2], q, 0) : 0, va = g_vp_[2].p ? vget(&g_vp_[2], q, 1) : 0;
        float xa = vget(&g_vp_[0], q, 0), ya = vget(&g_vp_[0], q, 1);
        float cr = 1, cg = 1, cb = 1, cal = 1;
        if (ca && g_vp_[1].p) { float m = g_vp_[1].ty == GL_FLOAT ? 1.0f : 255.0f;
          cr = vget(&g_vp_[1], q, 0) / m; cg = vget(&g_vp_[1], q, 1) / m; cb = vget(&g_vp_[1], q, 2) / m; cal = g_vp_[1].sz > 3 ? vget(&g_vp_[1], q, 3) / m : 1; }
        else { cr = g_col[0]; cg = g_col[1]; cb = g_col[2]; cal = g_col[3]; }
        dump_printf("  piece xy=(%.1f,%.1f)-(%.1f,%.1f) uv=(%.4f,%.4f)-(%.4f,%.4f) v0=(%.1f,%.1f|%.4f,%.4f) col=%.2f,%.2f,%.2f,%.2f\n",
              qx0, qy0, qx1, qy1, qu0, qv0, qu1, qv1, xa, ya, ua, va, cr, cg, cb, cal);
      }
      g_draw_dump_quads = 1;
    }
  }
  // On-screen touch controls: the game composes the 480x320 screen in its own FBO
  // (fbB): 1) the 4:3 playfield, a quad (27,0)-(453,320); 2) side frame pieces; 3) touch buttons
  // (POWER UP/LOCK 64x64 at (315,255), and a group with II pause, LASER, LEFT/RIGHT SHOT); 4) a full-screen
  // flash. While the controller is in use, the small quads (<=80x80 = buttons) of that FBO are skipped.
  if (GAME_DS && a == GL_TRIANGLE_STRIP && c == 4 && g_vp_[0].p && g_cur_fb == g_fbB && g_fbB && g_play_frame && !ui_touch_mode_c() && !g_cursor_vis) {
    // button glow drawn as a 4-vertex strip: hidden if it is over a known button
    float x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9;
    for (int i = b; i < b + 4; i++) { float x = vget(&g_vp_[0], i, 0), y = vget(&g_vp_[0], i, 1); if (x < x0) x0 = x; if (x > x1) x1 = x; if (y < y0) y0 = y; if (y > y1) y1 = y; }
    float cx = (x0 + x1) / 2, cy = (y0 + y1) / 2;
    static const float br[4][4] = {{312, 252, 382, 322}, {0, 0, 60, 40}, {420, 188, 476, 244}, {394, 260, 480, 316}};
    for (int k = 0; k < 4; k++) if (cx >= br[k][0] && cx <= br[k][2] && cy >= br[k][1] && cy <= br[k][3] && x1 - x0 <= 160 && y1 - y0 <= 160) { gl_leave(); return; }
  }
  if (GAME_DS && a == GL_TRIANGLES && g_vp_[0].p && c >= 6 && c % 6 == 0 && c <= 96) {
    if (c == 6) {   // is this the playfield quad? -> this FBO is the composed screen
      float x0 = vget(&g_vp_[0], b, 0), y0 = vget(&g_vp_[0], b, 1), x1 = x0, y1 = y0;
      for (int i = b + 1; i < b + 6; i++) { float x = vget(&g_vp_[0], i, 0), y = vget(&g_vp_[0], i, 1); if (x < x0) x0 = x; if (x > x1) x1 = x; if (y < y0) y0 = y; if (y > y1) y1 = y; }
      // Besides the known quad (27,0)-(453,320), any large centred quad that draws the playfield FBO
      // texture off screen. After a save data reset the game's screen options went back to their defaults and
      // the playfield was no longer at (27..453): without this, gameplay was not detected (touch controls
      // visible, pause/quit with buttons broken).
      int known = fabsf(x0 - 27) < 2 && fabsf(x1 - 453) < 2 && fabsf(y0) < 2 && fabsf(y1 - 320) < 2;
      int generic = !known && !screen_bound() && is_rt_tex(ts_get()->tex) && fabsf(x0 + x1 - 480) < 6 && x1 - x0 >= 200 && y1 - y0 >= 200;
      if (is_rt_tex(ts_get()->tex)) {   // diagnostics: where the playfield texture is drawn (first few times)
        static int dn; if (dn < 6 && !known) { dn++; dslogv("diag: quad with FBO texture (tex %u) in fb %u%s: (%.0f,%.0f)-(%.0f,%.0f)",
          ts_get()->tex, g_cur_fb, screen_bound() ? " (screen)" : "", x0, y0, x1, y1); }
      }
      if (known || generic) {
        if (g_fbB != g_cur_fb) { g_fbB = g_cur_fb; dslogv("game composed screen: fb %u", g_fbB); }
        if (fabsf(x0 - g_pf_x0) > 1 || fabsf(x1 - g_pf_x1) > 1) {
          dslogv("[GPU-bound] playfield in the composed screen: (%.0f,%.0f)-(%.0f,%.0f)%s", x0, y0, x1, y1, known ? "" : " (different screen mode)");
          g_pf_x0 = x0; g_pf_x1 = x1;
        }
        g_play_frame = 1; g_since_play = 0;
      }
    }
    extern int ui_touch_mode(void); extern int ui_talk_active(void);
    int hide_buttons = !ui_touch_mode() && !g_cursor_vis, hide_frame = g_bezel_state == 1 && !ui_talk_active();
    // only in gameplay frames: in menus the same FBO composes screens with small pieces (logo, Back…)
    if (g_cur_fb == g_fbB && g_fbB && g_play_frame && (hide_buttons || hide_frame)) {
      int run = -1;
      for (int q = b; q < b + c; q += 6) {
        float x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9;
        for (int i = q; i < q + 6; i++) { float x = vget(&g_vp_[0], i, 0), y = vget(&g_vp_[0], i, 1); if (x < x0) x0 = x; if (x > x1) x1 = x; if (y < y0) y0 = y; if (y > y1) y1 = y; }
        int frame = x1 <= g_pf_x0 + 3 || x0 >= g_pf_x1 - 3;   // side frame piece (outside the playfield), 27x240 and 27x80 pieces
        // button: a small piece, or a piece (e.g. the press glow) centred over a known button
        static const float br[4][4] = {{312, 252, 382, 322}, {0, 0, 60, 40}, {420, 188, 476, 244}, {394, 260, 480, 316}};
        float cx = (x0 + x1) / 2, cy = (y0 + y1) / 2; int on_btn = 0;
        for (int k = 0; k < 4; k++) if (cx >= br[k][0] && cx <= br[k][2] && cy >= br[k][1] && cy <= br[k][3]) on_btn = 1;
        int button = !frame && (((x1 - x0) <= 80 && (y1 - y0) <= 80) || (on_btn && (x1 - x0) <= 160 && (y1 - y0) <= 160));
        int skip = (button && hide_buttons) || (frame && hide_frame);
        // SKIP button of cutscenes and credits (top right, peeks out under the character bezel).
        // With the bezel on, it is drawn shifted left, inside the playfield; input.c shifts the tap the same way.
        if (!skip && hide_frame && !frame && x0 >= 400 && x1 > g_pf_x1 - 2 && y1 <= 40 && (x1 - x0) <= 80) {
          float dx = x1 - (g_pf_x1 - 2);
          if (run >= 0) { glDrawArrays(a, run, q - run); run = -1; }
          GLenum mm = g_mm; glMatrixMode(GL_MODELVIEW); glPushMatrix();
          glTranslatef(-dx, 0, 0); glDrawArrays(a, q, 6); glPopMatrix(); glMatrixMode(mm);
          g_skip_r[0] = x0 - dx; g_skip_r[1] = y0; g_skip_r[2] = x1 - dx; g_skip_r[3] = y1; g_skip_dx = dx; g_skip_frame = g_frame_no;
          static int slog; if (slog < 4) { slog++; dslogv("skip button moved %.0f px left: (%.0f,%.0f)-(%.0f,%.0f)", dx, x0, y0, x1, y1); }
          continue;
        }
        static int logged; if (logged < 16) { logged++; dslogv("quad in the composed screen (%.0f,%.0f)-(%.0f,%.0f): %s", x0, y0, x1, y1, button ? "button" : frame ? "adorno lateral" : "otro"); }
        if (skip) { if (run >= 0) { glDrawArrays(a, run, q - run); run = -1; } }
        else if (run < 0) run = q;
      }
      if (run >= 0) glDrawArrays(a, run, b + c - run);
      gl_leave(); return;
    }
  }
  if (g_prof && g_pd && g_gc_ph >= 0) {
    uint64_t t0 = sceKernelGetProcessTimeWide(); glDrawArrays(a, b, c); g_pt_draw += sceKernelGetProcessTimeWide() - t0; g_pt_ndraw++;
  } else glDrawArrays(a, b, c);
  gl_leave();
}
// Futari enables back-face culling (glCullFace(GL_BACK) + GL_CULL_FACE). The port draws the game into its own
// framebuffer and may flip it, which turns the winding of the 2D quads around: culling is ignored (2D sprites only).
static void w_glCullFace(GLenum a) { static int n; if (!n++) dslog("gl: glCullFace(%#x) ignored (2D game, no culling)", a); }
WV(glDepthFunc, (GLenum a), (a))
static void w_glEnable(GLenum a) {
  if (a == GL_CULL_FACE) { static int n; if (!n++) dslog("gl: glEnable(GL_CULL_FACE) ignored"); return; }
  // Futari keeps GL_DEPTH_TEST on while it draws its 2D sprites. On iOS it draws them into framebuffers without a
  // depth buffer (the playfield texture), where the depth test always passes. vitaGL gives framebuffers a depth
  // buffer, so sprites at the same depth hid each other (test builds 1d-1i: shots and the Brachiosaurus head
  // missing). The port draws the game in 2D: the depth test stays off.
  if (a == GL_DEPTH_TEST) { static int n; if (!n++) dslog("gl: glEnable(GL_DEPTH_TEST) ignored (2D sprites; iOS draws them without a depth buffer)"); return; }
  { static int n; if (a == GL_SCISSOR_TEST && n < 20) { n++; dslogv("diag: glEnable(SCISSOR_TEST) on fb %u", g_cur_fb); } }
  gl_enter(); gc(GC_STATE, 1); gc_dirty(); glEnable(a); gl_leave();
}
static void w_glEnableClientState(GLenum a) { gl_enter(); gc(GC_STATE, 1); gc_dirty(); glEnableClientState(a); gl_leave(); }
WV(glFlush, (void), ())
WV(glGenTextures, (GLsizei a, GLuint *b), (a, b))
WR(GLenum, glGetError, (void), ())
static void w_glLoadIdentity(void) { gl_enter(); gc(GC_MATRIX, 1); gc_dirty(); glLoadIdentity(); gl_leave(); }
static void w_glMatrixMode(GLenum a) { gl_enter(); gc(GC_MATRIX, 1); g_mm = a; glMatrixMode(a); gl_leave(); }
static void w_glTexCoordPointer(GLint a, GLenum b, GLsizei c, const void *d) { gl_enter(); gc(GC_PTR, 1); if (g_vp_[2].sz != a || g_vp_[2].ty != b || g_vp_[2].st != c) gc_dirty(); g_vp_[2].sz = a; g_vp_[2].ty = b; g_vp_[2].st = c; g_vp_[2].p = d; glTexCoordPointer(a, b, c, d); gl_leave(); }
static void w_glTexImage2D(GLenum a, GLint b, GLint c, GLsizei d, GLsizei e, GLint f, GLenum g, GLenum h, const void *i) {
  gl_enter();
  static uint64_t last_end; uint64_t t0 = sceKernelGetProcessTimeWide();
  glTexImage2D(a, b, c, d, e, f, g, h, i);
  uint64_t t1 = sceKernelGetProcessTimeWide();
  if (!b && d * e >= 512 * 512) gfx_boost_hint();
  if (!b && d * e >= 256 * 256) {
    double up = (t1 - t0) / 1000.0, gap = last_end && t0 - last_end < 5000000 ? (t0 - last_end) / 1000.0 : -1;
    dslogv("%s texture upload %dx%d type=%#x: %.1f ms inside vitaGL (GL lock held); %.0f ms since previous upload (game reading/decompressing)%s",
          up > 30 ? "[CPU-bound]" : "[OK]", d, e, h, up, gap, up > 30 ? " [CPU-bound: texture format conversion on CPU]" : "");
  }
  last_end = t1;
  if (!b) { TState *ts = ts_get(); uint32_t id = ts->tex;
    if (id < TEXNAMES) { memcpy(g_tex_file[id], ts->last_file, 16); g_tex_w[id] = d; g_tex_h[id] = e; } }
  if (!b) tex_log("glTexImage2D", g, h, d, e, d * e * (h == GL_UNSIGNED_BYTE ? 4 : 2));
  { static GLenum seen[8]; int k; for (k = 0; k < 8 && seen[k] && seen[k] != h; k++);
    if (k < 8 && !seen[k] && !b) { seen[k] = h; dslogv("diag: first texture upload of type %#x format %#x (%dx%d) from game+%#x", h, g, d, e, GAMEADDR(__builtin_return_address(0))); } }
  gl_leave();
}
static void w_glTexParameteri(GLenum a, GLenum b, GLint c) { gl_enter(); gc(GC_STATE, 1); gc_dirty(); glTexParameteri(a, b, c); gl_leave(); }
static void w_glVertexPointer(GLint a, GLenum b, GLsizei c, const void *d) { gl_enter(); gc(GC_PTR, 1); if (g_vp_[0].sz != a || g_vp_[0].ty != b || g_vp_[0].st != c) gc_dirty(); g_vp_[0].sz = a; g_vp_[0].ty = b; g_vp_[0].st = c; g_vp_[0].p = d; glVertexPointer(a, b, c, d); gl_leave(); }
static const struct { const char *n; void *p; } g_gl[] = {
  {"_glGenFramebuffersOES", ios_glGenFramebuffersOES}, {"_glDeleteFramebuffersOES", ios_glDeleteFramebuffersOES},
  {"_glBindFramebufferOES", ios_glBindFramebufferOES}, {"_glGenRenderbuffersOES", ios_glGenRenderbuffersOES},
  {"_glBindRenderbufferOES", ios_glBindRenderbufferOES}, {"_glRenderbufferStorageOES", ios_glRenderbufferStorageOES},
  {"_glFramebufferRenderbufferOES", ios_glFramebufferRenderbufferOES}, {"_glFramebufferTexture2DOES", ios_glFramebufferTexture2DOES},
  {"_glCheckFramebufferStatusOES", ios_glCheckFramebufferStatusOES}, {"_glGetRenderbufferParameterivOES", ios_glGetRenderbufferParameterivOES},
  {"_glGetIntegerv", ios_glGetIntegerv}, {"_glViewport", ios_glViewport}, {"_glScissor", ios_glScissor},
  {"_glClearColor", ios_glClearColor}, {"_glColor4f", ios_glColor4f}, {"_glOrthof", ios_glOrthof},
  {"_glTranslatef", ios_glTranslatef}, {"_glTexParameterf", ios_glTexParameterf}, {"_glAlphaFunc", ios_glAlphaFunc},
  {"_glBindBuffer", w_glBindBuffer}, {"_glBindTexture", w_glBindTexture}, {"_glBlendFunc", w_glBlendFunc},
  {"_glClear", w_glClear}, {"_glColorPointer", w_glColorPointer}, {"_glCompressedTexImage2D", w_glCompressedTexImage2D},
  {"_glDeleteTextures", w_glDeleteTextures}, {"_glDisable", w_glDisable}, {"_glDisableClientState", w_glDisableClientState},
  {"_glCullFace", w_glCullFace}, {"_glDepthFunc", w_glDepthFunc}, {"_glDrawArrays", w_glDrawArrays}, {"_glEnable", w_glEnable}, {"_glEnableClientState", w_glEnableClientState},
  {"_glFlush", w_glFlush}, {"_glGenTextures", w_glGenTextures}, {"_glGetError", w_glGetError},
  {"_glLoadIdentity", w_glLoadIdentity}, {"_glMatrixMode", w_glMatrixMode}, {"_glTexCoordPointer", w_glTexCoordPointer},
  {"_glTexImage2D", w_glTexImage2D}, {"_glTexParameteri", w_glTexParameteri}, {"_glVertexPointer", w_glVertexPointer},
};
uintptr_t gl_resolve_symbol(const char *name) {
  if (strncmp(name, "_gl", 3)) return 0;
  for (unsigned i = 0; i < sizeof(g_gl) / sizeof(g_gl[0]); i++) if (!strcmp(g_gl[i].n, name)) return (uintptr_t)g_gl[i].p;
  return 0;
}
