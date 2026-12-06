/* Answers for third-party DLLs the host stands in for rather than runs. Crash reporting (sentry) is switched off:
 * options can be created and set, initialisation reports success-by-failure (no reporter running), nothing is sent.
 * Steam is stood in for: Init succeeds, no restart is needed, callbacks are accepted and never fire. */
#include "host64.h"

static void s_options_new(CPU *c) { c->rax = void_heap64_alloc(64, 1); }     /* an opaque options object */
static void s_noop(CPU *c) { c->rax = 0; }
static void s_init_failed(CPU *c) { c->rax = 1; }                           /* sentry_init: non-zero means it did not start */

/* The game insists on a running client, so Init succeeds and every interface is an object whose methods all return 0
 * (false, no id, empty): the vtable is 256 slots, each the address of one "return 0" import. Saves through Remote
 * Storage then report "no file" until a real implementation arrives. */
#define ST_SLOTS 256
static uint64_t g_st_iface;
static void st_zero(CPU *c) { c->rax = 0; }
static void st_init(CPU *c) { c->rax = 1; }
static uint64_t st_interface(void) {
    if (g_st_iface) return g_st_iface;
    uint64_t stub = void_hle64_dynamic("steam_api64.dll", "__stub_zero");
    uint64_t obj = void_heap64_alloc(8 + 8 * ST_SLOTS, 1);
    if (!stub || !obj) return 0;
    uint64_t *o = (uint64_t *)void_guest64_ptr(obj, 8 + 8 * ST_SLOTS);
    o[0] = obj + 8;
    for (int i = 0; i < ST_SLOTS; i++) o[1 + i] = stub;
    return g_st_iface = obj;
}
static void st_find_interface(CPU *c) { c->rax = st_interface(); }
/* SteamInternal_ContextInit(data): data = { void (*init)(void *ctx); size_t counter; ctx... }; the first call runs
 * init on the context so it fills its interface pointers, and the context is returned. */
static void st_context_init(CPU *c) {
    uint64_t d = c->rcx;
    uint64_t *p = (uint64_t *)void_guest64_mapped(d, 16);
    if (!p) { c->rax = 0; return; }
    if (!p[1] && p[0]) { p[1] = 1; uint64_t a = d + 16; void_call_guest64(c, p[0], &a, 1, 0); }
    c->rax = d + 16;
}

void void_thirdparty64_register(void) {
    static const char *steam_noop[] = { "SteamAPI_RestartAppIfNecessary", "SteamAPI_RegisterCallback",
        "SteamAPI_UnregisterCallback", "SteamAPI_RunCallbacks", "SteamAPI_Shutdown", "SteamAPI_GetHSteamUser" };
    for (unsigned i = 0; i < sizeof steam_noop / sizeof *steam_noop; i++) void_shim64_register("steam_api64.dll", steam_noop[i], s_noop);
    void_shim64_register("steam_api64.dll", "SteamAPI_Init", st_init);
    void_shim64_register("steam_api64.dll", "SteamInternal_FindOrCreateUserInterface", st_find_interface);
    void_shim64_register("steam_api64.dll", "__stub_zero", st_zero);
    void_shim64_register("steam_api64.dll", "SteamInternal_ContextInit", st_context_init);
    void_shim64_register("sentry.dll", "sentry_options_new", s_options_new);
    static const char *noop[] = {
        "sentry_options_set_dsn", "sentry_options_set_release", "sentry_options_set_environment",
        "sentry_options_set_debug", "sentry_options_set_database_path", "sentry_options_set_handler_path",
        "sentry_options_set_auto_session_tracking", "sentry_options_set_require_user_consent",
        "sentry_options_set_before_send", "sentry_options_set_logger", "sentry_options_set_sample_rate",
        "sentry_options_add_attachment", "sentry_options_add_attachmentw", "sentry_options_free",
        "sentry_set_tag", "sentry_set_extra", "sentry_set_user", "sentry_add_breadcrumb", "sentry_close",
        "sentry_shutdown", "sentry_options_set_symbolize_stacktraces",
    };
    for (unsigned i = 0; i < sizeof noop / sizeof *noop; i++) void_shim64_register("sentry.dll", noop[i], s_noop);
    void_shim64_register("sentry.dll", "sentry_init", s_init_failed);
}
