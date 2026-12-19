// Extra iOS functions and data imported by Bug Princess (not used by Deathsmiles).
// C++ runtime, mach time, stdio, extra Objective-C runtime calls, CoreFoundation constants, keychain.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <psp2/io/fcntl.h>
#include <time.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/power.h>
#include "objc.h"

// ---------------- C++ runtime ----------------
static void *ios_new(uint32_t n) { void *p = malloc(n ? n : 1); if (!p) dslog("[RAM-bound] [error] operator new(%u): out of memory [memory exhaustion]", n); return p; }
static void ios_delete(void *p) { free(p); }
static int ios_cxa_atexit(void (*f)(void *), void *arg, void *dso) { return 0; }   // global destructors: the game never exits
static void ios_cxa_pure_virtual(void) { dslog("[CPU-bound] [error] pure virtual function called"); dslog_flush(); for (;;) sceKernelDelayThread(1000000); }
static void ios_terminate(void) { dslog("[CPU-bound] [error] std::terminate called (C++ exception not handled)"); dslog_flush(); for (;;) sceKernelDelayThread(1000000); }
static void *ios_cxa_begin_catch(void *e) { dslog("[warning] __cxa_begin_catch called (C++ exception)"); return e; }
static void ios_unwind_resume(void *e) { dslog("[CPU-bound] [error] _Unwind_SjLj_Resume: C++ exception thrown; exceptions are not supported"); dslog_flush(); for (;;) sceKernelDelayThread(1000000); }
static int ios_personality(void) { return 0; }
static uint32_t g_typeinfo_vtbl[2][16];   // __cxxabiv1 typeinfo vtables (only used for RTTI/exceptions)

// ---------------- mach time ----------------
// mach_absolute_time in nanoseconds, timebase 1/1
static uint64_t ios_mach_absolute_time(void) { return sceKernelGetProcessTimeWide() * 1000ull; }
static int ios_mach_timebase_info(uint32_t *tb) { tb[0] = 1; tb[1] = 1; return 0; }
static int ios_host_info(uint32_t host, int flavor, int *info, uint32_t *count) {
  // HOST_BASIC_INFO (1): max_cpus, avail_cpus, memory_size, cpu_type, cpu_subtype, ...
  if (flavor == 1 && info && count && *count >= 5) { info[0] = 1; info[1] = 1; info[2] = 512 << 20; info[3] = 12; info[4] = 9; return 0; }
  return 5;   // KERN_FAILURE
}
static int g_mb_cur_max = 1;

// ---------------- stdio: to the log ----------------
char *ns_vformat(const char *fmt, va_list ap);
static int ios_printf(const char *fmt, ...) {
  va_list ap; va_start(ap, fmt); char *t = ns_vformat(fmt, ap); va_end(ap);
  int n = strlen(t); while (n && (t[n - 1] == '\n' || t[n - 1] == '\r')) t[--n] = 0;
  if (n) dslogv("game printf: %s", t);
  free(t); return n;
}
static int ios_puts(const char *s) { dslogv("game puts: %s", s ? s : ""); return 1; }
static int ios_vsprintf(char *dst, const char *fmt, va_list ap) {
  char *t = ns_vformat(fmt, ap); int r = strlen(t); memcpy(dst, t, r + 1); free(t); return r;
}

// ---------------- float conversions (softfp) ----------------
SOFTFP static uint64_t ios_fixunssfdi(float x) { return x <= 0 ? 0 : (uint64_t)x; }
SOFTFP static double ios_floatundidf(uint64_t x) { return (double)x; }

// ---------------- extra Objective-C runtime ----------------
static int ios_class_addMethod(Class_t *c, SEL s, IMP imp, const char *types) {
  if (!c || !s) return 0;
  if (class_lookup(c, s)) { dslogv("class_addMethod %s %s: already present", class_name(c), s); }
  class_add(c, s, (void *)imp); dslog("class_addMethod -[%s %s]", class_name(c), s); return 1;
}
static void *ios_class_getInstanceMethod(Class_t *c, SEL s) {
  // Returns a non-NULL token when the method exists (callers in the game only test it for NULL)
  return c && s && class_lookup(c, s) ? (void *)class_lookup(c, s) : NULL;
}
typedef struct { int32_t *offset; const char *name, *type; uint32_t align, size; } Ivar_t;
static Ivar_t *ios_class_getInstanceVariable(Class_t *c, const char *name) {
  for (; c && name; c = c->superclass) {
    ivar_list_t *l = RO(c)->ivars; if (!l) continue;
    uint32_t es = l->entsize ? l->entsize : sizeof(Ivar_t);
    for (uint32_t i = 0; i < l->count; i++) {
      Ivar_t *v = (Ivar_t *)((uint8_t *)l->v + i * es);
      if (v->name && !strcmp(v->name, name)) return v;
    }
  }
  return NULL;
}
static const uint8_t *ios_class_getIvarLayout(Class_t *c) { return c ? RO(c)->ivarLayout : NULL; }
static const char *ios_ivar_getName(Ivar_t *v) { return v ? v->name : NULL; }
static int32_t ios_ivar_getOffset(Ivar_t *v) { return v && v->offset ? *v->offset : 0; }
static void ios_object_setIvar(id o, Ivar_t *v, id val) { if (o && v && v->offset) *(id *)((uint8_t *)o + *v->offset) = val; }
typedef struct { SEL name; const char *types; } MethodDesc;
static MethodDesc ios_protocol_getMethodDescription(void *proto, SEL s, int req, int inst) { MethodDesc d = {NULL, NULL}; return d; }

// ---------------- CoreFoundation ----------------
static double g_cf_1970 = 978307200.0;   // kCFAbsoluteTimeIntervalSince1970 (data)
static void *g_cf_alloc_default = NULL;         // kCFAllocatorDefault (NULL = default allocator)
static id g_cf_true;                            // kCFBooleanTrue
static float g_cg_identity[6] = {1, 0, 0, 1, 0, 0};   // CGAffineTransformIdentity (used by OpenFeint)
static int ios_CFNumberGetType(id n) { return 4; }   // kCFNumberSInt64Type: our NSNumber answers longLongValue
static void ios_CFStringAppendCharacters(id s, const uint16_t *ch, int n) {
  char *u = malloc(n * 3 + 1), *q = u;
  for (int i = 0; i < n; i++) { uint32_t c = ch[i];
    if (c < 0x80) *q++ = c; else if (c < 0x800) { *q++ = 0xc0 | c >> 6; *q++ = 0x80 | (c & 63); }
    else { *q++ = 0xe0 | c >> 12; *q++ = 0x80 | ((c >> 6) & 63); *q++ = 0x80 | (c & 63); } }
  *q = 0; id t = nsstring_from_cstr(u); free(u);
  MSG(s, "appendString:", t); objc_release_(t);
}

// ---------------- UIKit drawing context stack ----------------
void cg_push(void *c); void cg_pop(void);
static void ios_UIGraphicsPushContext(void *c) { cg_push(c); }
static void ios_UIGraphicsPopContext(void) { cg_pop(); }

// ---------------- keychain ----------------
// The game stores an installation ID ("uniqueInstallationIdentifier"). It is not kept between launches
// (touchHLE: no effect on the game); SecItemAdd reports success so the game does not retry.
static int ios_SecItemAdd(id attrs, id *result) { if (result) *result = NULL; dslogv("keychain: SecItemAdd (not persisted)"); return 0; }
static int ios_SecItemCopyMatching(id query, id *result) { if (result) *result = NULL; return -25300; }   // errSecItemNotFound
static int ios_SecItemDelete(id query) { return 0; }

static void ios_dyld_stub_binder(void) { dslog("[CPU-bound] [error] dyld_stub_binder called (lazy symbol not bound)"); }

uintptr_t mushi_resolve_symbol(const char *name) {
  static const struct { const char *n; void *p; } t[] = {
    {"__Znwm", ios_new}, {"__ZdlPv", ios_delete}, {"___cxa_atexit", ios_cxa_atexit}, {"___cxa_pure_virtual", ios_cxa_pure_virtual},
    {"__ZSt9terminatev", ios_terminate}, {"___cxa_begin_catch", ios_cxa_begin_catch}, {"__Unwind_SjLj_Resume", ios_unwind_resume},
    {"___gxx_personality_sj0", ios_personality}, {"___objc_personality_v0", ios_personality},
    {"__ZTVN10__cxxabiv117__class_type_infoE", g_typeinfo_vtbl[0]}, {"__ZTVN10__cxxabiv120__si_class_type_infoE", g_typeinfo_vtbl[1]},
    {"_mach_absolute_time", ios_mach_absolute_time}, {"_mach_timebase_info", ios_mach_timebase_info}, {"_host_info", ios_host_info},
    {"___mb_cur_max", &g_mb_cur_max},
    {"_printf", ios_printf}, {"_puts", ios_puts}, {"_vsprintf", ios_vsprintf},
    {"___fixunssfdi", ios_fixunssfdi}, {"___floatundidf", ios_floatundidf},
    {"_class_addMethod", ios_class_addMethod}, {"_class_getInstanceMethod", ios_class_getInstanceMethod},
    {"_class_getInstanceVariable", ios_class_getInstanceVariable}, {"_class_getIvarLayout", ios_class_getIvarLayout},
    {"_ivar_getName", ios_ivar_getName}, {"_ivar_getOffset", ios_ivar_getOffset}, {"_object_setIvar", ios_object_setIvar},
    {"_protocol_getMethodDescription", ios_protocol_getMethodDescription},
    {"_kCFAbsoluteTimeIntervalSince1970", &g_cf_1970}, {"_kCFAllocatorDefault", &g_cf_alloc_default}, {"_kCFBooleanTrue", &g_cf_true},
    {"_CFNumberGetType", ios_CFNumberGetType}, {"_CFStringAppendCharacters", ios_CFStringAppendCharacters},
    {"_UIGraphicsPushContext", ios_UIGraphicsPushContext}, {"_UIGraphicsPopContext", ios_UIGraphicsPopContext},
    {"_SecItemAdd", ios_SecItemAdd}, {"_SecItemCopyMatching", ios_SecItemCopyMatching}, {"_SecItemDelete", ios_SecItemDelete},
    {"dyld_stub_binder", ios_dyld_stub_binder},
    {"_CGAffineTransformIdentity", g_cg_identity},
  };
  if (!g_cf_true && objc_getClass("NSNumber")) g_cf_true = objc_retain_(MSG((id)objc_getClass("NSNumber"), "numberWithBool:", 1));
  for (unsigned i = 0; i < sizeof(t) / sizeof(t[0]); i++) if (!strcmp(t[i].n, name)) return (uintptr_t)t[i].p;
  return 0;
}

// ---------------- frame time breakdown (measurement) ----------------
// +[GameMain MainLoop] is the game's logic for one frame (called from -[ES1Renderer render]). Its time is added up
// and reported every 5 s together with the time spent presenting (uikit.c).
uint64_t g_t_mainloop;
static IMP g_mainloop_orig;
volatile uint32_t g_mainloop_count;
void lowfix_report(void);
// ---------------- helpers ----------------
static int in_image(uintptr_t p, uint32_t len) { return p >= g_base && p + len <= g_base + g_vmsize && !(p & 3); }
static uint32_t block_end(uintptr_t p) {   // end of the memory block that contains p (0 = not valid memory)
  if (!p || (p & 3)) return 0;
  if (in_image(p, 4)) return (uint32_t)(g_base + g_vmsize);
  SceKernelMemBlockInfo mi; memset(&mi, 0, sizeof mi); mi.size = sizeof mi;
  if (sceKernelGetMemBlockInfoByAddr((void *)p, &mi) < 0) return 0;
  return (uint32_t)((uintptr_t)mi.mappedBase + mi.mappedSize);
}
static int readable(uintptr_t p, uint32_t len) { uint32_t e = block_end(p); return e && p + len <= e; }

#define GB(a) (*(volatile uint8_t *)(g_base + (a) - g_vmbase))
#define GW(a) (*(volatile uint32_t *)(g_base + (a) - g_vmbase))
// ---------------- stage 5 boss check (build 2f) ----------------
// The Ultra stage 5 boss (task in 0x983b6c, init game+0x13a5xx) takes its life from the record 0x6ea790 + 4 =
// 0x2c3c80 (2 899 072). Up to build 2e that number was in the relocation list (it falls inside __cstring), so the port
// added the image offset to it: life in the billions -> empty bar, red blinking, never the second phase. Fixed in
// relocs.bin (mkrel_final.py). This check logs the boss's life (part 0: work+0x25a0+0x64 / +0x68) and its phase
// limits (+0x2680 / +0x2684) once a second while they change, in every mode.
int g_b5_dead;            // the stage 5 boss was seen with life 0 (what follows in stage 5 is the True Last Boss)
int boss5_present(void) { return GW(0x983b6c) != 0; }
void boss_diag(void) {
  static uint32_t task, work, last[5], nout; static uint64_t last_t;
  uint32_t t = *(volatile uint32_t *)(g_base + 0x983b6c - g_vmbase);
  if (t != task) {
    task = t; work = 0; memset(last, 0xff, sizeof last);
    if (t && readable(t, 0x904)) { uint32_t w = *(volatile uint32_t *)(t + 0x900); if (readable(w, 0x27c4)) work = w; }
    if (nout < 2000) { nout++; dslogv("boss check: stage 5 boss %s%s", t ? "appeared" : "gone", t && !work ? " (its data is not in readable memory, not read)" : ""); }
  }
  if (!work) return;
  uint32_t v[5] = {*(volatile uint32_t *)(work + 0x1c), *(volatile uint32_t *)(work + 0x2604), *(volatile uint32_t *)(work + 0x2608),
                   *(volatile uint32_t *)(work + 0x2680), *(volatile uint32_t *)(work + 0x2684)};
  static uint32_t alive_task; if ((int32_t)v[1] > 0) alive_task = task;   // (life seen above 0 first: not the moment of creation)
  if (alive_task == task && (int32_t)v[2] > 0 && (int32_t)v[1] <= 0 && !g_b5_dead) { g_b5_dead = 1; dslog("highscores: stage 5 boss defeated (life 0) - from now on in stage 5 a record counts as True Last Boss"); }
  uint64_t now = sceKernelGetProcessTimeWide();
  if (!memcmp(v, last, sizeof v) || (now - last_t < 1000000 && v[2] == last[2])) return;
  memcpy(last, v, sizeof v); last_t = now;
  if (nout < 2000) { nout++;
    dslogv("boss check: mode %d, life %d of %d (%d%%) | second phase at %d, third at %d", (int)v[0], (int)v[1], (int)v[2],
          v[2] ? (int)((int64_t)(int32_t)v[1] * 100 / (int32_t)v[2]) : 0, (int)v[3], (int)v[4]); }
}

// ---------------- records per difficulty, mode, character and shot type (build 2d) ----------------
// RECORDS-analisis.md. The game keeps one record per slot (slot = mode and All Stages / Score Attack stage) inside
// savedata; every read and write goes through -[savedata getLocalScore:] / setLocalScore:record: (and the date
// getters), so the port answers them from its own table, indexed also by difficulty (savedata+0x324) and ship type
// (character 0x97b810 * 2 + shot type 0x97b811: player config P1 = 0x97b104 + 0x704, bytes +8 / +9). The table is
// ux0:data/futari/records.dat (empty at first; deleting it deletes only these records). The game's own table is left
// as it is (not shown any more).
#define REC_FILE GAME_DIR "/records.dat"
#define NDIFF 4
#define NSLOT 19
#define NTYPE 4
typedef struct { uint32_t w[9]; } Rec;   // words 0-1 score, 2 stage, 3-6 as the game gives them, 7-8 date (double)
// Version 2 adds, for every record, where the game ended (the game's own record only keeps the stage number):
// 0 unknown (records from version 1), 1-5 Stage n, 11-15 Boss n, 20 True Last Boss, 30 ALL.
// Version 3 (1.03): a record counts only the first credit of a game (ALL = 1CC). Records of versions 1-2 made after a
// continue (word 6 = the credit the game says the score was made with, 0 = first) are removed once, when loaded.
static struct { char magic[4]; uint32_t version; Rec r[NDIFF][NSLOT][NTYPE]; uint8_t info[NDIFF][NSLOT][NTYPE]; } g_recs;
#define RECS_V1_SIZE (8 + sizeof(Rec) * NDIFF * NSLOT * NTYPE)
static id g_sd;   // the game's savedata object (taken from the first call of a savedata method)
static IMP g_gls_orig, g_sls_orig, g_date_orig[6];
static int g_recs_ok;
// savedata.diffic keeps the difficulty minus one (setDiffic: is called with value - 1, game+0x283e4, and the game adds
// 1 when it reads it, game+0x2862e): Novice -1, Normal 0, Hard 1, Hell 2 (build 2d read it as 0-3: Novice fell back
// to the game's own table).
static int rec_diff(id sd) { int d = *(volatile int32_t *)((uintptr_t)sd + 0x324) + 1; return d >= 0 && d < NDIFF ? d : -1; }
// Ship type. During play: player 1's config (P1 = 0x97b808: character byte +8, shot type +9), right for saving
// (build 2e log). In the menus P1 still holds the last game (build 2e showed Reco Normal everywhere), so the menu
// choice is taken the way the game takes it when it starts (game+0x53b82..0x53bec, then 0x53cbc / 0x53cd4):
// flag byte 0x98e8ac = 0: character = (byte 0x55b450 == 0), shot type = (byte 0x55b454 == 0);
// flag != 0: character = (word 0x19a93c8 != 0), shot type = (word 0x19a93c4 != 0).
// Every change of these values, and the type the game really starts with, is logged to check this reading.
static int menu_type(void) {
  int c, st;
  if (!GB(0x98e8ac)) { c = GB(0x55b450) == 0; st = GB(0x55b454) == 0; }
  else { c = GW(0x19a93c8) != 0; st = GW(0x19a93c4) != 0; }
  return c * 2 + st;
}
static int rec_type(void) {
  extern int pad_in_play(void);
  int c = GB(0x97b810), st = GB(0x97b811), p1 = c <= 1 && st <= 1 ? c * 2 + st : -1, mt = menu_type();
  static uint32_t lastsig = ~0u; static int lastplay = -1, nlog;
  int play = pad_in_play();
  uint32_t sig = GB(0x98e8ac) | GB(0x55b450) << 8 | GB(0x55b454) << 16 | (GW(0x19a93c8) & 0xf) << 24 | (GW(0x19a93c4) & 0xf) << 28;
  if ((sig != lastsig || play != lastplay) && nlog < 300) {
    nlog++;
    dslogv("records: ship type check (%s) - menu values flag %d, 55b450=%d, 55b454=%d, 19a93c8=%u, 19a93c4=%u -> menu choice %d; player 1 now %d",
          play ? "playing" : "menus", GB(0x98e8ac), GB(0x55b450), GB(0x55b454), GW(0x19a93c8), GW(0x19a93c4), mt, p1);
  }
  lastsig = sig; lastplay = play;
  return play ? p1 : mt;
}
static const char *const g_dname[NDIFF] = {"Novice", "Normal", "Hard", "Hell"};
static const char *const g_tname[NTYPE] = {"Reco Normal", "Reco Abnormal", "Palm Normal", "Palm Abnormal"};
static void slot_name(int s, char *b, int n) {
  static const char *const m[3] = {"Original", "Maniac", "Ultra"};
  if (s < 1 || s > 18) { snprintf(b, n, "slot %d", s); return; }
  int mo = (s - 1) / 6, k = (s - 1) % 6;
  if (k == 5) snprintf(b, n, "%s All Stages", m[mo]); else snprintf(b, n, "%s Score Attack stage %d", m[mo], k + 1);
}
static void recs_save(void) {
  SceUID fd = sceIoOpen(REC_FILE, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0777);
  int w = fd >= 0 ? sceIoWrite(fd, &g_recs, sizeof g_recs) : fd; if (fd >= 0) sceIoClose(fd);
  if (w != (int)sizeof g_recs) dslog("[error] records: %s not written (%#x)", REC_FILE, w);
}
static void recs_load(void) {
  memset(&g_recs, 0, sizeof g_recs);
  SceUID fd = sceIoOpen(REC_FILE, SCE_O_RDONLY, 0);
  int r = fd >= 0 ? sceIoRead(fd, &g_recs, sizeof g_recs) : fd; if (fd >= 0) sceIoClose(fd);
  int ok = !memcmp(g_recs.magic, "FREC", 4) && (((g_recs.version == 2 || g_recs.version == 3) && r == (int)sizeof g_recs) || (g_recs.version == 1 && r == (int)RECS_V1_SIZE));
  if (!ok) {
    memset(&g_recs, 0, sizeof g_recs); memcpy(g_recs.magic, "FREC", 4); g_recs.version = 3;
    dslog("records: %s %s - starting with no records", REC_FILE, fd < 0 ? "not found" : "not valid");
  } else {
    int n = 0; for (int d = 0; d < NDIFF; d++) for (int s = 0; s < NSLOT; s++) for (int t = 0; t < NTYPE; t++) if (g_recs.r[d][s][t].w[0] | g_recs.r[d][s][t].w[1]) n++;
    dslog("records: %s loaded (version %u%s), %d records", REC_FILE, (unsigned)g_recs.version,
          g_recs.version == 1 ? ": older records show only the stage number" : "", n);
    if (g_recs.version == 1) { memset(g_recs.info, 0, sizeof g_recs.info); g_recs.version = 2; }
    if (g_recs.version == 2) {   // 1.03: only the first credit counts; records made after a continue are removed once
      int rm = 0;
      for (int d = 0; d < NDIFF; d++) for (int s = 0; s < NSLOT; s++) for (int t = 0; t < NTYPE; t++) {
        Rec *x = &g_recs.r[d][s][t];
        if ((x->w[0] | x->w[1]) && x->w[6] != 0) {
          char sn[48]; slot_name(s, sn, sizeof sn);
          dslog("records: removed %s, %s, %s: %llu (made with credit %u; from 1.03 only the first credit counts)", g_dname[d], sn, g_tname[t],
                (unsigned long long)((uint64_t)x->w[1] << 32 | x->w[0]), (unsigned)x->w[6] + 1);
          memset(x, 0, sizeof *x); g_recs.info[d][s][t] = 0; rm++;
        }
      }
      g_recs.version = 3; recs_save();
      dslog("records: converted to version 3 (first credit only), %d records made after a continue removed", rm);
    }
  }
}
static Rec *rec_for(id sd, int slot, int *pd, int *pt) {
  g_sd = sd;
  int d = rec_diff(sd), t = rec_type(); if (pd) *pd = d; if (pt) *pt = t;
  if (slot < 0 || slot >= NSLOT || d < 0 || t < 0) return NULL;
  return &g_recs.r[d][slot][t];
}
// ---- where the game ended (for the Highscores screen) ----
// Game state 0x1954890: +0x24 = stage index (0-4; the stage music is chosen by it, game+0x392b0) and 5 after the
// last stage is cleared (game+0x38a82: the ALL path that saves the All Stages record).
// Music: game+0xdc38 plays an entry of the music table (entry pointer kept in 0x7e84d0 + 0xc, its first halfword is
// the track id). Stage tracks (game+0x392b4..0x39382): stage 1 id 6, 2 id 8, 3 id 10, 4 id 12, 5 id 14 (id 167 instead
// when game+0x16aae0 says so). Ids 16 and 17 are started from enemy code / enemy data (game+0xd29ae, 0x1149be,
// 0x13c630; data 0x6e7f08, 0x544148): taken as the boss music (to confirm with the log of the diagnostic game).
// The stage 5 boss is the task in 0x983b6c; once it is seen with life 0 (boss_diag), stage 5 continues with the True
// Last Boss.
#define ST_STAGE() ((int)GW(0x1954890 + 0x24))
static int g_bgm_id = -1, g_play_bgm = -1, g_stage_seen = -1;
// True Last Boss (Larsa, Ultra with one credit) - 5 BOSS2 / 5 BOSS3 as the arcade ranking (guidebook p. 48): Larsa has
// three life bars, the first two are "Boss 2" (5,000,000 and 10,000,000 points when broken) and the last "Boss 3"
// (50,000,000). She does not use the stage 5 boss task (0x983b6c is empty during her fight, log 2k), so the bars are
// counted from player 1's score (0x97b808 + 0x14, the value the game saves in the record, game+0x535d8): every bar
// adds at least its 5,000,000 base points at once. Counting starts when her fight starts (boss music while the stage 5
// boss is beaten), after the stage 5 boss's own bonus.
static int g_larsa, g_larsa_bars; static uint32_t g_larsa_score;
#define P1_SCORE() GW(0x97b808 + 0x14)
static void larsa_track(void) {
  if (!g_larsa) return;
  uint32_t sc = P1_SCORE();
  if (sc > g_larsa_score) {
    uint32_t d = sc - g_larsa_score;
    static int nlog;
    if (d >= 1000000 && nlog < 200) { nlog++; dslogv("highscores: Larsa fight - score +%u in one frame (now %u)%s", d, sc, d >= 4000000 ? " -> life bar broken" : ""); }
    if (d >= 4000000 && g_larsa_bars < 3) {
      g_larsa_bars++;
      dslog("highscores: Larsa life bar %d broken (now on %s)", g_larsa_bars, g_larsa_bars == 1 ? "bar 2, still Boss 2" : g_larsa_bars == 2 ? "bar 3, Boss 3" : "none: defeated");
    }
  }
  g_larsa_score = sc;
}
static int bgm_gameplay(int id) { return id == 6 || id == 8 || id == 10 || id == 12 || id == 14 || id == 167 || id == 16 || id == 17; }
static int bgm_boss(int id) { return id == 16 || id == 17; }
static void bgm_track(void) {
  static int nlog;
  int st = ST_STAGE();
  if (st != g_stage_seen) {
    if (nlog < 400) { nlog++; dslogv("highscores: stage index %d -> %d (mode %d)", g_stage_seen, st, (int)GW(0x97b154)); }
    g_stage_seen = st; if (st != 4) { g_b5_dead = 0; g_larsa = 0; g_larsa_bars = 0; }
  }
  uint32_t p = GW(0x7e84d0 + 0xc); int id = -1;
  if (p && readable(p, 2)) id = *(volatile int16_t *)p;
  if (id != g_bgm_id) {
    g_bgm_id = id; if (bgm_gameplay(id)) g_play_bgm = id;
    if (bgm_boss(id) && g_b5_dead && st == 4 && !g_larsa) { g_larsa = 1; g_larsa_bars = 0; g_larsa_score = P1_SCORE();
      dslog("highscores: Larsa fight started (score %u)", g_larsa_score); }
    if (nlog < 400) { nlog++; dslogv("highscores: music track id %d (stage index %d, mode %d, stage 5 boss %s, defeated %d) -> %s", id, st,
      (int)GW(0x97b154), boss5_present() ? "present" : "absent", g_b5_dead, bgm_boss(id) ? "boss music" : bgm_gameplay(id) ? "stage music" : "other music"); }
  }
}
static int end_info_q(int rec_stage, int quiet) {
  int st = ST_STAGE();
  int info;
  if (st == 5) info = 30;
  else if (st >= 0 && st <= 4) {
    if (st == 4 && g_b5_dead) info = g_larsa_bars >= 2 ? 22 : 21;   // 5 BOSS3 / 5 BOSS2 (20 = "TLB" of builds 2g-2l)
    else if ((st == 4 && boss5_present()) || bgm_boss(g_play_bgm)) info = 11 + st;
    else info = 1 + st;
  } else info = 0;
  if (!quiet) dslog("highscores: end of game - stage index %d (record says %d), last game music %d, stage 5 boss %s, defeated %d, Larsa %s, bars broken %d, score now %u -> %d",
        st, rec_stage, g_play_bgm, boss5_present() ? "present" : "absent", g_b5_dead, g_larsa ? "fought" : "not fought", g_larsa_bars, P1_SCORE(), info);
  return info;
}
static int end_info(int rec_stage) { return end_info_q(rec_stage, 0); }
static void info_name(int info, int rec_stage, char *b, int n);
// ---- first credit (1.03): a record keeps only the score and the end point of the first credit (ALL = 1CC) ----
// When the player continues, player 1's score goes back to 0; the game saves its best credit. The port follows each
// game (from the menus to play, pad_run_active) and keeps a snapshot of the first credit just before its score drops:
// score, stage index and where it ended. setLocalScore then saves the snapshot instead of the game's record.
static int g_crun, g_credit, g_first_ok, g_first_stage, g_first_info; static unsigned g_crun_frames;
static uint32_t g_last_score, g_first_score;
static void credit_track(void) {
  extern int pad_run_active(void);
  int run = pad_run_active();
  if (run && !g_crun) { g_credit = 0; g_first_ok = 0; g_crun_frames = 0; g_last_score = P1_SCORE(); dslog("records: game started (first credit)"); }
  g_crun = run; if (!run) return;
  uint32_t sc = P1_SCORE(); g_crun_frames++;
  if (g_crun_frames > 300 && sc < g_last_score) {
    if (g_credit == 0) {
      g_first_score = g_last_score; g_first_stage = ST_STAGE(); g_first_info = end_info_q(g_first_stage, 1); g_first_ok = 1;
      char en[24]; info_name(g_first_info, g_first_stage, en, sizeof en);
      dslog("records: continue - first credit ended with %u at %s (stage index %d); only this credit counts for the records", g_first_score, en, g_first_stage);
    } else dslog("records: continue - credit %d ended with %u (not counted)", g_credit + 1, g_last_score);
    g_credit++;
  }
  g_last_score = sc;
}
static void info_name(int info, int rec_stage, char *b, int n) {
  if (info >= 1 && info <= 5) snprintf(b, n, "Stage %d", info);
  else if (info >= 11 && info <= 15) snprintf(b, n, "S%d Boss", info - 10);
  else if (info == 20) snprintf(b, n, "TLB");
  else if (info == 21) snprintf(b, n, "S5 Boss2");
  else if (info == 22) snprintf(b, n, "S5 Boss3");
  else if (info == 30) snprintf(b, n, "ALL");
  else if (rec_stage >= 0 && rec_stage <= 4) snprintf(b, n, "Stage %d", rec_stage + 1);
  else snprintf(b, n, "-");
}
// ---- for the Highscores screen (overlay.c): All Stages record of difficulty d, mode m (0-2), ship type t ----
int hs_get(int d, int m, int t, uint64_t *score, char *stage, int sn, int *cont, double *date) {
  if (d < 0 || d >= NDIFF || m < 0 || m > 2 || t < 0 || t >= NTYPE || !g_recs_ok) return 0;
  int slot = 6 + 6 * m; Rec *r = &g_recs.r[d][slot][t];
  uint64_t sc = (uint64_t)r->w[0] | ((uint64_t)r->w[1] << 32);
  if (!sc) return 0;
  *score = sc; info_name(g_recs.info[d][slot][t], (int)r->w[2], stage, sn); *cont = (int)r->w[6]; memcpy(date, &r->w[7], 8);
  return 1;
}
// page to open on: the difficulty set in the game's options and the last mode chosen (Original if none yet)
void hs_page(int *d, int *m) {
  int dd = g_sd ? rec_diff(g_sd) : -1; *d = dd >= 0 ? dd : 0;
  int mm = (int)GW(0x97b154); *m = mm >= 0 && mm <= 2 ? mm : 0;
  dslog("highscores: opened on difficulty %d (savedata %s), mode %d (game value %d)", *d, g_sd ? "known" : "not seen yet", *m, mm);
}
// reset: one difficulty (0-3) or all (-1); All Stages and Score Attack records
void hs_reset(int d) {
  for (int k = 0; k < NDIFF; k++) if (d < 0 || d == k) { memset(g_recs.r[k], 0, sizeof g_recs.r[k]); memset(g_recs.info[k], 0, sizeof g_recs.info[k]); }
  recs_save();
  dslog("highscores: reset %s%s", d < 0 ? "all difficulties" : "difficulty ", d < 0 ? "" : g_dname[d]);
}
// ---------------- Unlock All (overlay option) ----------------
// UNLOCK-ALL-y-pantalla-records.md. With the option ON the game is told that every mode and stage is open and that
// the credits are at their highest level (10). The game shows its "unlocked" notices only when it finds something
// still locked (game+0x38afa / 0x38bb6, credits game+0x55d44), so no notice appears; save.dat is never changed and
// OFF gives the real progress back.
static IMP g_gos_orig, g_gcs_orig, g_ggf_orig, g_ccn_orig;
static void unlock_note(int k, const char *what) {
  static int said[4]; if (said[k]) return; said[k] = 1;
  dslog("unlock all: the game asked %s - answered as unlocked", what);
}
// Asked by the end-of-game code (game+0x3852c..0x39600: "is Maniac / Ultra still locked?"), the real value is given,
// so a mode really earned while the option is ON is still saved (and its notice shown); the menus get "open".
// getClearStage:stageNo: (through game+0x28840, menus: number of selectable stages) is answered "cleared" outside
// gameplay only, for the same reason (in gameplay the end-of-stage code reads it to set the NEW marks).
IMPL static int gos_w(id self, SEL c, int m, int st) {
  extern int ov_unlock_all(void); extern volatile uint32_t g_lr_watch; g_sd = self;
  uint32_t from = GAMEADDR(g_lr_watch);
  if (ov_unlock_all() && m >= 0 && m <= 2 && st >= 0 && st <= 4 && !(from >= 0x3852c && from < 0x39600)) { unlock_note(0, "for an opened stage"); return 1; }
  if (ov_unlock_all() && from >= 0x3852c && from < 0x39600) dslogv("unlock all: end of game asked whether mode %d stage %d is open (from game+%#x) - real value given", m, st, from);
  return ((IMPL int (*)(id, SEL, int, int))g_gos_orig)(self, c, m, st);
}
IMPL static int gcs_w(id self, SEL c, int m, int st) {
  extern int ov_unlock_all(void); g_sd = self;
  if (ov_unlock_all() && m >= 0 && m <= 2 && st >= 0 && st <= 4) { unlock_note(1, "for a cleared stage"); return 1; }
  return ((IMPL int (*)(id, SEL, int, int))g_gcs_orig)(self, c, m, st);
}
// Modes: the menus count Maniac / Ultra as available when guide flag 7 / 8 is not 0 (game+0x16e8a4 number of modes,
// game+0x15c288 mode buttons; 1 = its "unlocked" notice is still to be shown, game+0x157f36; 2 = shown). Etapa 2g
// answered only the stage questions, so a new save had Maniac and Ultra locked (user, log-unlocktest). Only those
// three menu functions get 2; the notice code (game+0x165cd9..) and the end of the game get the real value.
IMPL static int ggf_w(id self, SEL c, int k) {
  extern int ov_unlock_all(void); extern volatile uint32_t g_lr_watch2; g_sd = self;
  uint32_t from = GAMEADDR(g_lr_watch2);
  int menu = (from >= 0x157f0d && from < 0x157f80) || (from >= 0x15c1cb && from < 0x15c2bc) || (from >= 0x16e8a4 && from < 0x16e910);
  int real = ((IMPL int (*)(id, SEL, int))g_ggf_orig)(self, c, k);
  if (ov_unlock_all() && (k == 7 || k == 8) && menu) {
    static int nlog; if (nlog < 12) { nlog++; dslogv("unlock all: menu (game+%#x) asked whether %s is unlocked (real value %d) - answered unlocked", from, k == 7 ? "Maniac" : "Ultra", real); }
    return 2;
  }
  return real;
}
IMPL static int ccn_w(id self, SEL c) {
  extern int ov_unlock_all(void); g_sd = self;
  if (ov_unlock_all()) { unlock_note(3, "for the number of credits (10)"); return 10; }
  return ((IMPL int (*)(id, SEL))g_ccn_orig)(self, c);
}
static void unlock_hooks(void) {
  Class_t *sd = objc_getClass("savedata"); if (!sd) return;
  g_gos_orig = class_lookup(sd, sel_registerName("getOpenedStage:stageNo:"));
  g_gcs_orig = class_lookup(sd, sel_registerName("getClearStage:stageNo:"));
  g_ggf_orig = class_lookup(sd, sel_registerName("getGuideFlag:"));
  g_ccn_orig = class_lookup(sd, sel_registerName("continueCanNum"));
  { extern SEL g_lr_watch_sel, g_lr_watch_sel2; g_lr_watch_sel = sel_registerName("getOpenedStage:stageNo:"); g_lr_watch_sel2 = sel_registerName("getGuideFlag:"); }
  if (!g_gos_orig || !g_gcs_orig || !g_ggf_orig || !g_ccn_orig) { dslog("[warning] unlock all: savedata methods NOT FOUND - the option does nothing"); return; }
  class_add(sd, "getOpenedStage:stageNo:", gos_w); class_add(sd, "getClearStage:stageNo:", gcs_w);
  class_add(sd, "getGuideFlag:", ggf_w); class_add(sd, "continueCanNum", ccn_w);
  extern int ov_unlock_all(void);
  dslog("unlock all: ready (option %s; save.dat is never changed)", ov_unlock_all() ? "ON" : "OFF");
}
static uint64_t rec_score(const uint32_t *w) { return (uint64_t)w[0] | ((uint64_t)w[1] << 32); }
IMPL static void *gls_w(id self, SEL c, int slot) {
  int d, t; Rec *r = rec_for(self, slot, &d, &t);
  if (!r) {   // (no valid difficulty / ship type yet, e.g. at start): the game's own record
    static int warned; if (warned++ < 5) dslog("records: read of slot %d with difficulty %d, ship type %d -> game's own table", slot, d, t);
    return ((IMPL void *(*)(id, SEL, int))g_gls_orig)(self, c, slot);
  }
  static int ls = -1, ld = -1, lt = -1; static uint64_t lsc = ~0ULL; static int nlog;
  if ((slot != ls || d != ld || t != lt || rec_score(r->w) != lsc) && nlog < 400) {
    char sn[48]; slot_name(slot, sn, sizeof sn); nlog++;
    dslogv("records: shown %s, %s, %s: %llu", g_dname[d], sn, g_tname[t], (unsigned long long)rec_score(r->w));
  }
  ls = slot; ld = d; lt = t; lsc = rec_score(r->w);
  return r->w;
}
IMPL static int sls_w(id self, SEL c, int slot, uint32_t *rec) {
  int d, t; Rec *r = rec_for(self, slot, &d, &t);
  int res = ((IMPL int (*)(id, SEL, int, uint32_t *))g_sls_orig)(self, c, slot, rec);   // the game's own table too
  if (!r || !rec) { dslog("[warning] records: record of slot %d not kept (difficulty %d, ship type %d)", slot, d, t); return res; }
  char sn[48]; slot_name(slot, sn, sizeof sn);
  int info = end_info((int)rec[2]);
  uint32_t first[9];
  if (g_credit > 0) {   // 1.03: the game gives its best credit; only the first one counts (ALL = 1CC)
    if (!g_first_ok) { dslog("[warning] records: %s, %s, %s - continue seen but the first credit is unknown; not saved", g_dname[d], sn, g_tname[t]); return res; }
    memcpy(first, rec, sizeof first); first[0] = g_first_score; first[1] = 0; first[2] = (uint32_t)g_first_stage; first[6] = 0;
    dslog("records: %s, %s, %s - the game gives %llu (credit %d); the first credit's %u is used", g_dname[d], sn, g_tname[t],
          (unsigned long long)rec_score(rec), (int)rec[6] + 1, g_first_score);
    rec = first; info = g_first_info;
  }
  uint64_t ns = rec_score(rec), os = rec_score(r->w);
  if (ns <= os) { dslog("records: %s, %s, %s: %llu is not above %llu, not saved", g_dname[d], sn, g_tname[t], (unsigned long long)ns, (unsigned long long)os); return res; }
  for (int k = 0; k < 7; k++) r->w[k] = rec[k];
  double now = (double)time(NULL) - 978307200.0;   // NSDate reference date (2001-01-01), as the game stores it
  memcpy(&r->w[7], &now, 8);
  g_recs.info[d][slot][t] = (uint8_t)info;
  recs_save();
  char en[24]; info_name(info, (int)rec[2], en, sizeof en);
  dslog("records: NEW RECORD %s, %s, %s: %llu (before %llu), %s, continue %d, saved in %s", g_dname[d], sn, g_tname[t],
        (unsigned long long)ns, (unsigned long long)os, en, (int)rec[6], REC_FILE);
  return res;
}
// -[savedata getLocalYear: / Month: / Day: / Hour: / Min: / Second:]: the game's own code turns the date of the slot
// into the value; our record's date is put into the game's slot for the call and then restored.
#define DATE_W(i) IMPL static int date_w##i(id self, SEL c, int slot) { \
    uint32_t *g = ((IMPL uint32_t *(*)(id, SEL, int))g_gls_orig)(self, sel_registerName("getLocalScore:"), slot); \
    Rec *r = rec_for(self, slot, NULL, NULL); \
    if (!g || !r) return ((IMPL int (*)(id, SEL, int))g_date_orig[i])(self, c, slot); \
    uint32_t keep[2] = {g[7], g[8]}; g[7] = r->w[7]; g[8] = r->w[8]; \
    int v = ((IMPL int (*)(id, SEL, int))g_date_orig[i])(self, c, slot); \
    g[7] = keep[0]; g[8] = keep[1]; return v; }
DATE_W(0) DATE_W(1) DATE_W(2) DATE_W(3) DATE_W(4) DATE_W(5)
static void records_hooks(void) {
  static const char *const dsel[6] = {"getLocalYear:", "getLocalMonth:", "getLocalDay:", "getLocalHour:", "getLocalMin:", "getLocalSecond:"};
  void *const dw[6] = {(void *)date_w0, (void *)date_w1, (void *)date_w2, (void *)date_w3, (void *)date_w4, (void *)date_w5};
  Class_t *sd = objc_getClass("savedata");
  int ok = 0;
  if (sd) {
    g_gls_orig = class_lookup(sd, sel_registerName("getLocalScore:"));
    g_sls_orig = class_lookup(sd, sel_registerName("setLocalScore:record:"));
    ok = g_gls_orig && g_sls_orig;
    for (int i = 0; i < 6; i++) g_date_orig[i] = class_lookup(sd, sel_registerName(dsel[i]));
  }
  if (!ok) { dslog("[warning] records: savedata methods NOT FOUND - the game's own records are used"); return; }
  recs_load();
  class_add(sd, "getLocalScore:", gls_w); class_add(sd, "setLocalScore:record:", sls_w);
  for (int i = 0; i < 6; i++)   // (a date getter that is missing only leaves that date as the game has it)
    if (g_date_orig[i]) class_add(sd, dsel[i], dw[i]); else dslog("[warning] records: savedata %s not found", dsel[i]);
  g_recs_ok = 1;
  dslog("records: separated by difficulty, mode, character and shot type (%s)", REC_FILE);
  unlock_hooks();
}
IMPL static void MainLoop_timed(id self, SEL c) {
  g_mainloop_count++;
  lowfix_report();
  // The game's own slowdown (Wait Control option, RALENTIZACION-iOS-y-360.md): +[GameMain MainLoop] estimates how
  // long the arcade board would have taken for the frame and calls game+0xc3c8(n), which stores n at 0x765b84 (only
  // writer) and, for n > 1, sleeps (n - 1) x 16666 us with usleep. Build 1z took the usleep's return address to
  // recognise it, but our stack realignment (realign_call) can change that address: it never matched. Now 0x765b84 is
  // cleared before the call and read after it (0 = not called this frame, e.g. menus).
  volatile int32_t *wait_n = (volatile int32_t *)(g_base + 0x765b84 - g_vmbase);
  *wait_n = 0;
  void gfx_phase_mainloop(int inside, uint64_t ml_us);
  gfx_phase_mainloop(1, 0);   // drawing detail (gl.c): GL calls inside MainLoop are counted apart
  uint64_t t0 = sceKernelGetProcessTimeWide();
  ((IMPL void (*)(id, SEL))g_mainloop_orig)(self, c);
  uint64_t ml = sceKernelGetProcessTimeWide() - t0;
  g_t_mainloop += ml;
  gfx_phase_mainloop(0, ml);
  { void slowdown_note(unsigned us, int n); slowdown_note(*wait_n > 1 ? (unsigned)(*wait_n - 1) * 16667u : 0, *wait_n); }
  { static int last = -1; int wc = *(volatile int32_t *)(g_base + 0x98e874 - g_vmbase);   // the game's copy of the option
    if (wc != last) { last = wc; dslog("game: Wait Control %s (the game's own slowdown %s)", wc ? "ON" : "OFF", wc ? "active" : "off"); } }
  { void boss_diag(void); boss_diag(); }
  bgm_track();
  larsa_track();
  credit_track();
}
// ---------------- watchdog: main-thread stall diagnosis (Game Over hang) ----------------
// If the main run loop has not completed an iteration for 3 s, the log gets: what the main thread was running
// (breadcrumb set by the run loop), the state of every thread of the port, and then, once each, every wait
// function that is called while stalled, with the thread and the game address that called it.
volatile uint32_t g_loop_iter; const char *volatile g_crumb = "start"; volatile const char *g_crumb_sel = "";
volatile int g_stall;
static SceUID g_wd_uids[24]; static const char *g_wd_names[24]; static int g_wd_n;
void wd_register(SceUID uid, const char *name) { if (g_wd_n < 24) { g_wd_uids[g_wd_n] = uid; g_wd_names[g_wd_n] = name; g_wd_n++; } }
static const char *addr_txt(void *ra, char *b) {
  uintptr_t a = (uintptr_t)ra;
  if (a >= g_base && a < g_base + g_vmsize) sprintf(b, "game+%#x", GAMEADDR(a)); else sprintf(b, "eboot:%p", ra);
  return b;
}
void stall_note(const char *what, void *ra, const char *extra) {
  if (!g_stall) return;
  static struct { const char *w; void *ra; SceUID t; } seen[48]; static int n;
  SceUID t = sceKernelGetThreadId();
  for (int i = 0; i < n; i++) if (seen[i].w == what && seen[i].ra == ra && seen[i].t == t) return;
  if (n >= 48) return;
  seen[n].w = what; seen[n].ra = ra; seen[n].t = t; n++;
  extern int threads_is_main(void);
  char b[32]; SceKernelThreadInfo ti; ti.size = sizeof(ti); const char *nm = "?";
  if (sceKernelGetThreadInfo(t, &ti) >= 0) nm = ti.name;
  dslog("[CPU-bound] stall: %s thread '%s' waiting in %s%s%s, called from %s", threads_is_main() ? "MAIN" : "other", nm, what,
        extra ? " " : "", extra ? extra : "", addr_txt(ra, b));
}
static void wd_threads(const char *when) {
  static const char *st[] = {"?", "running", "ready", "?", "standby", "?", "?", "?", "waiting"};
  for (int i = 0; i < g_wd_n; i++) {
    SceKernelThreadInfo ti; ti.size = sizeof(ti);
    if (sceKernelGetThreadInfo(g_wd_uids[i], &ti) < 0) continue;   // ended
    dslog("  %s thread '%s' (%s): status %s (%u), wait type %#x on %#x, priority %d, core %d, CPU time %llu us",
          when, ti.name, g_wd_names[i], ti.status <= 8 ? st[ti.status] : "dormant/dead", ti.status, ti.waitType, ti.waitId,
          ti.currentPriority, ti.currentCpuId, (unsigned long long)ti.runClocks);
  }
}
static int wd_thread(SceSize n, void *p) {
  uint32_t last = g_loop_iter, lastml = g_mainloop_count; int still = 0, reported = 0;
  for (;;) {
    sceKernelDelayThread(500000);
    { void lowfix_report(void); lowfix_report(); }
    { static int reg; extern int threads_main_uid(void); if (!reg && threads_main_uid()) { reg = 1; wd_register(threads_main_uid(), "main thread"); } }
    uint32_t it = g_loop_iter;
    if (it != last) { last = it; lastml = g_mainloop_count;
      if (reported) { dslog("stall: the main loop is running again"); g_stall = 0; reported = 0; } still = 0; continue; }
    if (++still == 6 && !reported) {   // 3 s
      reported = 1;
      dslog("[CPU-bound] stall: main-thread stall, the main loop has not advanced for 3 s (inside: %s %s; game logic frames %s)",
            g_crumb, g_crumb_sel ? (const char *)g_crumb_sel : "", g_mainloop_count != lastml ? "still advancing" : "stopped");
      wd_threads("at 3 s:");
      g_stall = 1;
    }
    if (still == 16 && reported) { dslog("stall: 8 s (CPU time growing = busy loop, not a wait)"); wd_threads("at 8 s:"); }
  }
  return 0;
}
void watchdog_start(void) {
  SceUID t = sceKernelCreateThread("mh_watchdog", wd_thread, 0x10000100 - 0x20, 0x4000, 0, 0, NULL);
  if (t >= 0) sceKernelStartThread(t, 0, NULL);
}

// ---------------- sleep / resume (1.01) ----------------
// One log line when the Vita goes to sleep and one when it wakes up; on resume the CPU speed is set again (gl.c).
static int power_cb(int id, int count, int notify, void *common) {
  static int asleep;   // the system and the app notices both arrive: one line per sleep and per wake
  if ((notify & (SCE_POWER_CB_SYSTEM_SUSPEND | SCE_POWER_CB_APP_SUSPEND)) && !asleep) { asleep = 1; dslog("power: the Vita is going to sleep"); dslog_flush(); }
  if (notify & (SCE_POWER_CB_SYSTEM_RESUME | SCE_POWER_CB_APP_RESUME)) {
    if (asleep) { asleep = 0; dslog("power: the Vita woke up (CPU %d MHz)", scePowerGetArmClockFrequency()); }
    void gfx_clock_reapply(void); gfx_clock_reapply(); }   // (on every resume, logged or not)
  return 0;
}
static int power_thread(SceSize n, void *p) {
  SceUID cb = sceKernelCreateCallback("power_cb", 0, power_cb, NULL);
  int r = cb >= 0 ? scePowerRegisterCallback(cb) : cb;
  dslog("power: sleep / resume callback %s (%#x)", r >= 0 ? "registered" : "NOT registered", r);
  for (;;) sceKernelDelayThreadCB(1000000);
  return 0;
}
static void power_watch_start(void) {
  SceUID t = sceKernelCreateThread("mh_power", power_thread, 0x10000100 - 0x20, 0x4000, 0, 0, NULL);
  if (t >= 0) sceKernelStartThread(t, 0, NULL);
}

// ---------------- fix: hang at "Now Loading" after Game Over (build 8) ----------------
// -[evacBgmPlayer dealloc] (0x1bc94) waits with usleep(1000) until its streaming thread isFinished. That thread
// (-streamingBufferThread:, 0x1a858) only ends when cancelFlag (ivar 0x98) is set, and only -stop sets it, and only
// while isPlaying (ivar 0x10) is still true. A track that is not looped (the Game Over tune) clears isPlaying when it
// ends, so a player released after its tune finished waits forever. The flag is set before the original dealloc.
static IMP g_bgm_dealloc_orig;
IMPL static void bgm_dealloc(id self, SEL c) {
  uint8_t *o = (uint8_t *)self;
  { static int k; if (k++ < 40) dslog("music: player %p released (playing %d, cancel flag %d)", self, o ? o[0x10] : -1, o ? o[0x98] : -1); }
  if (o && !o[0x98]) { o[0x98] = 1; static int n; if (n++ < 3) dslog("music: player released without stop, streaming thread told to end (fix for the Game Over hang)"); }
  ((IMPL void (*)(id, SEL))g_bgm_dealloc_orig)(self, c);
}
// ---------------- OpenFeint ----------------
// Futari carries the whole OpenFeint SDK inside its executable (Bug Princess only had an empty evacOF). Its online
// service closed in 2012; on the Vita it would try the network, a web view and a database. Like touchHLE (which
// treats the class as missing), every class method of OpenFeint returns 0 / nil / NO, so the game sees it offline.
IMPL static id of_stub(id self, SEL c) {
  static int n; if (n++ < 30) dslog("OpenFeint: +[OpenFeint %s] -> nil (offline)", c ? (const char *)c : "?");
  return 0;
}
static void openfeint_off(void) {
  Class_t *of = objc_getClass("OpenFeint");
  if (!of) { dslog("OpenFeint: class not found"); return; }
  int n = 0;
  method_list_t *ml = RO(of->isa)->baseMethods;
  if (ml) for (uint32_t i = 0; i < ml->count; i++) { class_add_meta(of, ml->m[i].name, of_stub); n++; }
  const GameSection *cs = game_section("__objc_catlist");   // categories of OpenFeint (OpenFeint+Dashboard...)
  if (cs) for (uint32_t k = 0; k < cs->size / 4; k++) {
    category_t *cat = ((category_t **)(uintptr_t)cs->addr)[k];
    if (cat && cat->cls == of && cat->cmeth)
      for (uint32_t i = 0; i < cat->cmeth->count; i++) { class_add_meta(of, cat->cmeth->m[i].name, of_stub); n++; }
  }
  dslog("OpenFeint: %d class methods turned off (offline)", n);
}

// ---------------- load trace (diagnostics build) ----------------
// What the game asks its file manager to load, and which load ID each texture belongs to (gl.c prints g_cur_loadid
// next to every texture upload).
volatile int g_cur_loadid = -1;
#define LT_WRAP(name, sel, fmt) \
  static IMP lt_##name; \
  IMPL static id lt_##name##_w(id self, SEL c, uint32_t a, uint32_t b, uint32_t d, uint32_t e, uint32_t f) { \
    dslogv("[RAM-bound] load: -[filemanager " sel "] " fmt, a, b, d, e, f); \
    return ((IMPL id (*)(id, SEL, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t))lt_##name)(self, c, a, b, d, e, f); }
LT_WRAP(req, "FileLoadReq:uiType:", "file %u uiType %u%.0u%.0u%.0u")
LT_WRAP(pack, "FileLoadReqCGPack:", "pack %u%.0u%.0u%.0u%.0u")
LT_WRAP(pack256, "FileLoadReqCGPack256:packNo:", "list %u packNo %u%.0u%.0u%.0u")
LT_WRAP(rel, "FileImageRelease:", "%u%.0u%.0u%.0u%.0u")
static IMP lt_mk, lt_mk2;
IMPL static id lt_mk_w(id self, SEL c, uint32_t data, uint32_t loadid, uint32_t w, uint32_t h, uint32_t ps) {
  g_cur_loadid = (int)loadid;
  id r = ((IMPL id (*)(id, SEL, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t))lt_mk)(self, c, data, loadid, w, h, ps);
  g_cur_loadid = -1; return r;
}
IMPL static id lt_mk2_w(id self, SEL c, uint32_t data, uint32_t loadid, uint32_t w, uint32_t h, uint32_t ps) {
  g_cur_loadid = (int)loadid;
  id r = ((IMPL id (*)(id, SEL, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t))lt_mk2)(self, c, data, loadid, w, h, ps);
  g_cur_loadid = -1; return r;
}
static void load_trace_hooks(void) {
  Class_t *fm = objc_getClass("filemanager"); if (!fm) { dslog("load trace: filemanager not found"); return; }
  #define HOOK(var, sel, fn) { var = class_lookup(fm, sel_registerName(sel)); if (var) class_add(fm, sel, fn); }
  HOOK(lt_req, "FileLoadReq:uiType:", lt_req_w); HOOK(lt_pack, "FileLoadReqCGPack:", lt_pack_w);
  HOOK(lt_pack256, "FileLoadReqCGPack256:packNo:", lt_pack256_w); HOOK(lt_rel, "FileImageRelease:", lt_rel_w);
  HOOK(lt_mk, "makeTextureWithBitmapData:loadId:width:height:pixelsize:", lt_mk_w);
  HOOK(lt_mk2, "makeTextureWithBitmapDataTextureOnly:loadId:width:height:pixelsize:", lt_mk2_w);
  dslog("load trace: on (file manager requests and texture uploads are logged)");
}

void mushi_hooks(void) {
  watchdog_start();
  power_watch_start();
  if (DS_VERBOSE) load_trace_hooks();   // (diagnostics builds only)
  openfeint_off();
  { Class_t *b = objc_getClass("evacBgmPlayer");
    if (b) { g_bgm_dealloc_orig = class_lookup(b, sel_registerName("dealloc")); if (g_bgm_dealloc_orig) class_add(b, "dealloc", bgm_dealloc); }
    if (!g_bgm_dealloc_orig) dslog("[warning] evacBgmPlayer dealloc not found: Game Over hang fix not installed"); }
  Class_t *gm = objc_getClass("GameMain");
  if (gm) { g_mainloop_orig = class_lookup(gm->isa, sel_registerName("MainLoop")); if (g_mainloop_orig) class_add_meta(gm, "MainLoop", MainLoop_timed); }
  dslog("measurement: +[GameMain MainLoop] %s", g_mainloop_orig ? "timed" : "NOT FOUND");
  records_hooks();
  // (History diagnostics hooks no longer installed: the History issue was solved in build 13)
}

// ---------------- diagnostics: History text (messageLabelView labels) ----------------
// The History text scrolls over the title. Logs how the game moves and hides its labels, to compare with iOS.
static IMP g_lbl_pos, g_lbl_vis;
IMPL static void Lbl_pos_diag(id self, SEL c, int idx, float x, float y) {
  static int n; if (n++ < 60) dslogv("diag: messageLabelView label %d position (%.1f, %.1f)", idx, x, y);
  ((IMPL void (*)(id, SEL, int, float, float))g_lbl_pos)(self, c, idx, x, y);
}
IMPL static void Lbl_vis_diag(id self, SEL c, int idx, int vis) {
  static int n; if (n++ < 60) dslogv("diag: messageLabelView label %d visible %d", idx, vis);
  ((IMPL void (*)(id, SEL, int, int))g_lbl_vis)(self, c, idx, vis);
}
void mushi_hooks_diag(void) {
  Class_t *k = objc_getClass("messageLabelView"); if (!k) return;
  g_lbl_pos = class_lookup(k, sel_registerName("changePosition:position:"));
  g_lbl_vis = class_lookup(k, sel_registerName("changeVisible:visible:"));
  if (g_lbl_pos) class_add(k, "changePosition:position:", Lbl_pos_diag);
  if (g_lbl_vis) class_add(k, "changeVisible:visible:", Lbl_vis_diag);
}
