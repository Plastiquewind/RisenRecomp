/* TEB, PEB, guest stacks and per-thread CPU of the 64-bit host. Build with -DRECOMP_TLS=_Thread_local so that
 * recomp_gs_base (gs:) belongs to the calling host thread. */
#include "host64.h"
#include <stdlib.h>
#include <string.h>

RECOMP_TLS uint8_t *recomp_gs_base;
static RECOMP_TLS void_thread64_t *g_current;
static uint64_t g_peb;
static uint32_t g_pid = 0x1000;

static void put64(uint64_t va, uint64_t v) { memcpy(recomp_guest_base + va, &v, 8); }
static void put32(uint64_t va, uint32_t v) { memcpy(recomp_guest_base + va, &v, 4); }

uint64_t void_peb64(void) {
    if (!g_peb) g_peb = void_vm64_alloc(PEB64_SIZE, 0, VOID64_PROT_READ | VOID64_PROT_WRITE);
    return g_peb;
}

void_thread64_t *void_thread64_create(uint64_t stack_size, uint32_t tid) {
    uint64_t peb = void_peb64();
    if (!peb || stack_size < 0x10000) return NULL;
    void_thread64_t *t = (void_thread64_t *)calloc(1, sizeof *t);
    if (!t) return NULL;
#ifdef _MSC_VER
    t->cpu = (CPU *)_aligned_malloc(sizeof(CPU), 64);
#else
    if (posix_memalign((void **)&t->cpu, 64, sizeof(CPU))) t->cpu = NULL;
#endif
    int rw = VOID64_PROT_READ | VOID64_PROT_WRITE;
    t->stack_size = (stack_size + VOID64_PAGE - 1) & ~(VOID64_PAGE - 1);
    t->teb = void_vm64_alloc(TEB64_SIZE, 0, rw);
    t->stack_alloc = void_vm64_alloc(t->stack_size, 0, rw);
    if (!t->cpu || !t->teb || !t->stack_alloc) { void_thread64_destroy(t); return NULL; }
    t->tid = tid;
    t->stack_limit = t->stack_alloc;
    t->stack_base = t->stack_alloc + t->stack_size;

    put64(t->teb + TEB64_STACK_BASE, t->stack_base);
    put64(t->teb + TEB64_STACK_LIMIT, t->stack_limit);
    put64(t->teb + TEB64_SELF, t->teb);
    put64(t->teb + TEB64_PID, g_pid);
    put64(t->teb + TEB64_TID, tid);
    put64(t->teb + TEB64_PEB, peb);
    put64(t->teb + TEB64_DEALLOC_STACK, t->stack_alloc);
    put32(t->teb + TEB64_LAST_ERROR, 0);

    CPU *c = t->cpu;
    memset(c, 0, sizeof *c);
    c->mxcsr = 0x1F80;                          /* all SSE exceptions masked, round to nearest */
    fpu_init(c);
    /* As at a function entry: rsp+8 is 16-byte aligned (the return address sits at rsp), with the caller's 32 bytes
     * of shadow space above it. */
    c->rsp = t->stack_base - 64 - 8;
    return t;
}

void void_thread64_destroy(void_thread64_t *t) {
    if (!t) return;
    if (g_current == t) { g_current = NULL; recomp_gs_base = NULL; }
    if (t->teb) void_vm64_free(t->teb);
    if (t->stack_alloc) void_vm64_free(t->stack_alloc);
#ifdef _MSC_VER
    _aligned_free(t->cpu);
#else
    free(t->cpu);
#endif
    free(t);
}

void void_thread64_enter(void_thread64_t *t) {
    g_current = t;
    recomp_gs_base = recomp_guest_base + t->teb;
}

void_thread64_t *void_thread64_current(void) { return g_current; }
