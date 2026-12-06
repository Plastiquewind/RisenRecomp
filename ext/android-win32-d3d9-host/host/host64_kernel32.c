/* First batch of kernel32 for the 64-bit host: last error, TLS, heap, process and thread identity, CRT start-up
 * queries. Shims follow the Win64 convention: arguments in rcx, rdx, r8, r9 then the stack from rsp+0x28 (the return
 * address is still at rsp when a shim runs), result in rax. Windows is the specification: a failing call sets the
 * last error Windows sets. */
#include "host64.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <time.h>
#endif

#define A0(c) ((c)->rcx)
#define A1(c) ((c)->rdx)
#define A2(c) ((c)->r8)
#define A3(c) ((c)->r9)

#undef ERROR_INVALID_PARAMETER
#define ERROR_INVALID_PARAMETER 87
#undef ERROR_NOT_ENOUGH_MEMORY
#define ERROR_NOT_ENOUGH_MEMORY 8
#undef TLS_OUT_OF_INDEXES
#define TLS_OUT_OF_INDEXES 0xFFFFFFFFu
#undef HEAP_ZERO_MEMORY
#define HEAP_ZERO_MEMORY 8
#define PROCESS_HEAP_HANDLE 0x7FFF0001ull

static void *gp(uint64_t va, uint64_t len) { return void_guest64_mapped(va, len); }
static void set_last_error(uint32_t e) { wr_gs32(TEB64_LAST_ERROR, e); }

/* ---- last error, identity ---- */
static void k_GetLastError(CPU *c) { c->rax = rd_gs32(TEB64_LAST_ERROR); }
static void k_SetLastError(CPU *c) { wr_gs32(TEB64_LAST_ERROR, (uint32_t)A0(c)); }
static void k_GetCurrentThreadId(CPU *c) { c->rax = rd_gs32(TEB64_TID); }
static void k_GetCurrentProcessId(CPU *c) { c->rax = rd_gs32(TEB64_PID); }
static void k_GetCurrentProcess(CPU *c) { c->rax = (uint64_t)-1; }
static void k_GetCurrentThread(CPU *c) { c->rax = (uint64_t)-2; }
static void k_IsDebuggerPresent(CPU *c) { c->rax = 0; }
static void k_SetUnhandledExceptionFilter(CPU *c) { c->rax = 0; }
static void k_Identity(CPU *c) { c->rax = A0(c); }                 /* EncodePointer, DecodePointer */

/* ---- TLS: the 64 slots in the TEB, a process-wide allocation bitmap ---- */
static uint64_t g_tls_used;
static void k_TlsAlloc(CPU *c) {
    for (unsigned i = 0; i < 64; i++)
        if (!(g_tls_used & (1ull << i))) { g_tls_used |= 1ull << i; c->rax = i; set_last_error(0); return; }
    set_last_error(ERROR_NOT_ENOUGH_MEMORY);
    c->rax = TLS_OUT_OF_INDEXES;
}
static void k_TlsFree(CPU *c) {
    uint32_t i = (uint32_t)A0(c);
    if (i >= 64 || !(g_tls_used & (1ull << i))) { set_last_error(ERROR_INVALID_PARAMETER); c->rax = 0; return; }
    g_tls_used &= ~(1ull << i);
    /* Windows clears the slot in every thread; this host knows only the calling thread's TEB so far. */
    wr_gs64(TEB64_TLS_SLOTS + 8 * i, 0);
    set_last_error(0);
    c->rax = 1;
}
static void k_TlsGetValue(CPU *c) {
    uint32_t i = (uint32_t)A0(c);
    if (i >= 64) { set_last_error(ERROR_INVALID_PARAMETER); c->rax = 0; return; }
    c->rax = rd_gs64(TEB64_TLS_SLOTS + 8 * i);
    set_last_error(0);                                              /* success even when the value is 0 */
}
static void k_TlsSetValue(CPU *c) {
    uint32_t i = (uint32_t)A0(c);
    if (i >= 64) { set_last_error(ERROR_INVALID_PARAMETER); c->rax = 0; return; }
    wr_gs64(TEB64_TLS_SLOTS + 8 * i, A1(c));
    c->rax = 1;
}

/* ---- heap: one process heap, other heaps are views of it ---- */
static void k_GetProcessHeap(CPU *c) { c->rax = PROCESS_HEAP_HANDLE; }
static void k_HeapCreate(CPU *c) { c->rax = PROCESS_HEAP_HANDLE; }
static void k_HeapDestroy(CPU *c) { c->rax = 1; }
static void k_HeapAlloc(CPU *c) {
    uint64_t p = void_heap64_alloc(A2(c), (A1(c) & HEAP_ZERO_MEMORY) != 0);
    if (!p) set_last_error(ERROR_NOT_ENOUGH_MEMORY);
    c->rax = p;
}
static void k_HeapFree(CPU *c) {
    if (!A2(c)) { c->rax = 1; return; }
    if (void_heap64_free(A2(c))) { set_last_error(ERROR_INVALID_PARAMETER); c->rax = 0; return; }
    c->rax = 1;
}
static void k_HeapSize(CPU *c) {
    uint64_t n = void_heap64_size(A2(c));
    if (!n) set_last_error(ERROR_INVALID_PARAMETER);
    c->rax = n ? n : (uint64_t)-1;
}
static void k_HeapReAlloc(CPU *c) {
    uint64_t p = void_heap64_realloc(A2(c), A3(c), (A1(c) & HEAP_ZERO_MEMORY) != 0);
    if (!p) set_last_error(ERROR_NOT_ENOUGH_MEMORY);
    c->rax = p;
}

/* ---- time ---- */
static uint64_t qpc(void) {
#ifdef _WIN32
    LARGE_INTEGER v; QueryPerformanceCounter(&v); return (uint64_t)v.QuadPart;
#else
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
#endif
}
static uint64_t qpf(void) {
#ifdef _WIN32
    LARGE_INTEGER v; QueryPerformanceFrequency(&v); return (uint64_t)v.QuadPart;
#else
    return 1000000000ull;
#endif
}
static void k_QueryPerformanceCounter(CPU *c) {
    uint64_t *p = (uint64_t *)gp(A0(c), 8);
    if (!p) { set_last_error(ERROR_INVALID_PARAMETER); c->rax = 0; return; }
    *p = qpc();
    c->rax = 1;
}
static void k_QueryPerformanceFrequency(CPU *c) {
    uint64_t *p = (uint64_t *)gp(A0(c), 8);
    if (!p) { set_last_error(ERROR_INVALID_PARAMETER); c->rax = 0; return; }
    *p = qpf();
    c->rax = 1;
}
static void k_GetSystemTimeAsFileTime(CPU *c) {
    uint64_t *p = (uint64_t *)gp(A0(c), 8);
    if (!p) return;
#ifdef _WIN32
    FILETIME ft; GetSystemTimeAsFileTime(&ft); *p = ((uint64_t)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
#else
    struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts);
    *p = 116444736000000000ull + (uint64_t)ts.tv_sec * 10000000ull + (uint64_t)ts.tv_nsec / 100;
#endif
}

/* ---- C runtime start-up queries ---- */
static void k_IsProcessorFeaturePresent(CPU *c) {
    switch ((uint32_t)A0(c)) {
    case 6: case 10: case 13: case 23: c->rax = 1; break;   /* SSE, SSE2, SSE3, __fastfail: what cpuid reports */
    default: c->rax = 0;
    }
}
static void k_InitializeSListHead(CPU *c) { void *p = gp(A0(c), 16); if (p) memset(p, 0, 16); }
static void k_GetStartupInfoW(CPU *c) {
    uint8_t *p = (uint8_t *)gp(A0(c), 104);
    if (!p) return;
    memset(p, 0, 104);
    uint32_t cb = 104;
    memcpy(p, &cb, 4);
}
static void k_GetACP(CPU *c) { c->rax = 1252; }
static void k_GetOEMCP(CPU *c) { c->rax = 437; }

static char *g_cmdline;
static uint64_t g_cmd_a, g_cmd_w;
void void_process64_set_command_line(const char *line) {
    free(g_cmdline);
    {
        const char *l = line ? line : "";
        g_cmdline = (char *)malloc(strlen(l) + 1);
        if (g_cmdline) memcpy(g_cmdline, l, strlen(l) + 1);
    }
    g_cmd_a = g_cmd_w = 0;
}
static void k_GetCommandLineA(CPU *c) {
    if (!g_cmd_a) {
        const char *s = g_cmdline ? g_cmdline : "";
        size_t n = strlen(s) + 1;
        g_cmd_a = void_heap64_alloc(n, 1);
        if (g_cmd_a) memcpy(gp(g_cmd_a, n), s, n);
    }
    c->rax = g_cmd_a;
}
static void k_GetCommandLineW(CPU *c) {
    if (!g_cmd_w) {
        const char *s = g_cmdline ? g_cmdline : "";
        size_t n = strlen(s);
        g_cmd_w = void_heap64_alloc(2 * (n + 1), 1);
        if (g_cmd_w) {
            uint16_t *w = (uint16_t *)gp(g_cmd_w, 2 * (n + 1));
            for (size_t i = 0; i < n; i++) w[i] = (uint8_t)s[i];
        }
    }
    c->rax = g_cmd_w;
}

/* ---- exit ---- */
static void default_exit(uint32_t code) { fflush(NULL); exit((int)code); }
static void (*g_exit)(uint32_t) = default_exit;
void void_process64_set_exit(void (*fn)(uint32_t code)) { g_exit = fn ? fn : default_exit; }
static void k_ExitProcess(CPU *c) { g_exit((uint32_t)A0(c)); }
static void k_TerminateProcess(CPU *c) { g_exit((uint32_t)A1(c)); c->rax = 1; }

static const struct { const char *name; void_shim64_fn fn; } k32[] = {
    {"GetLastError", k_GetLastError}, {"SetLastError", k_SetLastError},
    {"GetCurrentThreadId", k_GetCurrentThreadId}, {"GetCurrentProcessId", k_GetCurrentProcessId},
    {"GetCurrentProcess", k_GetCurrentProcess}, {"GetCurrentThread", k_GetCurrentThread},
    {"IsDebuggerPresent", k_IsDebuggerPresent}, {"SetUnhandledExceptionFilter", k_SetUnhandledExceptionFilter},
    {"EncodePointer", k_Identity}, {"DecodePointer", k_Identity},
    {"TlsAlloc", k_TlsAlloc}, {"TlsFree", k_TlsFree}, {"TlsGetValue", k_TlsGetValue}, {"TlsSetValue", k_TlsSetValue},
    {"GetProcessHeap", k_GetProcessHeap}, {"HeapCreate", k_HeapCreate}, {"HeapDestroy", k_HeapDestroy},
    {"HeapAlloc", k_HeapAlloc}, {"HeapFree", k_HeapFree}, {"HeapSize", k_HeapSize}, {"HeapReAlloc", k_HeapReAlloc},
    {"QueryPerformanceCounter", k_QueryPerformanceCounter}, {"QueryPerformanceFrequency", k_QueryPerformanceFrequency},
    {"GetSystemTimeAsFileTime", k_GetSystemTimeAsFileTime},
    {"IsProcessorFeaturePresent", k_IsProcessorFeaturePresent}, {"InitializeSListHead", k_InitializeSListHead},
    {"GetStartupInfoW", k_GetStartupInfoW}, {"GetACP", k_GetACP}, {"GetOEMCP", k_GetOEMCP},
    {"GetCommandLineA", k_GetCommandLineA}, {"GetCommandLineW", k_GetCommandLineW},
    {"ExitProcess", k_ExitProcess}, {"TerminateProcess", k_TerminateProcess},
};

void void_kernel32_64_register(void) {
    for (size_t i = 0; i < sizeof k32 / sizeof *k32; i++) void_shim64_register("kernel32.dll", k32[i].name, k32[i].fn);
}
