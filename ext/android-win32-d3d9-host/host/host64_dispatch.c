/* Dispatcher of the 64-bit host: guest address -> lifted body, import sentinels -> shims, host return address ->
 * end of a host-initiated guest call. See host64.h for the call model. */
#include "host64.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_TABLES 64
#define MAX_BINDS  64

typedef struct { const void_entry64_t *t; uint32_t n; } table_t;
static table_t g_tables[MAX_TABLES];
static int g_ntables;

typedef struct { const char *dll, *name; void_shim64_fn fn; } shim_t;
static shim_t *g_shims;
static size_t g_nshims, g_shimcap;

typedef struct {
    uint64_t base, stride;
    uint32_t count;
    const void_import64_t *imports;
    void_shim64_fn *fns;                 /* per import: the shim, or NULL */
    uint64_t *fwd;                       /* per import without a shim: a lifted export it forwards to, or 0 */
} bind_t;
static bind_t g_binds[MAX_BINDS];
static int g_nbinds;

static void default_fatal(const char *msg) { fprintf(stderr, "[host64] %s\n", msg); fflush(stderr); abort(); }
static void (*g_fatal)(const char *) = default_fatal;
static void (*g_trace)(const char *, const char *);
void void_host64_set_trace(void (*fn)(const char *dll, const char *name)) { g_trace = fn; }
void void_host64_set_fatal(void (*fn)(const char *msg)) { g_fatal = fn ? fn : default_fatal; }

void void_host64_fatal(const char *msg) { g_fatal(msg); }

static void fatal(const char *fmt, uint64_t a, const char *s1, const char *s2) {
    char buf[512];
    snprintf(buf, sizeof buf, fmt, (unsigned long long)a, s1 ? s1 : "", s2 ? s2 : "");
    g_fatal(buf);
}

/* A direct-mapped cache in front of find_body(): every indirect guest call and every import comes through here,
 * hundreds of thousands of times a second, and a binary search per table costs a fifth of the CPU while the game
 * loads. It remembers misses as well (an import is no lifted body), so a new table empties it. Only the thread
 * holding the guest lock dispatches, so the cache needs no lock of its own. */
#define BODY_CACHE 8192                          /* 128 KB: it has to stay in the CPU caches */
static struct { uint64_t va; void (*fn)(CPU *); } g_body_cache[BODY_CACHE];

int void_dispatch64_add(const void_entry64_t *table, uint32_t count) {
    if (g_ntables >= MAX_TABLES) return -1;
    memset(g_body_cache, 0, sizeof g_body_cache);
    g_tables[g_ntables].t = table;
    g_tables[g_ntables].n = count;
    g_ntables++;
    return 0;
}

void void_shim64_register(const char *dll, const char *name, void_shim64_fn fn) {
    if (g_nshims == g_shimcap) {
        g_shimcap = g_shimcap ? g_shimcap * 2 : 256;
        g_shims = (shim_t *)realloc(g_shims, g_shimcap * sizeof *g_shims);
        if (!g_shims) abort();
    }
    g_shims[g_nshims].dll = dll;
    g_shims[g_nshims].name = name;
    g_shims[g_nshims].fn = fn;
    g_nshims++;
}

static int dll_eq(const char *a, const char *b) {         /* DLL names compare without case */
    for (; *a && *b; a++, b++) {
        char x = *a, y = *b;
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y) return 0;
    }
    return *a == *b;
}

int void_shim64_has_dll(const char *name) {
    for (size_t i = 0; i < g_nshims; i++) if (dll_eq(g_shims[i].dll, name)) return 1;
    return 0;
}

static void_shim64_fn find_shim(const char *dll, const char *name) {
    for (size_t i = 0; i < g_nshims; i++)
        if (dll_eq(g_shims[i].dll, dll) && !strcmp(g_shims[i].name, name)) return g_shims[i].fn;
    return NULL;
}

static uint64_t (*g_resolver)(const char *, const char *);
void void_hle64_set_resolver(uint64_t (*fn)(const char *dll, const char *name)) { g_resolver = fn; }

static void (*find_body(uint64_t target))(CPU *);

int void_hle64_bind(const void_import64_t *imports, uint32_t count, uint64_t base, uint64_t stride) {
    if (g_nbinds >= MAX_BINDS || !stride) return -1;
    bind_t *b = &g_binds[g_nbinds];
    b->fns = (void_shim64_fn *)calloc(count ? count : 1, sizeof *b->fns);
    b->fwd = (uint64_t *)calloc(count ? count : 1, sizeof *b->fwd);
    if (!b->fns || !b->fwd) return -1;
    int missing = 0;
    for (uint32_t i = 0; i < count; i++) {
        b->fns[i] = find_shim(imports[i].dll, imports[i].name);
        if (!b->fns[i] && g_resolver) b->fwd[i] = g_resolver(imports[i].dll, imports[i].name);
        if (!b->fns[i] && !b->fwd[i]) missing++;
        /* An export with no lifted body is data (a static member, a global): the importer reads through the slot, so
         * the slot holds the real address instead of a call sentinel. */
        if (b->fwd[i] && !find_body(b->fwd[i])) {
            uint64_t page = imports[i].slot & ~0xFFFull;               /* the IAT may sit in a read-only section */
            void_vm64_protect(page, 0x1000, VOID64_PROT_READ | VOID64_PROT_WRITE);
            uint64_t *slot = (uint64_t *)void_guest64_mapped(imports[i].slot, 8);
            if (slot) *slot = b->fwd[i];
            void_vm64_protect(page, 0x1000, VOID64_PROT_READ);
            b->fwd[i] = 0;
        }
    }
    b->base = base; b->stride = stride; b->count = count; b->imports = imports;
    g_nbinds++;
    return missing;
}

#define DYN_BASE  0xE7000000ull
#define DYN_COUNT 4096
static void_import64_t g_dynimp[DYN_COUNT];
static uint32_t g_ndyn;

uint64_t void_hle64_dynamic(const char *dll, const char *name) {
    int k = -1;
    for (int i = 0; i < g_nbinds; i++) if (g_binds[i].base == DYN_BASE) k = i;
    if (k < 0) {
        if (g_nbinds >= MAX_BINDS) return 0;
        k = g_nbinds++;
        g_binds[k].base = DYN_BASE; g_binds[k].stride = 8; g_binds[k].count = DYN_COUNT;
        g_binds[k].imports = g_dynimp;
        g_binds[k].fns = (void_shim64_fn *)calloc(DYN_COUNT, sizeof(void_shim64_fn));
        g_binds[k].fwd = (uint64_t *)calloc(DYN_COUNT, sizeof(uint64_t));
        if (!g_binds[k].fns || !g_binds[k].fwd) return 0;
    }
    for (uint32_t i = 0; i < g_ndyn; i++)
        if (dll_eq(g_dynimp[i].dll, dll) && !strcmp(g_dynimp[i].name, name)) return DYN_BASE + 8ull * i;
    if (g_ndyn == DYN_COUNT) return 0;
    uint32_t i = g_ndyn++;
    char *d = (char *)malloc(strlen(dll) + 1), *n = (char *)malloc(strlen(name) + 1);
    if (!d || !n) return 0;
    strcpy(d, dll); strcpy(n, name);
    g_dynimp[i].dll = d; g_dynimp[i].name = n;
    g_binds[k].fns[i] = find_shim(dll, name);
    if (!g_binds[k].fns[i] && g_resolver) g_binds[k].fwd[i] = g_resolver(dll, name);
    return DYN_BASE + 8ull * i;
}

static int hle_lookup(uint64_t target, const bind_t **bp, uint32_t *idx) {
    for (int k = 0; k < g_nbinds; k++) {
        const bind_t *b = &g_binds[k];
        if (target >= b->base && target < b->base + (uint64_t)b->count * b->stride) {
            *bp = b;
            *idx = (uint32_t)((target - b->base) / b->stride);
            return 1;
        }
    }
    return 0;
}

static void (*find_body(uint64_t target))(CPU *) {
    for (int k = 0; k < g_ntables; k++) {
        const void_entry64_t *t = g_tables[k].t;
        uint32_t lo = 0, hi = g_tables[k].n;
        if (!hi || target < t[0].va || target > t[hi - 1].va) continue;
        while (lo < hi) {
            uint32_t m = lo + (hi - lo) / 2;
            if (t[m].va < target) lo = m + 1; else hi = m;
        }
        if (lo < g_tables[k].n && t[lo].va == target) return t[lo].fn;
    }
    return NULL;
}

static void (*find_body_cached(uint64_t target))(CPU *) {
    size_t k = (size_t)((target >> 2) ^ (target >> 17)) & (BODY_CACHE - 1);
    if (g_body_cache[k].va == target) return g_body_cache[k].fn;
    void (*fn)(CPU *) = find_body(target);
    g_body_cache[k].fn = fn; g_body_cache[k].va = target;         /* misses too: imports are no lifted body */
    return fn;
}

/* The last guest call targets, newest last: what a fault report shows to say where the guest was. */
#define HIST 64
static uint64_t g_hist[HIST];
static unsigned g_nhist;
int void_dispatch64_history(uint64_t *out, int max) {
    int n = (int)(g_nhist < HIST ? g_nhist : HIST);
    if (n > max) n = max;
    for (int i = 0; i < n; i++) out[i] = g_hist[(g_nhist - (unsigned)n + (unsigned)i) % HIST];
    return n;
}

static uint64_t g_cur_import;
uint64_t void_dispatch64_import_target(void) { return g_cur_import; }

void dispatch(CPU *c, uint64_t target) {
    g_hist[g_nhist++ % HIST] = target;
    if (void_sched64_multi && ++void_sched64_ticks >= 20000) void_sched64_preempt();   /* let a queued thread run */
    void (*fn)(CPU *) = find_body_cached(target);
    if (fn) { fn(c); return; }
    const bind_t *b;
    uint32_t i;
    if (hle_lookup(target, &b, &i)) {
        if (g_trace) g_trace(b->imports[i].dll, b->imports[i].name);
        if (!b->fns[i] && b->fwd[i]) { dispatch(c, b->fwd[i]); return; }   /* a lifted export: it returns for itself */
        if (!b->fns[i]) {
            fatal("unimplemented import %.0llu%s!%s", 0, b->imports[i].dll, b->imports[i].name);
            return;
        }
        g_cur_import = target;
        b->fns[i](c);
        c->rsp += 8;                                         /* the shim returns for its guest caller: pop the return address */
        return;
    }
    if (target == VOID64_HOST_RETURN) { c->rsp += 8; return; }
    {
        const uint64_t *ra = (const uint64_t *)void_guest64_mapped(c->rsp, 8);
        fprintf(stderr, "[stop] guest rip %llx, return address on the stack %llx\n", (unsigned long long)c->rip, ra ? (unsigned long long)*ra : 0ull);
    }
    fatal("guest control reached 0x%llx, which is neither a lifted function nor an import%.0s%.0s", target, NULL, NULL);
}

void dispatch_jmp(CPU *c, uint64_t target) {
    /* A jump has no return address of its own: the callee returns to this function's caller. An import reached by
     * a jump (an IAT thunk) therefore pops the return address the original call pushed, which dispatch() does. */
    dispatch(c, target);
}

void recomp_todo(uint64_t address, const char *what) {
    fatal("untranslated instruction at 0x%llx: %s%.0s", address, what, NULL);
}

void recomp_eh_enter(uint64_t func) { (void)func; }
void recomp_eh_leave(void) {}

uint64_t void_call_guest64(CPU *c, uint64_t va, const uint64_t *args, int nargs, unsigned float_mask) {
    CPU saved = *c;
    uint64_t sp = c->rsp - 128;                               /* stay clear of the red zone of a frame we interrupt */
    int stack_args = nargs > 4 ? nargs - 4 : 0;
    sp -= 32 + 8 * (uint64_t)stack_args;                      /* shadow space and stack arguments */
    sp &= ~15ull;                                             /* aligned here, so rsp+8 is 16-byte aligned at entry */
    for (int i = 4; i < nargs; i++) memcpy(recomp_guest_base + sp + 32 + 8 * (i - 4), &args[i], 8);
    for (int i = 0; i < nargs && i < 4; i++) {
        uint64_t v = args[i];
        if (float_mask & (1u << i)) { c->xmm[i].u64[0] = v; c->xmm[i].u64[1] = 0; }
        switch (i) {
        case 0: c->rcx = v; break;
        case 1: c->rdx = v; break;
        case 2: c->r8 = v; break;
        default: c->r9 = v; break;
        }
    }
    sp -= 8;
    memcpy(recomp_guest_base + sp, &(uint64_t){VOID64_HOST_RETURN}, 8);
    c->rsp = sp;
    dispatch(c, va);
    uint64_t rax = c->rax;
    *c = saved;
    return rax;
}
