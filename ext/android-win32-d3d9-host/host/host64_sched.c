/* Guest threads of the 64-bit host.
 *
 * Every guest thread is a host thread, but only the one holding the guest lock runs guest code, so the lifted code,
 * the heap, the handle table and every shim keep working without locks of their own. The lock is a FIFO ticket lock.
 * A thread gives it up when it blocks (waits, Sleep, a contended critical section), when it yields, and every
 * twenty thousand guest calls if another thread is queued for it, so a spin loop that calls anything still lets the
 * others run. Atomic instructions stay atomic because the lock is only given up between instructions.
 *
 * Blocking is "wait until a predicate holds": the waiter drops the guest lock, sleeps on a condition variable of its
 * own kind and takes the lock back to test the predicate. Whatever changes guest-visible synchronisation state calls
 * void_sched64_notify(), which counts a generation and wakes the waiters; a waiter goes back for the guest lock only
 * when the generation moved or its timeout ran out. Handing the guest lock from one running thread to the next wakes
 * only the threads queued for it, so a dozen idle workers do not each take a turn at every hand-over.
 * All guest threads blocked with no timeout in sight is reported as a deadlock.
 *
 * A failed LOCK CMPXCHG in lifted code calls void_sched64_contended() (the lifter's RECOMP_CONTENDED hook): the value
 * it waits for can only change once another guest thread runs, so a spin loop hands the guest lock over.
 *
 * Host primitives: Windows (the desktop harness, which includes <windows.h> first) or POSIX threads. */
#include "host64.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
typedef CRITICAL_SECTION hmutex;
typedef CONDITION_VARIABLE hcond;
static void hm_init(hmutex *m, hcond *c) { InitializeCriticalSection(m); InitializeConditionVariable(c); }
static void hm_lock(hmutex *m) { EnterCriticalSection(m); }
static void hm_unlock(hmutex *m) { LeaveCriticalSection(m); }
static void hc_wait(hcond *c, hmutex *m, uint64_t ms) { SleepConditionVariableCS(c, m, ms > 0xFFFFFFF0ull ? 0xFFFFFFF0u : (DWORD)ms); }
static void hc_broadcast(hcond *c) { WakeAllConditionVariable(c); }
static void hc_init(hcond *c) { InitializeConditionVariable(c); }
static uint64_t now_ms(void) { return GetTickCount64(); }
typedef struct { void (*fn)(void *); void *arg; } hstart;
static DWORD WINAPI host_main(LPVOID p) { hstart s = *(hstart *)p; free(p); s.fn(s.arg); return 0; }
static int h_spawn(void (*fn)(void *), void *arg, uint64_t stack) {
    hstart *s = (hstart *)malloc(sizeof *s);
    if (!s) return -1;
    s->fn = fn; s->arg = arg;
    HANDLE h = CreateThread(NULL, (SIZE_T)stack, host_main, s, 0x00010000 /* STACK_SIZE_PARAM_IS_A_RESERVATION */, NULL);
    if (!h) { free(s); return -1; }
    CloseHandle(h);
    return 0;
}
static void h_exit_thread(void) { ExitThread(0); }
#else
#include <pthread.h>
typedef pthread_mutex_t hmutex;
typedef pthread_cond_t hcond;
static void hm_init(hmutex *m, hcond *c) {
    pthread_mutex_init(m, NULL);
    pthread_condattr_t a; pthread_condattr_init(&a); pthread_condattr_setclock(&a, CLOCK_MONOTONIC);
    pthread_cond_init(c, &a);
}
static void hm_lock(hmutex *m) { pthread_mutex_lock(m); }
static void hm_unlock(hmutex *m) { pthread_mutex_unlock(m); }
static uint64_t now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000 + (uint64_t)t.tv_nsec / 1000000; }
static void hc_wait(hcond *c, hmutex *m, uint64_t ms) {
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    t.tv_sec += (time_t)(ms / 1000); t.tv_nsec += (long)(ms % 1000) * 1000000L;
    if (t.tv_nsec >= 1000000000L) { t.tv_sec++; t.tv_nsec -= 1000000000L; }
    pthread_cond_timedwait(c, m, &t);
}
static void hc_broadcast(hcond *c) { pthread_cond_broadcast(c); }
static void hc_init(hcond *c) {
    pthread_condattr_t a; pthread_condattr_init(&a); pthread_condattr_setclock(&a, CLOCK_MONOTONIC);
    pthread_cond_init(c, &a);
}
typedef struct { void (*fn)(void *); void *arg; } hstart;
static void *host_main(void *p) { hstart s = *(hstart *)p; free(p); s.fn(s.arg); return NULL; }
static int h_spawn(void (*fn)(void *), void *arg, uint64_t stack) {
    hstart *s = (hstart *)malloc(sizeof *s);
    pthread_attr_t a; pthread_t t;
    if (!s) return -1;
    s->fn = fn; s->arg = arg;
    pthread_attr_init(&a); pthread_attr_setstacksize(&a, (size_t)stack); pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&t, &a, host_main, s)) { free(s); return -1; }
    return 0;
}
static void h_exit_thread(void) { pthread_exit(NULL); }
#endif

static hmutex g_m;
static hcond g_cv;                             /* the guest lock changed hands */
static hcond g_wcv;                            /* synchronisation state changed: blocked waiters test their predicates */
static uint64_t g_state;                       /* the generation of that state, under g_m */
static int g_init;
static uint64_t g_next_ticket, g_serving;      /* the guest lock: a FIFO ticket lock, under g_m */
static int g_nthreads = 1;                     /* live guest threads, the main one included */
static int g_nblocked, g_ntimed;               /* threads asleep on g_cv, and how many of those have a timeout */
static uint64_t g_activity;
/* What the blocked threads wait on, counted by key (the address of a lock, an event's object): a change nobody
 * waits for wakes nobody. Changed and read only by the thread holding the guest lock. */
#define WATCH_BUCKETS 256
static uint32_t g_watch[WATCH_BUCKETS], g_watch_all;
static unsigned watch_bucket(uint64_t key) { return (unsigned)((key >> 3) ^ (key >> 11) ^ (key >> 19)) & (WATCH_BUCKETS - 1); }
static void watch(const uint64_t *keys, int n, int d) {
    if (!n) { g_watch_all += (uint32_t)d; return; }
    for (int i = 0; i < n; i++) g_watch[watch_bucket(keys[i])] += (uint32_t)d;
}
int void_sched64_multi;
unsigned void_sched64_ticks;

static void gil_acquire(void) {                /* g_m held */
    uint64_t t = g_next_ticket++;
    while (g_serving != t) hc_wait(&g_cv, &g_m, 1000);
}
static void gil_release(void) { g_serving++; g_activity++; hc_broadcast(&g_cv); }   /* g_m held */

void void_sched64_init(void) {
    if (g_init) return;
    g_init = 1;
    hm_init(&g_m, &g_cv);
    hc_init(&g_wcv);
    g_next_ticket = 1; g_serving = 0;          /* the caller (the main thread) holds ticket 0 */
}

static void state_changed(void) { g_state++; g_activity++; hc_broadcast(&g_wcv); }   /* g_m held */
void void_sched64_notify(void) {
    if (!g_nblocked) return;
    hm_lock(&g_m);
    state_changed();
    hm_unlock(&g_m);
}

void void_sched64_yield(void) {
    if (!g_init) return;
    hm_lock(&g_m);
    if (g_next_ticket - g_serving > 1) { gil_release(); gil_acquire(); }
    hm_unlock(&g_m);
}
/* From a host thread that never holds the guest lock (an audio callback): the waiters' counts cannot be read safely
 * there, so it always wakes them. The caller has already published its change. */
void void_sched64_notify_async(void) {
    if (!g_init) return;
    hm_lock(&g_m);
    state_changed();
    hm_unlock(&g_m);
}
void void_sched64_notify_key(uint64_t key) {
    if (g_watch_all || g_watch[watch_bucket(key)]) void_sched64_notify();
}
void void_sched64_preempt(void) { void_sched64_ticks = 0; void_sched64_yield(); }
void void_sched64_contended(void) {
    if (!void_sched64_multi) return;
    if (*(volatile uint64_t *)&g_next_ticket - *(volatile uint64_t *)&g_serving <= 1) return;   /* nobody queued */
    void_sched64_preempt();
}

int void_sched64_wait(int (*ready)(void *), void *arg, uint64_t timeout_ms) {
    return void_sched64_wait_keys(ready, arg, timeout_ms, NULL, 0);
}
int void_sched64_wait_keys(int (*ready)(void *), void *arg, uint64_t timeout_ms, const uint64_t *keys, int nkeys) {
    if (ready(arg)) return 1;
    if (!g_init) { if (timeout_ms) void_host64_fatal("a wait would block forever (the scheduler is not initialised)"); return 0; }
    int timed = timeout_ms != UINT64_MAX;
    uint64_t deadline = timed ? now_ms() + timeout_ms : 0, idle_since = 0, seen = 0;
    watch(keys, nkeys, 1);
    hm_lock(&g_m);
    for (;;) {
        if (ready(arg)) { hm_unlock(&g_m); watch(keys, nkeys, -1); return 1; }
        if (timed && now_ms() >= deadline) { hm_unlock(&g_m); watch(keys, nkeys, -1); return 0; }
        g_nblocked++; if (timed) g_ntimed++;
        uint64_t gen = g_state;
        gil_release();
        while (g_state == gen) {                                    /* asleep until the state moves or time is up */
            uint64_t chunk = 5000;
            if (timed) {
                uint64_t n = now_ms();
                if (n >= deadline) break;
                if (deadline - n < chunk) chunk = deadline - n;
            }
            hc_wait(&g_wcv, &g_m, chunk);
            if (!timed && g_nblocked == g_nthreads && !g_ntimed) {  /* every thread asleep, none with a timeout */
                if (seen == g_activity) { if (!idle_since) idle_since = now_ms(); }
                else { seen = g_activity; idle_since = 0; }
                if (idle_since && now_ms() - idle_since >= 4000) { hm_unlock(&g_m); void_host64_fatal("deadlock: every guest thread is waiting"); return 0; }
            }
        }
        g_nblocked--; if (timed) g_ntimed--;
        gil_acquire();
    }
}

static int never(void *a) { (void)a; return 0; }
void void_sched64_sleep(uint32_t ms) {
    if (!ms) { void_sched64_yield(); return; }
    void_sched64_wait(never, NULL, ms);
}

/* ---- threads ---- */
struct void_hthread {
    void_thread64_t *t;
    uint64_t start, param;
    volatile int exited, suspended;
    uint32_t exit_code, tid;
    uint64_t handle;
};
static RECOMP_TLS struct void_hthread *g_self;
static uint32_t g_next_tid = 0x1100;
void (*void_sched64_thread_hook)(void_thread64_t *t, int attach);

int void_hthread_exited(const struct void_hthread *h) { return h->exited; }
uint32_t void_hthread_exit_code(const struct void_hthread *h) { return h->exit_code; }

static void thread_finish(struct void_hthread *h, uint32_t code) {   /* the guest lock is held */
    if (void_sched64_thread_hook) void_sched64_thread_hook(h->t, 0);
    void_tls64_callbacks(h->t, 3);
    h->exit_code = code;
    h->exited = 1;
    void_thread64_destroy(h->t);
    h->t = NULL;
    hm_lock(&g_m);
    g_nthreads--;
    if (g_nthreads <= 1) void_sched64_multi = 0;
    state_changed();                           /* wakes the waiters, which test their predicates */
    gil_release();
    hm_unlock(&g_m);
}
static int is_resumed(void *a) { return !((struct void_hthread *)a)->suspended; }

static void thread_main(void *arg) {
    struct void_hthread *h = (struct void_hthread *)arg;
    hm_lock(&g_m); gil_acquire(); hm_unlock(&g_m);
    g_self = h;
    void_thread64_enter(h->t);
    void_sched64_wait(is_resumed, h, UINT64_MAX);
    if (void_sched64_thread_hook) void_sched64_thread_hook(h->t, 1);
    void_tls64_callbacks(h->t, 2);
    uint64_t args[1] = { h->param };
    uint64_t r = void_call_guest64(h->t->cpu, h->start, args, 1, 0);
    thread_finish(h, (uint32_t)r);
}

#undef A0
#undef A1
#undef A2
#undef A3
#define A0(c) ((c)->rcx)
#define A1(c) ((c)->rdx)
#define A2(c) ((c)->r8)
#define A3(c) ((c)->r9)
static uint64_t s_stack(CPU *c, int i) { const uint64_t *w = (const uint64_t *)void_guest64_mapped(c->rsp + 8 + 8ull * (uint64_t)i, 8); return w ? *w : 0; }
static void s_error(uint32_t e) { void_thread64_t *t = void_thread64_current(); if (t) { uint32_t v = e; memcpy(recomp_guest_base + t->teb + TEB64_LAST_ERROR, &v, 4); } }

static void s_CreateThread(CPU *c) {           /* attributes, stack size, start, parameter, flags(4), thread id out(5) */
    uint64_t stack = A1(c) ? A1(c) : (1ull << 20), start = A2(c);
    uint32_t flags = (uint32_t)s_stack(c, 4);
    if (stack < 0x10000) stack = 0x10000;
    struct void_hthread *h = (struct void_hthread *)calloc(1, sizeof *h);
    if (!h || !start) { free(h); s_error(87); c->rax = 0; return; }
    h->tid = g_next_tid; g_next_tid += 4;
    h->t = void_thread64_create(stack, h->tid);
    h->start = start; h->param = A3(c);
    h->suspended = (flags & 4) != 0;           /* CREATE_SUSPENDED */
    if (!h->t) { free(h); s_error(8); c->rax = 0; return; }
    h->handle = void_handle64_new_thread(h);
    if (!h->handle) { void_thread64_destroy(h->t); free(h); c->rax = 0; return; }
    uint32_t *tid = (uint32_t *)void_guest64_mapped(s_stack(c, 5), 4);
    if (tid) *tid = h->tid;
    hm_lock(&g_m); g_nthreads++; void_sched64_multi = 1; hm_unlock(&g_m);
    uint64_t host_stack = stack * 8 > (64ull << 20) ? stack * 8 : (64ull << 20);
    if (h_spawn(thread_main, h, host_stack)) {
        hm_lock(&g_m); g_nthreads--; if (g_nthreads <= 1) void_sched64_multi = 0; hm_unlock(&g_m);
        s_error(8); c->rax = 0; return;
    }
    c->rax = h->handle;
}
static void s_ExitThread(CPU *c) {
    if (!g_self) void_host64_fatal("ExitThread on the main thread");
    thread_finish(g_self, (uint32_t)A0(c));
    h_exit_thread();
}
static void s_ResumeThread(CPU *c) {
    struct void_hthread *h = void_handle64_thread(A0(c));
    if (!h) { s_error(6); c->rax = 0xFFFFFFFFu; return; }
    c->rax = h->suspended ? 1 : 0;
    h->suspended = 0;
    void_sched64_notify();
}
static void s_SuspendThread(CPU *c) {
    struct void_hthread *h = void_handle64_thread(A0(c));
    if (!h) { s_error(6); c->rax = 0xFFFFFFFFu; return; }
    c->rax = 0;                                /* only a thread not yet started can be held, which is all that is asked */
}
static void s_GetExitCodeThread(CPU *c) {
    struct void_hthread *h = void_handle64_thread(A0(c));
    uint32_t *p = (uint32_t *)void_guest64_mapped(A1(c), 4);
    if (!h || !p) { s_error(h ? 87 : 6); c->rax = 0; return; }
    *p = h->exited ? h->exit_code : 259;       /* STILL_ACTIVE */
    c->rax = 1;
}
static void s_GetThreadId(CPU *c) {
    struct void_hthread *h = void_handle64_thread(A0(c));
    c->rax = h ? h->tid : (A0(c) == (uint64_t)-2 && void_thread64_current() ? void_thread64_current()->tid : 0);
}
static void s_Sleep(CPU *c) { void_sched64_sleep((uint32_t)A0(c)); }
static void s_SleepEx(CPU *c) { void_sched64_sleep((uint32_t)A0(c)); c->rax = 0; }
static void s_SwitchToThread(CPU *c) { c->rax = g_next_ticket - g_serving > 1; void_sched64_yield(); }
static void s_One(CPU *c) { c->rax = 1; }
static void s_Zero(CPU *c) { c->rax = 0; }

void void_sched64_register(void) {
    static const struct { const char *name; void_shim64_fn fn; } t[] = {
        {"CreateThread", s_CreateThread}, {"ExitThread", s_ExitThread}, {"ResumeThread", s_ResumeThread},
        {"SuspendThread", s_SuspendThread}, {"GetExitCodeThread", s_GetExitCodeThread}, {"GetThreadId", s_GetThreadId},
        {"Sleep", s_Sleep}, {"SleepEx", s_SleepEx}, {"SwitchToThread", s_SwitchToThread},
        {"SetThreadPriority", s_One}, {"SetThreadAffinityMask", s_One}, {"GetThreadPriority", s_Zero},
        {"SetThreadPriorityBoost", s_One}, {"SetThreadDescription", s_Zero}, {"SetThreadIdealProcessor", s_Zero},
    };
    void_sched64_init();
    for (size_t i = 0; i < sizeof t / sizeof *t; i++) void_shim64_register("kernel32.dll", t[i].name, t[i].fn);
}
