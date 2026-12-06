// Bug Princess 2 (Futari) iOS -> PS Vita: loader for the armv7 executable (converted to game.bin by convert.c / macho_prep.py)
#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/io/fcntl.h>
#include <kubridge.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "ds.h"

extern int _newlib_heap_size_user;
uintptr_t g_base;      // actual address where the image was mapped
uint32_t  g_vmbase;    // original address (0x1000)
uint32_t  g_vmsize;
static const char *g_strtab;
GameSection g_sections[16]; uint32_t g_nsections;
static uint32_t g_nfunc_missing;
static const char **g_thunk_name;
static uint32_t *g_thunk_hits;

// ---- trampoline for unimplemented functions: r12 = index ----
uint32_t missing_c(uint32_t idx, uint32_t a0, uint32_t a1, uint32_t lr) {
  if (g_thunk_hits[idx]++ < 3)
    dslog("[CPU-bound] [not-implemented] %s(r0=%08x r1=%08x) from game+%#x",
          g_thunk_name[idx], a0, a1, (unsigned)(lr - g_base + g_vmbase));
  return 0;
}
// iOS armv7 only guarantees a 4-byte aligned stack; our code (AAPCS) assumes 8 and uses aligned NEON accesses
// on the stack. That is why every entry point called from the game realigns the stack.
__asm__(
  ".arm\n .align 2\n .global missing_entry\n .type missing_entry, %function\n missing_entry:\n"
  "  push {r4, lr}\n  mov r4, sp\n"
  "  mov r3, lr\n  mov r2, r1\n  mov r1, r0\n  mov r0, r12\n"
  "  mov r12, sp\n  bic r12, r12, #7\n  mov sp, r12\n"
  "  bl missing_c\n"
  "  mov sp, r4\n  mov r1, #0\n  pop {r4, pc}\n"
  ".thumb\n");
void missing_entry(void);
// realign_call: r12 = target. If the stack is misaligned, copies 24 words of stack arguments
// to an aligned area and calls the target; if it is already aligned, jumps straight to it.
__asm__(
  ".arm\n .align 2\n .global realign_call\n .type realign_call, %function\n realign_call:\n"
  // counters for the drawing detail (gl.c, build 2b): calls, and calls with a misaligned stack (copy below)
  "  push {r0, r1}\n  ldr r0, =g_rc_calls\n  ldr r1, [r0]\n  add r1, r1, #1\n  str r1, [r0]\n  pop {r0, r1}\n"
  "  tst sp, #4\n  bxeq r12\n"
  // Build 2c: the target is the game's own code (an Objective-C method of the game): it runs with the 4-byte stack
  // alignment of iOS, as on the iPhone, so it is entered directly, without the 96-byte copy (build 2b: ~800 copies
  // per frame while drawing).
  "  push {r0, r1}\n  ldr r0, =g_game_lo\n  ldr r0, [r0]\n  cmp r12, r0\n  blo 2f\n"
  "  ldr r1, =g_game_hi\n  ldr r1, [r1]\n  cmp r12, r1\n  bhs 2f\n"
  "  ldr r0, =g_rc_game\n  ldr r1, [r0]\n  add r1, r1, #1\n  str r1, [r0]\n  pop {r0, r1}\n  bx r12\n"
  "2:\n  ldr r0, =g_rc_mis\n  ldr r1, [r0]\n  add r1, r1, #1\n  str r1, [r0]\n"
  // build 2d: the destination of every copy goes into a 256-entry ring (gl.c reports the most frequent ones)
  "  and r1, r1, #255\n  ldr r0, =g_rc_ring\n  str r12, [r0, r1, lsl #2]\n  pop {r0, r1}\n"
  "  push {r4, r5, r6, lr}\n"
  "  add r4, sp, #16\n  mov r5, sp\n"
  "  sub sp, sp, #96\n  bic sp, sp, #7\n"
  "  mov r6, #0\n"
  "1: ldr lr, [r4, r6]\n  str lr, [sp, r6]\n  add r6, r6, #4\n  cmp r6, #96\n  blt 1b\n"
  "  blx r12\n"
  "  mov sp, r5\n  pop {r4, r5, r6, pc}\n"
  // realign_nocopy: for our functions that take all their arguments in registers (maths, integer division): with a
  // misaligned stack it only aligns sp for the call, without copying 96 bytes of possible stack arguments (build 2b:
  // ~2700 copies per frame inside the game logic).
  ".global realign_nocopy\n .type realign_nocopy, %function\n realign_nocopy:\n"
  "  push {r0, r1}\n  ldr r0, =g_rc_calls\n  ldr r1, [r0]\n  add r1, r1, #1\n  str r1, [r0]\n  pop {r0, r1}\n"
  "  tst sp, #4\n  bxeq r12\n"
  "  push {r0, r1}\n  ldr r0, =g_rc_nocopy\n  ldr r1, [r0]\n  add r1, r1, #1\n  str r1, [r0]\n  pop {r0, r1}\n"
  "  push {r4, lr}\n  mov r4, sp\n  bic sp, sp, #7\n  blx r12\n  mov sp, r4\n  pop {r4, pc}\n"
  ".ltorg\n"
  // rc_bench_call(fn, misalign): calls fn through realign_call with the stack aligned or misaligned by 4 (cost
  // measurement at start, gl.c)
  ".global rc_bench_call\n .type rc_bench_call, %function\n rc_bench_call:\n"
  "  push {r4, lr}\n  mov r4, sp\n  tst r1, #1\n  subne sp, sp, #4\n  mov r12, r0\n  bl realign_call\n  mov sp, r4\n  pop {r4, pc}\n"
  ".thumb\n");
void realign_call(void);
volatile uint32_t g_rc_calls, g_rc_mis, g_rc_game, g_rc_nocopy;   // incremented by realign_call / realign_nocopy (all threads)
volatile uint32_t g_rc_ring[256];   // destinations of the last 256 calls that needed the 96-byte copy
// names of our functions behind the import thunks (for the report of the copies)
#define MAXIMPN 1024
static struct { uint32_t target; const char *name; } g_impn[MAXIMPN]; static int g_nimpn;
const char *imp_name_of(uint32_t target) {
  for (int i = 0; i < g_nimpn; i++) if ((g_impn[i].target | 1) == (target | 1)) return g_impn[i].name;
  return NULL;
}
uintptr_t g_game_lo, g_game_hi;   // the game's image (realign_call enters game code directly)
void realign_nocopy(void);
// Our functions whose arguments all fit in r0-r3 (no stack arguments, no va_list): realign_nocopy is enough.
static const char *const g_nocopy[] = {
  "_sin", "_cos", "_atan2", "_floor", "_trunc", "_floorf", "_ceilf", "_truncf", "_sinf", "_cosf", "_tanf", "_asinf",
  "_acosf", "_atanf", "_atan2f", "_sqrtf", "_powf", "_expf", "_logf", "_fmodf", "_fabsf", "_roundf", "_lroundf",
  "_lround", "_ceil", "_round", "_sqrt", "_pow", "___divsi3", "___modsi3", "___udivsi3", "___umodsi3", "___udivdi3",
  "___umoddi3", "___fixunsdfdi", "___floatundisf", "___fixunssfdi", "___floatundidf", "_memcmp",
  // build 2e: the most frequent copies in the 2d log (memset, memcpy, the GL calls of every sprite, locks); all take at
  // most four words of arguments (the float GL calls of the game pass them in r0-r3, see SOFTFP in gl.c)
  "_memset", "_memcpy", "_memmove", "_malloc", "_free", "_pthread_mutex_lock", "_pthread_mutex_unlock",
  "_objc_sync_enter", "_objc_sync_exit", "_glVertexPointer", "_glTexCoordPointer", "_glColorPointer", "_glDrawArrays",
  "_glBlendFunc", "_glAlphaFunc", "_glBindTexture", "_glEnable", "_glDisable", "_glEnableClientState",
  "_glDisableClientState", "_glColor4f", "_glTranslatef", "_glMatrixMode", "_glLoadIdentity", "_glTexParameteri",
  "_glTexParameterf", "_glScissor", "_glViewport", "_glClear", "_glClearColor", NULL};
static int nocopy_ok(const char *n) { for (int i = 0; g_nocopy[i]; i++) if (!strcmp(n, g_nocopy[i])) return 1; return 0; }

static void *read_file(const char *path, uint32_t *size) {
  SceUID fd = sceIoOpen(path, SCE_O_RDONLY, 0);
  if (fd < 0) return NULL;
  uint32_t sz = sceIoLseek(fd, 0, SCE_SEEK_END); sceIoLseek(fd, 0, SCE_SEEK_SET);
  void *buf = malloc(sz);
  if (buf && sceIoRead(fd, buf, sz) != (int)sz) { free(buf); buf = NULL; }
  sceIoClose(fd); *size = sz; return buf;
}

int load_game(const char *path, uint32_t *main_addr) {
  uint32_t fsz;
  uint8_t *f = read_file(path, &fsz);
  if (!f) { dslog("[RAM-bound] [error] could not read %s", path); return -1; }
  uint32_t *h = (uint32_t *)f;
  if (memcmp(f, "DSLD", 4) || h[1] != 3) { dslog("[error] invalid game.bin or a different version"); return -2; }
  g_vmbase = h[2]; uint32_t imgsize = h[3]; g_vmsize = h[4];
  uint32_t entry = h[5], ninit = h[6], nreloc = h[7], nimp = h[8], strsz = h[9], nsec = h[10];
  const GameSection *secs = (const GameSection *)(h + 12);
  uint32_t *inits = (uint32_t *)(secs + nsec), *relocs = inits + ninit;
  uint32_t *imps = relocs + nreloc;                   // 4 words per import
  g_strtab = (const char *)(imps + 4 * nimp);
  uint8_t *img = (uint8_t *)g_strtab + strsz;

  // image + trampoline area (16 bytes per import) + dummy data
  uint32_t thunk_off = (g_vmsize + 0xfff) & ~0xfff;
  uint32_t total = (thunk_off + nimp * 16 + 0xfffff) & ~0xfffff;
  SceKernelAllocMemBlockKernelOpt opt;            // kubridge requires a non-null opt (it copies it to the kernel)
  memset(&opt, 0, sizeof(opt)); opt.size = sizeof(opt);
  SceKernelFreeMemorySizeInfo fm = {sizeof(fm)}; sceKernelGetFreeMemorySize(&fm);
  dslog("[RAM-bound] memory before the executable: free %u KiB (user), %u KiB (CDRAM), %u KiB (phycont); heap %u KiB; executable needs %u KiB",
        fm.size_user >> 10, fm.size_cdram >> 10, fm.size_phycont >> 10, (unsigned)(_newlib_heap_size_user >> 10), total >> 10);
  SceUID blk = kuKernelAllocMemBlock("mh_game", 0x0C20D050 /* USER_RX */, total, &opt);
  if (blk < 0) { dslog("[RAM-bound] [error] kuKernelAllocMemBlock=%08x: not enough free memory for the executable (RAM exhaustion)", blk); return -3; }
  sceKernelGetFreeMemorySize(&fm);
  dslog("[RAM-bound] memory after the executable: free %u KiB (user)", fm.size_user >> 10);
  void *base; sceKernelGetMemBlockBase(blk, &base);
  int r = kuKernelMemProtect(base, total, KU_KERNEL_PROT_READ | KU_KERNEL_PROT_WRITE | KU_KERNEL_PROT_EXEC);
  if (r < 0) { dslog("[error] kuKernelMemProtect=%08x", r); return -4; }
  g_base = (uintptr_t)base; g_game_lo = g_base; g_game_hi = g_base + g_vmsize;
  uint32_t slide = g_base - g_vmbase;
  memset(base, 0, g_vmsize);
  memcpy(base, img, imgsize);
  dslog("[RAM-bound] image %u KiB loaded at %p (slide %#x), block %u KiB", g_vmsize >> 10, base, slide, total >> 10);

  for (uint32_t i = 0; i < nreloc; i++) *(uint32_t *)(relocs[i] + slide) += slide;
  dslog("relocations: %u addresses moved (rebuilt list, the executable is not position-independent)", nreloc);

  objc_bridge_init();                               // Apple classes imported by the executable
  uint32_t *thunks = (uint32_t *)(g_base + thunk_off);
  g_thunk_name = calloc(nimp, sizeof(char *));
  g_thunk_hits = calloc(nimp, sizeof(uint32_t));
  uint32_t nfunc = 0, ndata = 0, nok = 0, nweak = 0;
  for (uint32_t i = 0; i < nimp; i++) {
    uint32_t va = imps[4 * i], name_off = imps[4 * i + 2], flags = imps[4 * i + 3];
    int32_t add = (int32_t)imps[4 * i + 1];
    const char *name = g_strtab + name_off;
    uintptr_t target = resolve_import(name, flags & 1);
    if (!target) {
      if (flags & 2) { nweak++; continue; }        // weak def: the executable's own definition is kept
      if (flags & 1) { target = (uintptr_t)dummy_data(name); ndata++; }
      else {
        uint32_t *t = thunks + 4 * i;
        t[0] = 0xe59fc000; t[1] = 0xe59ff000; t[2] = i; t[3] = (uint32_t)missing_entry;
        g_thunk_name[i] = name; target = (uintptr_t)t; nfunc++;
      }
    } else {
      nok++;
      if (!(flags & 1) && strncmp(name, "_objc_msgSend", 13)) {   // one of our functions: go through realign_call
        uint32_t *t = thunks + 4 * i;
        if (g_nimpn < MAXIMPN) { g_impn[g_nimpn].target = target; g_impn[g_nimpn].name = name; g_nimpn++; }
        t[0] = 0xe59fc000; t[1] = 0xe59ff000; t[2] = target; t[3] = (uint32_t)(nocopy_ok(name) ? realign_nocopy : realign_call);
        target = (uintptr_t)t;
      }
    }
    *(uint32_t *)(va + slide) = target + add;
  }
  g_nfunc_missing = nfunc;
  // ---- targeted patches to the game code ----
  { void pad_patch_code(void); pad_patch_code(); }   // physical controls (pad.c)
  kuKernelFlushCaches(base, total);
  dslog("imports: %u resolved, %u unimplemented functions, %u dummy data, %u weak", nok, nfunc, ndata, nweak);
  for (uint32_t i = 0; i < nsec; i++) { g_sections[i] = secs[i]; g_sections[i].addr += slide; }
  g_nsections = nsec;
  objc_load_image();                                 // the game's classes, categories and selectors
  { void mushi_hooks(void); mushi_hooks(); }

  for (uint32_t i = 0; i < ninit; i++) {
    dslog("calling initializer %u at game+%#x", i, inits[i]);
    ((void (*)(int, char **, char **, char **))(inits[i] + slide))(0, NULL, NULL, NULL);
  }
  *main_addr = entry + slide;
  return 0;
}
