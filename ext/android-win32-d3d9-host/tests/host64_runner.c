/* Desktop harness for the 64-bit host: maps every lifted module listed in the game's generated/modules64.inc from a
 * folder of images already rebased to their private bases, binds each module's import table to the shims (or to
 * another module's export), and runs the executable's entry point on a guest thread, stopping with a message at the
 * first import or instruction the host cannot answer yet. Not a unit test: the lifted modules are linked in, each
 * built with -Drecomp_dispatch_table=<id>_dispatch_table, -Drecomp_dispatch_count=<id>_dispatch_count and
 * -Drecomp_imports=<id>_imports.
 *
 *   host64_runner <folder of rebased images> ["command line"]     env HOST64_TRACE=1 prints every import called */
#define RECOMP_TLS _Thread_local
#include <windows.h>
#include "../host/host64.h"
#include "../host/host64_mem.c"
#include "../host/host64_pe.c"
#include "../host/host64_dispatch.c"
#include "../host/host64_teb.c"
#include "../host/host64_heap.c"
#include "../host/host64_sched.c"
#include "../host/host64_kernel32.c"
#include "../host/host64_modules.c"
#include "../host/host64_cpuid.c"
#include "../host/host64_io.c"
#include "../host/host64_thirdparty.c"
#include "../host/host64_crt.c"
#include "../host/host64_user32.c"
#include "../host/host64_ole.c"
#include "../host/host64_files.c"
#include "../host/host64_fmod.c"
#include "../host/host64_d3d9.c"
#include "../host/host64_d3dx.c"
#include "../host/host64_fx.c"
#include "d3d9_null64.c"
#include <stdio.h>

#define MODULE64(id, file, base, hle, nimports, exe) \
    extern const void_entry64_t id##_dispatch_table[]; extern const uint32_t id##_dispatch_count; \
    extern const void_import64_t id##_imports[];
#include "modules64.inc"
#undef MODULE64

static const struct { const char *file; uint64_t base, hle; uint32_t nimports; int exe;
                      const void_entry64_t *table; const uint32_t *tcount; const void_import64_t *imports; } mods[] = {
#define MODULE64(id, file, base, hle, nimports, exe) \
    { file, base, hle, nimports, exe, id##_dispatch_table, &id##_dispatch_count, id##_imports },
#include "modules64.inc"
#undef MODULE64
};
#define NMODS (sizeof mods / sizeof *mods)

static int strcmp_ci(const char *x, const char *y) {
    for (; *x && *y; x++, y++) {
        int p = *x >= 'A' && *x <= 'Z' ? *x + 32 : *x, q = *y >= 'A' && *y <= 'Z' ? *y + 32 : *y;
        if (p != q) return p - q;
    }
    return *x - *y;
}

static const void_pe64_t *g_pes;
/* Windows calls DllMain(DLL_THREAD_ATTACH / DLL_THREAD_DETACH) of every loaded DLL on the thread that starts or ends. */
static void on_thread(void_thread64_t *t, int attach) {
    for (size_t i = 0; i < NMODS; i++) {
        if (mods[i].exe || !g_pes[i].entry) continue;
        uint64_t args[3] = { g_pes[i].base, attach ? 2u : 3u, 0 };
        void_call_guest64(t->cpu, g_pes[i].entry, args, 3, 0);
    }
}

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

/* A fault in lifted code: say which guest address was touched and where the guest was, since the host address
 * alone means nothing. */
static LONG CALLBACK on_fault(EXCEPTION_POINTERS *ep) {
    DWORD code = ep->ExceptionRecord->ExceptionCode;
    if (code != EXCEPTION_ACCESS_VIOLATION && code != EXCEPTION_ILLEGAL_INSTRUCTION && code != EXCEPTION_STACK_OVERFLOW &&
        code != EXCEPTION_INT_DIVIDE_BY_ZERO) return EXCEPTION_CONTINUE_SEARCH;
    void_thread64_t *t = void_thread64_current();
    unsigned long long a = ep->ExceptionRecord->NumberParameters > 1 ? ep->ExceptionRecord->ExceptionInformation[1] : 0;
    fprintf(stderr, "[fault] code %08lx %s guest address %llx (host %llx); guest rip %llx rsp %llx after %llu imports\n",
            code, ep->ExceptionRecord->NumberParameters > 1 && ep->ExceptionRecord->ExceptionInformation[0] ? "writing" : "reading",
            a - (unsigned long long)(uintptr_t)recomp_guest_base, a, t ? (unsigned long long)t->cpu->rip : 0ull,
            t ? (unsigned long long)t->cpu->rsp : 0ull, n_imports);
    {
        uint64_t hist[24];
        int n = void_dispatch64_history(hist, 24);
        fprintf(stderr, "[fault] last calls:");
        for (int i = 0; i < n; i++) fprintf(stderr, " %llx", (unsigned long long)hist[i]);
        fprintf(stderr, "\n");
    }
    if (t) {                                                   /* the guest's top stack words: return addresses for a leaf */
        for (int i = 0; i < 6; i++) {
            const uint64_t *w = (const uint64_t *)void_guest64_mapped(t->cpu->rsp + 8ull * i, 8);
            if (w) fprintf(stderr, "[fault]   [rsp+%x] %llx\n", i * 8, (unsigned long long)*w);
        }
    }
    fflush(stderr);
    ExitProcess(3);
    return EXCEPTION_EXECUTE_HANDLER;
}

int main(int argc, char **argv) {
    AddVectoredExceptionHandler(1, on_fault);
    if (argc < 2) { fprintf(stderr, "usage: host64_runner <folder of rebased images> [command line]\n"); return 1; }
    trace = getenv("HOST64_TRACE") != NULL;
    void_host64_set_fatal(on_fatal);
    void_host64_set_trace(on_trace);
    void_process64_set_exit(on_exit_process);

    uint64_t top = 0;
    for (size_t i = 0; i < NMODS; i++) if (mods[i].base > top) top = mods[i].base;
    uint64_t arena = (top + (512ull << 20) + 0xFFFFFFFull) & ~0xFFFFFFFull;
    if (void_guest64_reserve(arena + (2ull << 30))) { fprintf(stderr, "cannot reserve the guest window\n"); return 1; }
    void_vm64_set_arena(arena, arena + (1ull << 30));

    void_sched64_register();
    void_kernel32_64_register();
    void_modules64_register();
    void_io64_register();
    void_thirdparty64_register();
    void_crt64_register();
    void_user32_64_register();
    void_ole64_register();
    void_files64_register();
    void_fmod64_register();
    void_d3d9_64_register();
    void_d3dx64_register(); void_fx64_register();
    void_hle64_set_resolver(void_modules64_resolve);
    {   /* the game as the guest sees it, backed by the install (RISEN_DIR) and a scratch profile (HOST64_DATA) */
        const char *game = getenv("RISEN_DIR"), *data = getenv("HOST64_DATA");
        void_files64_set_roots("C:\\Games\\Risen", game ? game : "C:/Program Files (x86)/Steam/steamapps/common/Risen",
                              "C:\\Users\\player", data ? data : "h64_data");
        void_files64_set_cwd("C:\\Games\\Risen\\bin");
    }

    void_pe64_t pe[NMODS];
    g_pes = pe;
    void_sched64_thread_hook = on_thread;
    uint64_t exe_entry = 0;
    for (size_t i = 0; i < NMODS; i++) {                       /* map everything first: exports must exist to bind */
        char path[512];
        snprintf(path, sizeof path, "%s/%s", argv[1], mods[i].file);
        FILE *f = fopen(path, "rb");
        if (!f) { fprintf(stderr, "cannot open %s\n", path); return 1; }
        fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
        uint8_t *buf = (uint8_t *)malloc((size_t)n);
        if (fread(buf, 1, (size_t)n, f) != (size_t)n) return 1;
        fclose(f);
        const char *err = NULL;
        if (void_pe64_map(buf, (size_t)n, mods[i].base, mods[i].imports, mods[i].nimports, mods[i].hle, 8, &pe[i], &err)) {
            fprintf(stderr, "load of %s failed: %s\n", mods[i].file, err); return 1;
        }
        free(buf);
        { char gp[300]; snprintf(gp, sizeof gp, "C:\\Games\\Risen\\bin\\%s", mods[i].file); void_modules64_add(mods[i].file, gp, &pe[i], mods[i].exe); }
        if (pe[i].tls_rva && void_tls64_add_image(&pe[i])) { fprintf(stderr, "unusable TLS directory in %s\n", mods[i].file); return 1; }
        void_dispatch64_add(mods[i].table, *mods[i].tcount);
        if (mods[i].exe) exe_entry = pe[i].entry;
    }
    for (size_t i = 0; i < NMODS; i++) {
        int missing = void_hle64_bind(mods[i].imports, mods[i].nimports, mods[i].hle, 8);
        fprintf(stderr, "[load] %-16s base=%llx imports=%u (%d unresolved)\n", mods[i].file,
                (unsigned long long)pe[i].base, pe[i].imports_bound, missing);
    }
    if (!exe_entry) { fprintf(stderr, "no executable among the modules\n"); return 1; }

    void_process64_set_command_line(argc > 2 ? argv[2] : "risen.exe");
    void_thread64_t *t = void_thread64_create(8u << 20, 0x100);
    if (!t) { fprintf(stderr, "cannot create the main thread\n"); return 1; }
    void_thread64_enter(t);

    void_tls64_callbacks(t, 1);                                /* TLS callbacks, process attach */

    /* DLL entry points, dependencies first (a DLL's C runtime is initialised by its DllMain, DLL_PROCESS_ATTACH = 1). */
    int state[NMODS] = {0};
    for (size_t round = 0; round < NMODS; round++)
        for (size_t i = 0; i < NMODS; i++) {
            if (state[i]) continue;
            if (mods[i].exe || !pe[i].entry) { state[i] = 2; continue; }
            int ready = 1;
            for (uint32_t k = 0; k < mods[i].nimports && ready; k++)
                for (size_t j = 0; j < NMODS; j++)
                    if (j != i && !state[j] && !mods[j].exe && pe[j].entry && !strcmp_ci(mods[j].file, mods[i].imports[k].dll)) {
                        ready = 0;
                        break;
                    }
            if (!ready) continue;
            state[i] = 1;
            uint64_t args[3] = { pe[i].base, 1, 0 };
            fprintf(stderr, "[init] DllMain(%s)\n", mods[i].file);
            uint64_t ok = void_call_guest64(t->cpu, pe[i].entry, args, 3, 0);
            if (!(uint32_t)ok) { fprintf(stderr, "[stop] DllMain of %s failed\n", mods[i].file); return 2; }
        }
    uint64_t r =void_call_guest64(t->cpu, exe_entry, NULL, 0, 0);
    fprintf(stderr, "[done] entry returned %llu after %llu imports\n", (unsigned long long)r, n_imports);
    return 0;
}
