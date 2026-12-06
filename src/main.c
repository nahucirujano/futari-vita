#include <stdio.h>
// Bug Princess 2 (Mushihimesama Futari) for PS Vita: loads the iOS executable (game.bin) and runs its main().
#include <psp2/kernel/threadmgr.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/ctrl.h>
#include <kubridge.h>
#include <string.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include "ds.h"
int convert_game(const char *src, const char *relpath, const char *dst, char *err, int errlen);
uint32_t relocs_file_crc(const char *path);
#define RELOCS_PATH "app0:res/relocs.bin"
#include "tstate.h"

// Heap for the game. Test build 1 asked for 224 MiB and then the 32 MiB block of the executable did not fit
// (0x80024302, no free physical page). packOnMemory.dat alone is 115 MiB (Bug Princess: 85 MiB in a 160 MiB heap).
int _newlib_heap_size_user = 192 * 1024 * 1024;

// ---- safety net for missed relocations ----
// Futari is not position-independent: the port moves every address of the rebuilt list (relocs.bin). An address
// that the list missed still points to the original iOS location (0x1000-0x1fb5000), which is not mapped on the
// Vita, so using it raises a data abort (read/write) or a prefetch abort (call). Here the register that holds the
// old address is moved by the slide and the instruction runs again. Each new place is logged once (lowfix_report),
// so it can be added to the list.
typedef struct { uint32_t pc, lr, far, val; uint8_t reg, type; } LowFix;
static LowFix g_lf[512]; static volatile uint32_t g_lf_n, g_lf_total, g_lf_rep;
static uint32_t g_lf_lastpc, g_lf_lastfar;
static int lowptr_fix(KuKernelExceptionContext *c) {
  if (!g_base) return 0;
  uint32_t lo = g_vmbase, hi = g_vmbase + g_vmsize, slide = g_base - g_vmbase;
  uint32_t *r = &c->r0; int reg = -1; uint32_t val = 0;
  if (c->exceptionType == 1) {                       // prefetch abort: a call through an old function address
    if (c->pc < lo || c->pc >= hi) return 0;
    val = c->pc; c->pc += slide; reg = 15;
  } else if (c->exceptionType == 0) {                // data abort: read or write through an old address
    uint32_t far = c->FAR, best = 0xffffffffu;
    if (far < lo || far >= hi) return 0;
    for (int i = 0; i < 15; i++) {
      if (i == 13) continue;                         // sp
      uint32_t v = r[i]; if (v < lo || v >= hi) continue;
      if (v < 0x280000u) continue;   // reads/writes go to data (>= 0x2b5000): small values are indexes or IDs, not bases
      // the base is at or below the address (offset < 1 MiB), or just above it (negative offset, e.g.
      // "ldrh r0, [sl, #-2]" at game+0xdb89a, test build 1i); bases below come first
      uint32_t dd;
      if (far >= v && far - v < 0x100000u) dd = far - v;
      else if (v > far && v - far < 0x1000u) dd = 0x100000u + (v - far);
      else continue;
      if (dd < best) { best = dd; reg = i; }
    }
    if (reg < 0) return 0;
    val = r[reg]; r[reg] += slide;
  } else return 0;
  // same instruction and address again and again: the change of the register was not applied
  if (c->pc == g_lf_lastpc && c->FAR == g_lf_lastfar) { if (++g_lf_rep > 20000) return 0; } else g_lf_rep = 0;   // 20000 in a row: not applied
  g_lf_lastpc = c->pc; g_lf_lastfar = c->FAR;
  g_lf_total++;
  uint32_t pc = reg == 15 ? val : c->pc;
  // places already logged: small hash set (this runs on every fix, up to tens of thousands per second)
  static uint32_t seen_tab[2048];
  uint32_t key = (pc | c->exceptionType) ^ 0x80000000u, h = (key * 2654435761u) >> 21, seen = 0;
  for (int probe = 0; probe < 2048; probe++, h = (h + 1) & 2047) {
    if (seen_tab[h] == key) { seen = 1; break; }
    if (!seen_tab[h]) { seen_tab[h] = key; break; }
  }
  if (!seen && g_lf_n < 512) { g_lf[g_lf_n] = (LowFix){pc, c->lr, c->FAR, val, (uint8_t)reg, (uint8_t)c->exceptionType}; __sync_synchronize(); g_lf_n++; }
  return 1;
}
// Called from the game loop (mushi.c) and the watchdog: prints new places, and the rate if it costs time.
void lowfix_report(void) {
  static uint32_t printed, last_total; static uint64_t last_t;
  while (printed < g_lf_n) {
    LowFix *f = &g_lf[printed++];
    int pc_g = f->pc >= g_base && f->pc < g_base + g_vmsize, lr_g = f->lr >= g_base && f->lr < g_base + g_vmsize;
    dslog("[CPU-bound] [reloc-miss] %s at %s%#x (lr %s%#x): old address %08x in %s%d, fixed on the fly (FAR %08x). Please send log.txt",
          f->type ? "call" : "access", pc_g ? "game+" : "eboot:", pc_g ? GAMEADDR(f->pc) : f->pc,
          lr_g ? "game+" : "eboot:", lr_g ? GAMEADDR(f->lr) : f->lr, f->val, f->reg == 15 ? "pc" : "r", f->reg == 15 ? 0 : f->reg, f->far);
  }
  uint64_t t = sceKernelGetProcessTimeWide();
  if (t - last_t >= 1000000) {
    uint32_t d = g_lf_total - last_total;
    if (d > 200) dslog("[CPU-bound] [reloc-miss] %u on-the-fly fixes in the last second (each costs a CPU exception: main-thread stall risk)", d);
    last_total = g_lf_total; last_t = t;
  }
}
static void lowfix_selftest(void) {   // reads the image through its old address: the safety net must fix it
  uint32_t off = 0x302000 - 0x1000;                // start of __DATA (old addresses below 0x280000 are not fixed)
  uint32_t want = *(volatile uint32_t *)(g_base + off), got;
  uint32_t p = g_vmbase + off;
  __asm__ volatile("ldr %0, [%1]" : "=r"(got) : "r"(p) : "memory");
  if (got == want) dslog("[OK] relocation safety net works (old address read and fixed)");
  else dslog("[warning] relocation safety net: read %08x, expected %08x", got, want);
  g_lf_n = 0; g_lf_total = 0;   // the test itself is not a missed relocation
}

// The handler runs on the stack of the thread that faulted. iOS code only keeps the stack 4-byte aligned, and our
// code (NEON spills) needs 8: test build 1c crashed inside the handler itself (alignment fault on a vld1 at sp).
// on_exception_tramp aligns the stack, calls the handler and restores it.
__attribute__((used)) void on_exception(KuKernelExceptionContext *c);
__asm__(".arm\n .align 2\n .global on_exception_tramp\n .type on_exception_tramp, %function\n on_exception_tramp:\n"
        "  mov r12, sp\n  bic sp, sp, #7\n  push {r12, lr}\n  bl on_exception\n  pop {r12, lr}\n  mov sp, r12\n  bx lr\n .thumb\n");
void on_exception_tramp(KuKernelExceptionContext *c);
__attribute__((used)) void on_exception(KuKernelExceptionContext *c) {
  if (lowptr_fix(c)) return;                         // missed relocation: fixed, the instruction runs again
  if (g_lf_rep > 20000) dslog("[error] relocation safety net: the fixed register was not applied (kubridge?)");
  static const char *tipo[] = {"data abort", "prefetch abort", "undefined instruction"};
  int in_game = c->pc >= g_base && c->pc < g_base + g_vmsize;
  SceKernelThreadInfo ti = {sizeof(ti)};
  sceKernelGetThreadInfo(sceKernelGetThreadId(), &ti);
  dslog("[crash] thread '%s' stack %p-%p", ti.name, ti.stack, (char *)ti.stack + ti.stackSize);
  int lr_game = c->lr >= g_base && c->lr < g_base + g_vmsize;
  dslog("[CPU-bound] [crash] %s: pc=%s%#x lr=%s%#x FAR=%08x sp=%08x",
        c->exceptionType < 3 ? tipo[c->exceptionType] : "?", in_game ? "game+" : "eboot:",
        in_game ? GAMEADDR(c->pc) : (unsigned)c->pc, lr_game ? "game+" : "eboot:", lr_game ? GAMEADDR(c->lr) : (unsigned)c->lr,
        (unsigned)c->FAR, (unsigned)c->sp);
  dslog("r0=%08x r1=%08x r2=%08x r3=%08x r4=%08x r5=%08x r6=%08x r7=%08x",
        (unsigned)c->r0, (unsigned)c->r1, (unsigned)c->r2, (unsigned)c->r3, (unsigned)c->r4, (unsigned)c->r5, (unsigned)c->r6, (unsigned)c->r7);
  dslog("eboot: on_exception at %p (to locate pc/lr in the ELF)", (void *)on_exception);
  { char buf[400]; int o = 0; uint32_t *sp = (uint32_t *)c->sp;   // game return addresses on the stack
    for (int i = 0; i < 128 && o < 360; i++) { uint32_t w = sp[i]; if (w >= g_base && w < g_base + g_vmsize && (w & 1)) o += snprintf(buf + o, sizeof(buf) - o, "game+%x ", GAMEADDR(w)); }
    dslog("stack (game return addresses): %s", o ? buf : "(ninguno)"); }
  dslog("Please send a photo of this screen or the file " GAME_DIR "/log.txt. Press START to exit.");
  dslog_flush();
  { int psvDebugScreenShow(void); psvDebugScreenShow(); }   // vitaGL owns the display: show the error text
  for (;;) {
    SceCtrlData pad; sceCtrlPeekBufferPositive(0, &pad, 1);
    if (pad.buttons & SCE_CTRL_START) { dslog_flush(); sceKernelExitProcess(0); }
    sceKernelDelayThread(50000);
  }
}

static int game_thread(SceSize args, void *argp) {
  STACK_PAD();
  uint32_t main_addr = *(uint32_t *)argp;
  static char *argv[] = {GAME_EXE, NULL};
  threads_set_main();
  dslog("calling main() at game+%#x", GAMEADDR(main_addr));
  int r = ((int (*)(int, char **))main_addr)(1, argv);
  dslog("main() returned %d", r);
  return 0;
}

int main(void) {
  dslog_init();
  dslog(GAME_TITLE " Vita (test). Build " __DATE__ " " __TIME__);
  KuKernelExceptionHandlerOpt opt = {sizeof(opt)};
  for (int t = 0; t < 3; t++) kuKernelRegisterExceptionHandler(t, on_exception_tramp, NULL, &opt);

  // First launch: build game.bin from the iOS executable copied by the user (convert.c).
  // game.bin is rebuilt when it is missing, old (format 3) or made with another relocs.bin.
  { SceIoStat st; FILE *g = fopen(GAME_DIR "/game.bin", "rb"); uint32_t hd[12] = {0};
    if (g) { fread(hd, 4, 12, g); fclose(g); }
    uint32_t rc = relocs_file_crc(RELOCS_PATH);
    { SceIoStat rs; long rsz = sceIoGetstat(RELOCS_PATH, &rs) < 0 ? -1 : (long)rs.st_size;
      dslog("relocs.bin: %ld bytes, check %08x (game.bin %08x)", rsz, (unsigned)rc, (unsigned)hd[11]); }
    if (memcmp(hd, "DSLD", 4) || hd[1] != 3 || hd[11] != rc) {
      if (hd[0]) dslog("game.bin was made with another relocation list: rebuilding it");
      dslog("First launch: preparing the game files, please wait...");
      uint64_t t0 = sceKernelGetProcessTimeWide(); char err[256];
      int r = convert_game(GAME_DIR "/app/" GAME_EXE, RELOCS_PATH, GAME_DIR "/game.tmp", err, sizeof err);
      if (r == 0) { sceIoRemove(GAME_DIR "/game.bin"); sceIoRename(GAME_DIR "/game.tmp", GAME_DIR "/game.bin");
                    dslog("[OK] game.bin created in %.1f s", (sceKernelGetProcessTimeWide() - t0) / 1e6); }
      else { dslog("[error] %s", err);
             // a damaged read of app0 (seen once on 1m): retry once before giving up
             uint32_t rc2 = relocs_file_crc(RELOCS_PATH);
             dslog("relocs.bin re-read: check %08x (first read %08x)", (unsigned)rc2, (unsigned)rc);
             r = convert_game(GAME_DIR "/app/" GAME_EXE, RELOCS_PATH, GAME_DIR "/game.tmp", err, sizeof err);
             if (r == 0) { sceIoRemove(GAME_DIR "/game.bin"); sceIoRename(GAME_DIR "/game.tmp", GAME_DIR "/game.bin"); dslog("[OK] game.bin created on the second try"); }
             else { dslog("[error] %s (second try). If this repeats, reinstall the VPK. An older game.bin will be used if present.", err); } }
      (void)st;
    } }
  uint32_t main_addr = 0;
  if (load_game(GAME_DIR "/game.bin", &main_addr) == 0) {
    lowfix_selftest();
    SceUID th = sceKernelCreateThread("mh_main", game_thread, 0x40, 2 * 1024 * 1024, 0, 0x10000 /* core 0 */, NULL);
    sceKernelStartThread(th, sizeof(main_addr), &main_addr);
    sceKernelWaitThreadEnd(th, NULL, NULL);
  }
  dslog("The game has stopped. Press START to exit.");
  { int psvDebugScreenShow(void); psvDebugScreenShow(); }
  for (;;) {
    SceCtrlData pad; sceCtrlPeekBufferPositive(0, &pad, 1);
    if (pad.buttons & SCE_CTRL_START) break;
    sceKernelDelayThread(50000);
  }
  { dslog_flush(); sceKernelExitProcess(0); }
  return 0;
}
