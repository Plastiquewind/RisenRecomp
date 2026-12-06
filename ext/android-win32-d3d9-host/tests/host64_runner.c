/* Desktop harness for the 64-bit host: maps an x86-64 image lifted at its own base, binds the lifter's import table
 * to the shims, and runs the image's entry point on a guest thread, stopping with a message at the first import
 * or instruction the host cannot answer yet. Not a unit test: it needs a lifted module linked in
 * (recomp_dispatch.c, recomp_funcs_*.c, recomp_imports.c) and the original image file.
 *
 *   host64_runner <image> <hex base> ["command line"]      env HOST64_TRACE=1 prints every import called */
#define RECOMP_TLS _Thread_local
#include "../host/host64.h"
#include "recomp_dispatch.h"                 /* the module's generated header (-I generated/<module>) */
#include "../host/host64_mem.c"
#include "../host/host64_pe.c"
#include "../host/host64_dispatch.c"
#include "../host/host64_teb.c"
#include "../host/host64_heap.c"
#include "../host/host64_kernel32.c"
#include "../host/host64_modules.c"
#include "../host/host64_cpuid.c"
#include "../host/host64_io.c"
#include <stdio.h>

static unsigned long long n_imports;
static int trace;
static void on_trace(const char *dll, const char *name) {
    n_imports++;
    if (trace) fprintf(stderr, "[import] %s!%s\n", dll, name);
}
static void on_fatal(const char *msg) {
    fprintf(stderr, "[stop] %s\n[stop] after %llu imports\n", msg, n_imports);
    fflush(stderr);
    exit(2);
}
static void on_exit_process(uint32_t code) {
    fprintf(stderr, "[exit] ExitProcess(%u) after %llu imports\n", code, n_imports);
    exit((int)code);
}

int main(int argc, char **argv) {
    if (argc < 3) { fprintf(stderr, "usage: host64_runner <image> <hex base> [command line]\n"); return 1; }
    trace = getenv("HOST64_TRACE") != NULL;
    FILE *f = fopen(argv[1], "rb");
    if (!f) { fprintf(stderr, "cannot open %s\n", argv[1]); return 1; }
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *buf = (uint8_t *)malloc(n);
    if (fread(buf, 1, n, f) != (size_t)n) return 1;
    fclose(f);
    uint64_t base = strtoull(argv[2], NULL, 16);

    void_host64_set_fatal(on_fatal);
    void_host64_set_trace(on_trace);
    void_process64_set_exit(on_exit_process);
    uint64_t arena = (base + (64ull << 20) + 0xFFFFFFull) & ~0xFFFFFFull;
    if (void_guest64_reserve(arena + (2ull << 30))) { fprintf(stderr, "cannot reserve the guest window\n"); return 1; }
    void_vm64_set_arena(arena, arena + (1ull << 30));

    void_kernel32_64_register();
    void_modules64_register();
    void_io64_register();
    void_hle64_set_resolver(void_modules64_resolve);

    void_pe64_t pe; const char *err = NULL;
    if (void_pe64_map(buf, n, base, (const void_import64_t *)recomp_imports, HLE_COUNT, HLE_BASE, HLE_STRIDE, &pe, &err)) {
        fprintf(stderr, "load failed: %s\n", err); return 1;
    }
    const char *slash = strrchr(argv[1], '\\');
    if (!slash) slash = strrchr(argv[1], '/');
    void_modules64_add(slash ? slash + 1 : argv[1], argv[1], &pe, 1);
    void_dispatch64_add((const void_entry64_t *)recomp_dispatch_table, recomp_dispatch_count);
    int missing = void_hle64_bind((const void_import64_t *)recomp_imports, HLE_COUNT, HLE_BASE, HLE_STRIDE);
    fprintf(stderr, "[load] base=%llx entry=%llx imports=%u (%d without a shim)\n", (unsigned long long)pe.base,
            (unsigned long long)pe.entry, pe.imports_bound, missing);

    void_process64_set_command_line(argc > 3 ? argv[3] : argv[1]);
    void_thread64_t *t = void_thread64_create(8u << 20, 0x100);
    if (!t) { fprintf(stderr, "cannot create the main thread\n"); return 1; }
    void_thread64_enter(t);
    uint64_t r = void_call_guest64(t->cpu, pe.entry, NULL, 0, 0);
    fprintf(stderr, "[done] entry returned %llu after %llu imports\n", (unsigned long long)r, n_imports);
    return 0;
}
