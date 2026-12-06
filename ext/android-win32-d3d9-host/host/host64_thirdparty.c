/* Answers for third-party DLLs the host stands in for rather than runs. Crash reporting (sentry) is switched off:
 * options can be created and set, initialisation reports success-by-failure (no reporter running), nothing is sent. */
#include "host64.h"

static void s_options_new(CPU *c) { c->rax = void_heap64_alloc(64, 1); }     /* an opaque options object */
static void s_noop(CPU *c) { c->rax = 0; }
static void s_init_failed(CPU *c) { c->rax = 1; }                           /* sentry_init: non-zero means it did not start */

void void_thirdparty64_register(void) {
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
