/* The D3DX effect framework for the 64-bit host (ID3DXEffect, ID3DXEffectCompiler), on top of host64_d3dx.c.
 *
 * Stage 1, what this file does: it reads the effect source (HLSL with techniques, passes, samplers, annotations and
 * semantics) into a model of parameters, techniques and passes, and answers the whole base-effect interface from that
 * model: descriptions, handles, lookup by name and semantic, annotations, and the Set/Get calls that store values.
 * Begin/BeginPass/EndPass/End and CommitChanges succeed and apply nothing yet.
 *
 * What it does not do yet: compile the shaders of a pass (vs_3_0/ps_3_0 entries, with their literal arguments), set
 * pass render states and shader constants on the device, and read fxc binary effects. The compile step goes through
 * void_fx64_compile (declared in host64.h): the desktop runner has no HLSL compiler, the Android build uses vkd3d.
 *
 * Handles (D3DXHANDLE) are guest addresses of NUL-terminated names, one allocation per object, so a handle also works
 * as a name; a handle the model does not know is read as a name. */
#include "host64.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FX_MAX_PARAMS 512
#define FX_MAX_TECHS 64
#define FX_MAX_PASSES 16
#define FX_MAX_STATES 48
#define FX_MAX_ANN 16

enum { FXC_SCALAR = 0, FXC_VECTOR, FXC_MATRIX_ROWS, FXC_MATRIX_COLUMNS, FXC_OBJECT, FXC_STRUCT };
enum { FXT_VOID = 0, FXT_BOOL, FXT_INT, FXT_FLOAT, FXT_STRING, FXT_TEXTURE, FXT_TEXTURE1D, FXT_TEXTURE2D, FXT_TEXTURE3D,
       FXT_TEXTURECUBE, FXT_SAMPLER, FXT_SAMPLER1D, FXT_SAMPLER2D, FXT_SAMPLER3D, FXT_SAMPLERCUBE };

typedef struct fx_param fx_param;
typedef struct { char name[48]; char text[160]; int is_string; } fx_ann;
struct fx_param {
    char name[64], semantic[48];
    int cls, type, rows, cols, elems;           /* elems 0 = not an array */
    uint32_t bytes;
    float *val;                                 /* rows*cols*max(1,elems) 4-byte values, as the application set them */
    uint64_t handle;                            /* guest name string */
    uint64_t texture;                           /* a texture parameter: what SetTexture stored */
    char sampler_texture[64];                   /* a sampler: the texture parameter it reads */
    int nann; fx_ann ann[FX_MAX_ANN];
    uint64_t *elem_handles;                     /* handles of the array elements, made on first use */
};
typedef struct { char name[48]; char value[200]; } fx_state;
typedef struct {
    char name[48];
    uint64_t handle;
    int nstates; fx_state states[FX_MAX_STATES];
    int nann; fx_ann ann[FX_MAX_ANN];
    char vs_entry[64], ps_entry[64], vs_profile[16], ps_profile[16], vs_args[160], ps_args[160];
} fx_pass;
typedef struct {
    char name[48];
    uint64_t handle;
    int npasses; fx_pass *passes;
    int nann; fx_ann ann[FX_MAX_ANN];
} fx_tech;
typedef struct {
    char *source; size_t source_len;
    int nparams; fx_param *params;
    int ntechs; fx_tech *techs;
    uint64_t creator;
} fx_model;
typedef struct {
    fx_model *m;
    uint64_t device;
    int current;                                /* technique index */
    int in_effect, in_pass;
} fx_effect;

static int fx_ci(const char *a, const char *b) {
    for (; *a && *b; a++, b++) if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) break;
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

/* ------------------------------------------------------------------------------------------------- tokens */
typedef struct { const char *s; size_t n; } fx_tok;
typedef struct { char *text; size_t len, pos; } fx_lex;

static char *fx_strip(const char *src, size_t n, size_t *out_n) {      /* comments and # lines out, string literals kept */
    char *o = (char *)malloc(n + 1);
    size_t j = 0;
    int bol = 1;
    for (size_t i = 0; i < n;) {
        char ch = src[i];
        if (ch == '/' && i + 1 < n && src[i + 1] == '/') { while (i < n && src[i] != '\n') i++; continue; }
        if (ch == '/' && i + 1 < n && src[i + 1] == '*') { i += 2; while (i + 1 < n && !(src[i] == '*' && src[i + 1] == '/')) i++; i += 2; o[j++] = ' '; continue; }
        if (bol && ch == '#') { while (i < n && src[i] != '\n') { if (src[i] == '\\' && i + 1 < n) i++; i++; } continue; }
        if (ch == '"') { o[j++] = src[i++]; while (i < n && src[i] != '"') o[j++] = src[i++]; if (i < n) o[j++] = src[i++]; bol = 0; continue; }
        if (ch == '\n') bol = 1; else if (ch != ' ' && ch != '\t' && ch != '\r') bol = 0;
        o[j++] = src[i++];
    }
    o[j] = 0;
    *out_n = j;
    return o;
}
static void fx_ws(fx_lex *l) { while (l->pos < l->len && isspace((unsigned char)l->text[l->pos])) l->pos++; }
static int fx_ident_ch(char c) { return isalnum((unsigned char)c) || c == '_'; }
/* Next token: identifier/number run, a string literal, or one punctuation char; n == 0 at the end. */
static fx_tok fx_next(fx_lex *l) {
    fx_tok t = { NULL, 0 };
    fx_ws(l);
    if (l->pos >= l->len) return t;
    t.s = l->text + l->pos;
    char c = l->text[l->pos];
    if (fx_ident_ch(c) || c == '.') {
        size_t i = l->pos;
        while (i < l->len && (fx_ident_ch(l->text[i]) || l->text[i] == '.')) i++;
        t.n = i - l->pos; l->pos = i; return t;
    }
    if (c == '"') {
        size_t i = l->pos + 1;
        while (i < l->len && l->text[i] != '"') i++;
        if (i < l->len) i++;
        t.n = i - l->pos; l->pos = i; return t;
    }
    t.n = 1; l->pos++;
    return t;
}
static fx_tok fx_peek(fx_lex *l) { size_t p = l->pos; fx_tok t = fx_next(l); l->pos = p; return t; }
static int fx_is(fx_tok t, const char *s) { size_t n = strlen(s); return t.n == n && !memcmp(t.s, s, n); }
static int fx_ieq(fx_tok t, const char *s) { size_t n = strlen(s); if (t.n != n) return 0; for (size_t i = 0; i < n; i++) if (tolower((unsigned char)t.s[i]) != tolower((unsigned char)s[i])) return 0; return 1; }
static void fx_copy(char *dst, size_t cap, fx_tok t) { size_t n = t.n < cap - 1 ? t.n : cap - 1; memcpy(dst, t.s, n); dst[n] = 0; }

/* The tokens up to a closing `close` at depth 0 (the opener was read), joined with single spaces, into `out`. */
static void fx_collect(fx_lex *l, char open, char close, char *out, size_t cap) {
    int depth = 1;
    size_t j = 0;
    for (;;) {
        fx_tok t = fx_next(l);
        if (!t.n) break;
        if (t.n == 1 && t.s[0] == open) depth++;
        if (t.n == 1 && t.s[0] == close && --depth == 0) break;
        if (out && j + t.n + 2 < cap) { if (j) out[j++] = ' '; memcpy(out + j, t.s, t.n); j += t.n; }
    }
    if (out) out[j] = 0;
}
static void fx_skip_braces(fx_lex *l) {        /* after the '{' */
    int depth = 1;
    while (depth) { fx_tok t = fx_next(l); if (!t.n) return; if (t.s[0] == '{' && t.n == 1) depth++; else if (t.s[0] == '}' && t.n == 1) depth--; }
}

/* `< type name = value; ... >`: after the '<'. */
static int fx_annotations(fx_lex *l, fx_ann *ann) {
    int n = 0;
    for (;;) {
        fx_tok t = fx_next(l);
        if (!t.n || fx_is(t, ">")) break;
        fx_tok name = fx_next(l);                       /* type then name */
        name = fx_next(l);
        char buf[160] = "";
        fx_tok eq = fx_next(l);
        if (fx_is(eq, "=")) {
            size_t j = 0;
            for (;;) { fx_tok v = fx_next(l); if (!v.n || fx_is(v, ";")) break; if (j + v.n + 1 < sizeof buf) { memcpy(buf + j, v.s, v.n); j += v.n; buf[j] = 0; } }
        }
        if (n < FX_MAX_ANN) {
            fx_ann *a = &ann[n++];
            fx_copy(a->name, sizeof a->name, name);
            a->is_string = buf[0] == '"';
            if (a->is_string) { size_t k = strlen(buf); if (k >= 2) { memmove(buf, buf + 1, k - 2); buf[k - 2] = 0; } }
            snprintf(a->text, sizeof a->text, "%s", buf);
        }
    }
    return n;
}

/* ------------------------------------------------------------------------------------------------- types */
static int fx_type_of(fx_tok t, int *cls, int *type, int *rows, int *cols) {
    char s[32]; fx_copy(s, sizeof s, t);
    for (char *p = s; *p; p++) *p = (char)tolower((unsigned char)*p);
    *rows = *cols = 1; *cls = FXC_SCALAR;
    if (!strcmp(s, "texture") || !strcmp(s, "texture2d")) { *cls = FXC_OBJECT; *type = FXT_TEXTURE; return 1; }
    if (!strcmp(s, "texture3d")) { *cls = FXC_OBJECT; *type = FXT_TEXTURE3D; return 1; }
    if (!strcmp(s, "texturecube")) { *cls = FXC_OBJECT; *type = FXT_TEXTURECUBE; return 1; }
    if (!strcmp(s, "sampler") || !strcmp(s, "sampler2d")) { *cls = FXC_OBJECT; *type = FXT_SAMPLER2D; return 1; }
    if (!strcmp(s, "sampler1d")) { *cls = FXC_OBJECT; *type = FXT_SAMPLER1D; return 1; }
    if (!strcmp(s, "sampler3d")) { *cls = FXC_OBJECT; *type = FXT_SAMPLER3D; return 1; }
    if (!strcmp(s, "samplercube")) { *cls = FXC_OBJECT; *type = FXT_SAMPLERCUBE; return 1; }
    if (!strcmp(s, "string")) { *cls = FXC_OBJECT; *type = FXT_STRING; return 1; }
    const char *base = NULL; int bt = 0;
    if (!strncmp(s, "float", 5)) { base = s + 5; bt = FXT_FLOAT; }
    else if (!strncmp(s, "half", 4)) { base = s + 4; bt = FXT_FLOAT; }
    else if (!strncmp(s, "double", 6)) { base = s + 6; bt = FXT_FLOAT; }
    else if (!strncmp(s, "int", 3)) { base = s + 3; bt = FXT_INT; }
    else if (!strncmp(s, "uint", 4)) { base = s + 4; bt = FXT_INT; }
    else if (!strncmp(s, "bool", 4)) { base = s + 4; bt = FXT_BOOL; }
    if (!base) return 0;
    *type = bt;
    if (!*base) return 1;
    if (isdigit((unsigned char)base[0]) && !base[1]) { *cls = FXC_VECTOR; *cols = base[0] - '0'; return *cols >= 1 && *cols <= 4; }
    if (isdigit((unsigned char)base[0]) && base[1] == 'x' && isdigit((unsigned char)base[2]) && !base[3]) {
        *cls = FXC_MATRIX_COLUMNS; *rows = base[0] - '0'; *cols = base[2] - '0';
        return *rows >= 1 && *rows <= 4 && *cols >= 1 && *cols <= 4;
    }
    return 0;
}

/* ------------------------------------------------------------------------------------------------- parse */
static uint64_t fx_name_handle(const char *name) {
    size_t n = strlen(name) + 1;
    uint64_t h = void_heap64_alloc(n, 1);
    char *p = (char *)void_guest64_mapped(h, n);
    if (p) memcpy(p, name, n);
    return h;
}

static fx_param *fx_add_param(fx_model *m, const char *name) {
    if (m->nparams >= FX_MAX_PARAMS) return NULL;
    fx_param *p = &m->params[m->nparams++];
    memset(p, 0, sizeof *p);
    snprintf(p->name, sizeof p->name, "%s", name);
    p->handle = fx_name_handle(name);
    return p;
}
static void fx_size_param(fx_param *p) {
    uint32_t per = p->cls == FXC_OBJECT ? 0 : (uint32_t)(p->rows * p->cols);
    uint32_t n = per * (uint32_t)(p->elems ? p->elems : 1);
    p->bytes = n * 4;
    if (n) p->val = (float *)calloc(n, 4);
}

static void fx_parse_pass(fx_lex *l, fx_pass *ps) {            /* after the '{' */
    for (;;) {
        fx_tok t = fx_next(l);
        if (!t.n || fx_is(t, "}")) break;
        char name[48]; fx_copy(name, sizeof name, t);
        fx_tok eq = fx_next(l);
        if (!fx_is(eq, "=")) { continue; }
        char value[200] = "";
        size_t j = 0;
        int depth = 0;
        for (;;) {
            fx_tok v = fx_next(l);
            if (!v.n) break;
            if (v.n == 1 && (v.s[0] == '(' || v.s[0] == '{')) depth++;
            if (v.n == 1 && (v.s[0] == ')' || v.s[0] == '}')) depth--;
            if (v.n == 1 && v.s[0] == ';' && depth <= 0) break;
            if (j + v.n + 2 < sizeof value) { if (j) value[j++] = ' '; memcpy(value + j, v.s, v.n); j += v.n; value[j] = 0; }
        }
        if (!fx_ci(name, "VertexShader") || !fx_ci(name, "PixelShader")) {
            int vs = !fx_ci(name, "VertexShader");
            char profile[16] = "", entry[64] = "", args[160] = "";
            if (!strncmp(value, "compile ", 8)) {
                const char *q = value + 8;
                int k = 0; while (*q && *q != ' ' && k < 15) profile[k++] = *q++;
                profile[k] = 0;
                while (*q == ' ') q++;
                k = 0; while (*q && *q != ' ' && *q != '(' && k < 63) entry[k++] = *q++;
                entry[k] = 0;
                while (*q == ' ') q++;
                if (*q == '(') { q++; k = 0; int d = 1; while (*q && k < 159) { if (*q == '(') d++; if (*q == ')' && --d == 0) break; args[k++] = *q++; } args[k] = 0; }
            }
            snprintf(vs ? ps->vs_profile : ps->ps_profile, 16, "%s", profile);
            snprintf(vs ? ps->vs_entry : ps->ps_entry, 64, "%s", entry);
            snprintf(vs ? ps->vs_args : ps->ps_args, 160, "%s", args);
        }
        if (ps->nstates < FX_MAX_STATES) {
            fx_state *s = &ps->states[ps->nstates++];
            snprintf(s->name, sizeof s->name, "%s", name);
            snprintf(s->value, sizeof s->value, "%s", value);
        }
    }
}

static void fx_parse_technique(fx_lex *l, fx_model *m) {
    if (m->ntechs >= FX_MAX_TECHS) return;
    fx_tech *t = &m->techs[m->ntechs++];
    memset(t, 0, sizeof *t);
    fx_tok name = fx_next(l);
    if (!fx_is(name, "{") && !fx_is(name, "<")) fx_copy(t->name, sizeof t->name, name);
    t->handle = fx_name_handle(t->name);
    fx_tok b = fx_is(name, "{") || fx_is(name, "<") ? name : fx_next(l);
    if (fx_is(b, "<")) { t->nann = fx_annotations(l, t->ann); b = fx_next(l); }
    if (!fx_is(b, "{")) return;
    t->passes = (fx_pass *)calloc(FX_MAX_PASSES, sizeof(fx_pass));
    for (;;) {
        fx_tok k = fx_next(l);
        if (!k.n || fx_is(k, "}")) break;
        if (!fx_ieq(k, "pass")) continue;
        if (t->npasses >= FX_MAX_PASSES) { fx_tok x = fx_next(l); while (x.n && !fx_is(x, "{")) x = fx_next(l); fx_skip_braces(l); continue; }
        fx_pass *ps = &t->passes[t->npasses++];
        fx_tok pn = fx_next(l);
        fx_tok pb = pn;
        if (!fx_is(pn, "{") && !fx_is(pn, "<")) { fx_copy(ps->name, sizeof ps->name, pn); pb = fx_next(l); }
        ps->handle = fx_name_handle(ps->name);
        if (fx_is(pb, "<")) { ps->nann = fx_annotations(l, ps->ann); pb = fx_next(l); }
        if (fx_is(pb, "{")) fx_parse_pass(l, ps);
    }
}

static fx_model *fx_parse(const char *src, size_t n) {
    fx_model *m = (fx_model *)calloc(1, sizeof *m);
    m->params = (fx_param *)calloc(FX_MAX_PARAMS, sizeof(fx_param));
    m->techs = (fx_tech *)calloc(FX_MAX_TECHS, sizeof(fx_tech));
    m->source = (char *)malloc(n + 1);
    memcpy(m->source, src, n); m->source[n] = 0; m->source_len = n;
    m->creator = fx_name_handle("D3DX9 effect framework for the 64-bit host");
    fx_lex l; l.text = fx_strip(src, n, &l.len); l.pos = 0;
    for (;;) {
        fx_tok t = fx_next(&l);
        if (!t.n) break;
        if (fx_ieq(t, "technique") || fx_ieq(t, "technique10")) { fx_parse_technique(&l, m); continue; }
        if (fx_is(t, "struct") || fx_is(t, "cbuffer")) {
            fx_tok x = fx_next(&l);
            while (x.n && !fx_is(x, "{")) x = fx_next(&l);
            fx_skip_braces(&l);
            fx_tok s = fx_peek(&l); if (fx_is(s, ";")) fx_next(&l);
            continue;
        }
        if (fx_is(t, ";")) continue;
        /* declaration or function: qualifiers, type, name */
        int is_static = 0, is_const = 0, is_uniform = 0, cls = 0, type = 0, rows = 1, cols = 1, known = 0, user_type = 0;
        fx_tok ty = t;
        for (;;) {
            if (fx_is(ty, "static")) is_static = 1;
            else if (fx_is(ty, "const")) is_const = 1;
            else if (fx_is(ty, "uniform") || fx_is(ty, "extern") || fx_is(ty, "shared") || fx_is(ty, "volatile") ||
                     fx_is(ty, "row_major") || fx_is(ty, "column_major") || fx_is(ty, "inline") || fx_is(ty, "nointerpolation")) is_uniform = 1;
            else break;
            ty = fx_next(&l);
            if (!ty.n) break;
        }
        (void)is_const; (void)is_uniform;
        if (!ty.n) break;
        known = fx_type_of(ty, &cls, &type, &rows, &cols);
        if (!known) user_type = 1;
        fx_tok name = fx_next(&l);
        if (!name.n) break;
        fx_tok nx = fx_peek(&l);
        if (fx_is(nx, "(")) {                                   /* function: parameters, optional semantic, body */
            fx_next(&l);
            fx_collect(&l, '(', ')', NULL, 0);
            fx_tok a = fx_next(&l);
            if (fx_is(a, ":")) { fx_next(&l); a = fx_next(&l); }
            if (fx_is(a, "{")) fx_skip_braces(&l);
            continue;
        }
        char nm[64]; fx_copy(nm, sizeof nm, name);
        int elems = 0;
        char sem[48] = "";
        fx_ann ann[FX_MAX_ANN]; int nann = 0;
        char sampler_tex[64] = "";
        for (;;) {                                              /* array size, semantic, annotations, initializer */
            fx_tok x = fx_next(&l);
            if (!x.n || fx_is(x, ";")) break;
            if (fx_is(x, "[")) { fx_tok c = fx_next(&l); elems = atoi(c.s); fx_next(&l); continue; }
            if (fx_is(x, ":")) { fx_tok s = fx_next(&l); fx_copy(sem, sizeof sem, s); continue; }
            if (fx_is(x, "<")) { nann = fx_annotations(&l, ann); continue; }
            if (fx_is(x, "=")) {
                fx_tok v = fx_peek(&l);
                if (fx_is(v, "{")) { fx_next(&l); fx_skip_braces(&l); }
                else if (fx_ieq(v, "sampler_state") || fx_ieq(v, "sampler") || fx_ieq(v, "samplerstate")) {
                    fx_next(&l);
                    fx_tok b = fx_next(&l);
                    if (fx_is(b, "{")) {                         /* texture = <Name>; ... */
                        int depth = 1;
                        while (depth) {
                            fx_tok s = fx_next(&l);
                            if (!s.n) break;
                            if (fx_is(s, "{")) depth++;
                            else if (fx_is(s, "}")) depth--;
                            else if (fx_ieq(s, "texture")) {
                                fx_tok e = fx_next(&l), o = fx_next(&l);
                                (void)e;
                                if (fx_is(o, "<") || fx_is(o, "(")) { fx_tok nm2 = fx_next(&l); fx_copy(sampler_tex, sizeof sampler_tex, nm2); }
                            }
                        }
                    }
                } else {
                    int d = 0;                                   /* an expression up to its ';' */
                    for (;;) {
                        fx_tok e = fx_next(&l);
                        if (!e.n) break;
                        if (e.n == 1 && (e.s[0] == '(' || e.s[0] == '{')) d++;
                        if (e.n == 1 && (e.s[0] == ')' || e.s[0] == '}')) d--;
                        if (e.n == 1 && e.s[0] == ';' && d <= 0) { l.pos--; break; }
                    }
                }
            }
        }
        if (is_static) continue;                                /* statics are not parameters */
        fx_param *p = fx_add_param(m, nm);
        if (!p) continue;
        p->cls = user_type ? FXC_STRUCT : cls; p->type = user_type ? FXT_VOID : type;
        p->rows = rows; p->cols = cols; p->elems = elems;
        snprintf(p->semantic, sizeof p->semantic, "%s", sem);
        p->nann = nann; memcpy(p->ann, ann, sizeof(fx_ann) * (size_t)nann);
        snprintf(p->sampler_texture, sizeof p->sampler_texture, "%s", sampler_tex);
        fx_size_param(p);
    }
    free(l.text);
    return m;
}

/* ------------------------------------------------------------------------------------------------- handles */
typedef struct { int kind; int a, b, c; } fx_ref;              /* kind: 1 param (a), 2 technique (a), 3 pass (a, b), 4 annotation, 5 element */
enum { FXR_NONE = 0, FXR_PARAM, FXR_TECH, FXR_PASS, FXR_ANN, FXR_ELEM };

static void fx_ann_value(const fx_ann *a, int *type, float *f) { *type = a->is_string ? FXT_STRING : (strchr(a->text, '.') ? FXT_FLOAT : FXT_INT); *f = (float)atof(a->text); }

static const fx_ann *fx_ann_of(fx_effect *e, fx_ref r, int *n) {
    *n = 0;
    if (r.kind == FXR_PARAM) { *n = e->m->params[r.a].nann; return e->m->params[r.a].ann; }
    if (r.kind == FXR_TECH) { *n = e->m->techs[r.a].nann; return e->m->techs[r.a].ann; }
    if (r.kind == FXR_PASS) { *n = e->m->techs[r.a].passes[r.b].nann; return e->m->techs[r.a].passes[r.b].ann; }
    return NULL;
}

/* A handle or a name the game passes to a lookup. FXR_ANN refs carry (owner kind in c's high byte is not needed): an
 * annotation handle is made by GetAnnotation and kept in a small table so it can be told apart. */
typedef struct { uint64_t handle; fx_ref owner; int index; } fx_ann_handle;
static fx_ann_handle g_fx_ann[2048];
static int g_fx_nann;

static fx_ref fx_resolve(fx_effect *e, uint64_t h) {
    fx_ref r = { FXR_NONE, 0, 0, 0 };
    if (!h) return r;
    for (int i = 0; i < g_fx_nann; i++) if (g_fx_ann[i].handle == h) { r.kind = FXR_ANN; r.a = i; return r; }
    for (int i = 0; i < e->m->nparams; i++) {
        fx_param *p = &e->m->params[i];
        if (p->handle == h) { r.kind = FXR_PARAM; r.a = i; return r; }
        if (p->elem_handles) for (int k = 0; k < p->elems; k++) if (p->elem_handles[k] == h) { r.kind = FXR_ELEM; r.a = i; r.b = k; return r; }
    }
    for (int i = 0; i < e->m->ntechs; i++) {
        fx_tech *t = &e->m->techs[i];
        if (t->handle == h) { r.kind = FXR_TECH; r.a = i; return r; }
        for (int k = 0; k < t->npasses; k++) if (t->passes[k].handle == h) { r.kind = FXR_PASS; r.a = i; r.b = k; return r; }
    }
    const char *name = (const char *)void_guest64_mapped(h, 1);               /* not one of ours: a name */
    if (name) {
        for (int i = 0; i < e->m->nparams; i++) if (!strcmp(e->m->params[i].name, name)) { r.kind = FXR_PARAM; r.a = i; return r; }
        for (int i = 0; i < e->m->ntechs; i++) if (!strcmp(e->m->techs[i].name, name)) { r.kind = FXR_TECH; r.a = i; return r; }
    }
    return r;
}

/* ------------------------------------------------------------------------------------------------- the interface */
static fx_effect *fxs(CPU *c) { return (fx_effect *)dx_state(c); }
static uint64_t *fx_out(uint64_t va) { return (uint64_t *)void_guest64_mapped(va, 8); }
static float *fx_storage(fx_effect *e, fx_ref r, uint32_t *bytes, fx_param **pp) {
    if (r.kind == FXR_PARAM) { fx_param *p = &e->m->params[r.a]; *bytes = p->bytes; *pp = p; return p->val; }
    if (r.kind == FXR_ELEM) {
        fx_param *p = &e->m->params[r.a];
        uint32_t per = (uint32_t)(p->rows * p->cols) * 4;
        *bytes = per; *pp = p;
        return p->val ? p->val + (size_t)r.b * (size_t)(p->rows * p->cols) : NULL;
    }
    return NULL;
}

static void fxe_get_desc(CPU *c) {                              /* D3DXEFFECT_DESC {Creator*, Parameters, Techniques, Functions} */
    fx_effect *e = fxs(c);
    uint8_t *o = (uint8_t *)void_guest64_mapped(A1(c), 24);
    if (!e || !o) { c->rax = DX_E_INVALIDARG; return; }
    memset(o, 0, 24);
    *(uint64_t *)o = e->m->creator;
    *(uint32_t *)(o + 8) = (uint32_t)e->m->nparams;
    *(uint32_t *)(o + 12) = (uint32_t)e->m->ntechs;
    c->rax = DX_OK;
}
static void fxe_param_desc(CPU *c) {                            /* D3DXPARAMETER_DESC */
    fx_effect *e = fxs(c);
    uint8_t *o = (uint8_t *)void_guest64_mapped(A2(c), 56);
    fx_ref r = e ? fx_resolve(e, A1(c)) : (fx_ref){0};
    if (!o || (r.kind != FXR_PARAM && r.kind != FXR_ELEM && r.kind != FXR_ANN)) { c->rax = 0x8876086Cu; return; }
    memset(o, 0, 56);
    if (r.kind == FXR_ANN) {
        fx_ann_handle *ah = &g_fx_ann[r.a];
        int n; const fx_ann *list = fx_ann_of(e, ah->owner, &n);
        const fx_ann *a = list && ah->index < n ? &list[ah->index] : NULL;
        if (!a) { c->rax = 0x8876086Cu; return; }
        int type; float f; fx_ann_value(a, &type, &f);
        *(uint64_t *)o = ah->handle + 0;                         /* the name: the handle string is the annotation's name */
        *(uint32_t *)(o + 16) = FXC_SCALAR; *(uint32_t *)(o + 20) = (uint32_t)type;
        *(uint32_t *)(o + 24) = 1; *(uint32_t *)(o + 28) = 1;
        *(uint32_t *)(o + 48) = 4;
        c->rax = DX_OK; return;
    }
    fx_param *p = &e->m->params[r.a];
    *(uint64_t *)o = p->handle;
    *(uint64_t *)(o + 8) = p->semantic[0] ? fx_name_handle(p->semantic) : 0;
    *(uint32_t *)(o + 16) = (uint32_t)p->cls; *(uint32_t *)(o + 20) = (uint32_t)p->type;
    *(uint32_t *)(o + 24) = (uint32_t)p->rows; *(uint32_t *)(o + 28) = (uint32_t)p->cols;
    *(uint32_t *)(o + 32) = r.kind == FXR_ELEM ? 0u : (uint32_t)p->elems;
    *(uint32_t *)(o + 36) = (uint32_t)p->nann;
    *(uint32_t *)(o + 48) = r.kind == FXR_ELEM ? p->bytes / (uint32_t)(p->elems ? p->elems : 1) : p->bytes;
    c->rax = DX_OK;
}
static void fxe_tech_desc(CPU *c) {                             /* D3DXTECHNIQUE_DESC {Name*, Passes, Annotations} */
    fx_effect *e = fxs(c);
    uint8_t *o = (uint8_t *)void_guest64_mapped(A2(c), 16);
    fx_ref r = e ? fx_resolve(e, A1(c)) : (fx_ref){0};
    if (!o || r.kind != FXR_TECH) { c->rax = 0x8876086Cu; return; }
    fx_tech *t = &e->m->techs[r.a];
    *(uint64_t *)o = t->handle;
    *(uint32_t *)(o + 8) = (uint32_t)t->npasses; *(uint32_t *)(o + 12) = (uint32_t)t->nann;
    c->rax = DX_OK;
}
static void fxe_pass_desc(CPU *c) {                             /* D3DXPASS_DESC {Name*, Annotations, pVertexShaderFunction*, pPixelShaderFunction*} */
    fx_effect *e = fxs(c);
    uint8_t *o = (uint8_t *)void_guest64_mapped(A2(c), 32);
    fx_ref r = e ? fx_resolve(e, A1(c)) : (fx_ref){0};
    if (!o || r.kind != FXR_PASS) { c->rax = 0x8876086Cu; return; }
    fx_pass *p = &e->m->techs[r.a].passes[r.b];
    memset(o, 0, 32);
    *(uint64_t *)o = p->handle;
    *(uint32_t *)(o + 8) = (uint32_t)p->nann;
    c->rax = DX_OK;
}
static void fxe_zero_desc(CPU *c) { c->rax = 0x8876086Cu; }     /* GetFunctionDesc: no functions are exposed */

static void fxe_get_parameter(CPU *c) {                         /* parent, index */
    fx_effect *e = fxs(c);
    uint32_t idx = (uint32_t)A2(c);
    fx_ref parent = e ? fx_resolve(e, A1(c)) : (fx_ref){0};
    if (!e) { c->rax = 0; return; }
    if (parent.kind == FXR_NONE) { c->rax = idx < (uint32_t)e->m->nparams ? e->m->params[idx].handle : 0; return; }
    if (parent.kind == FXR_PARAM && e->m->params[parent.a].elems && idx < (uint32_t)e->m->params[parent.a].elems) {
        fx_param *p = &e->m->params[parent.a];
        if (!p->elem_handles) {
            p->elem_handles = (uint64_t *)calloc((size_t)p->elems, 8);
            for (int k = 0; k < p->elems; k++) { char nm[96]; snprintf(nm, sizeof nm, "%s[%d]", p->name, k); p->elem_handles[k] = fx_name_handle(nm); }
        }
        c->rax = p->elem_handles[idx]; return;
    }
    c->rax = 0;
}
static void fxe_get_parameter_by_name(CPU *c) {                 /* parent, name */
    fx_effect *e = fxs(c);
    const char *name = (const char *)void_guest64_mapped(A2(c), 1);
    if (!e || !name) { c->rax = 0; return; }
    for (int i = 0; i < e->m->nparams; i++) if (!strcmp(e->m->params[i].name, name)) { c->rax = e->m->params[i].handle; return; }
    c->rax = 0;
}
static void fxe_get_parameter_by_semantic(CPU *c) {             /* parent, semantic */
    fx_effect *e = fxs(c);
    const char *name = (const char *)void_guest64_mapped(A2(c), 1);
    if (!e || !name) { c->rax = 0; return; }
    for (int i = 0; i < e->m->nparams; i++) if (e->m->params[i].semantic[0] && !fx_ci(e->m->params[i].semantic, name)) { c->rax = e->m->params[i].handle; return; }
    c->rax = 0;
}
static void fxe_get_technique(CPU *c) { fx_effect *e = fxs(c); uint32_t i = (uint32_t)A1(c); c->rax = e && i < (uint32_t)e->m->ntechs ? e->m->techs[i].handle : 0; }
static void fxe_get_technique_by_name(CPU *c) {
    fx_effect *e = fxs(c);
    const char *name = (const char *)void_guest64_mapped(A1(c), 1);
    c->rax = 0;
    if (!e || !name) return;
    for (int i = 0; i < e->m->ntechs; i++) if (!strcmp(e->m->techs[i].name, name)) { c->rax = e->m->techs[i].handle; return; }
}
static void fxe_get_pass(CPU *c) {                              /* technique, index */
    fx_effect *e = fxs(c);
    fx_ref r = e ? fx_resolve(e, A1(c)) : (fx_ref){0};
    uint32_t i = (uint32_t)A2(c);
    c->rax = r.kind == FXR_TECH && i < (uint32_t)e->m->techs[r.a].npasses ? e->m->techs[r.a].passes[i].handle : 0;
}
static void fxe_get_pass_by_name(CPU *c) {
    fx_effect *e = fxs(c);
    fx_ref r = e ? fx_resolve(e, A1(c)) : (fx_ref){0};
    const char *name = (const char *)void_guest64_mapped(A2(c), 1);
    c->rax = 0;
    if (r.kind != FXR_TECH || !name) return;
    fx_tech *t = &e->m->techs[r.a];
    for (int i = 0; i < t->npasses; i++) if (!strcmp(t->passes[i].name, name)) { c->rax = t->passes[i].handle; return; }
}
static void fxe_null_function(CPU *c) { c->rax = 0; }
static void fxe_get_annotation(CPU *c) {                        /* object, index */
    fx_effect *e = fxs(c);
    fx_ref r = e ? fx_resolve(e, A1(c)) : (fx_ref){0};
    int n; const fx_ann *list = e ? fx_ann_of(e, r, &n) : NULL;
    uint32_t i = (uint32_t)A2(c);
    c->rax = 0;
    if (!list || i >= (uint32_t)n || g_fx_nann >= 2048) return;
    g_fx_ann[g_fx_nann].handle = fx_name_handle(list[i].name);
    g_fx_ann[g_fx_nann].owner = r; g_fx_ann[g_fx_nann].index = (int)i;
    c->rax = g_fx_ann[g_fx_nann++].handle;
}
static void fxe_get_annotation_by_name(CPU *c) {
    fx_effect *e = fxs(c);
    fx_ref r = e ? fx_resolve(e, A1(c)) : (fx_ref){0};
    const char *name = (const char *)void_guest64_mapped(A2(c), 1);
    int n; const fx_ann *list = e ? fx_ann_of(e, r, &n) : NULL;
    c->rax = 0;
    if (!list || !name || g_fx_nann >= 2048) return;
    for (int i = 0; i < n; i++) if (!strcmp(list[i].name, name)) {
        g_fx_ann[g_fx_nann].handle = fx_name_handle(list[i].name);
        g_fx_ann[g_fx_nann].owner = r; g_fx_ann[g_fx_nann].index = i;
        c->rax = g_fx_ann[g_fx_nann++].handle;
        return;
    }
}

/* Set/Get of values. The stored layout is the application's: row-major matrices as D3DXMATRIX holds them. */
static float fx_ann_float(CPU *c, fx_effect *e, uint64_t h, int *found) {
    fx_ref r = fx_resolve(e, h);
    *found = 0;
    if (r.kind != FXR_ANN) return 0;
    fx_ann_handle *ah = &g_fx_ann[r.a];
    int n; const fx_ann *list = fx_ann_of(e, ah->owner, &n);
    (void)c;
    if (!list || ah->index >= n) return 0;
    *found = 1;
    return (float)atof(list[ah->index].text);
}
static void fxe_set_value(CPU *c) {                             /* handle, data, bytes */
    fx_effect *e = fxs(c);
    uint32_t bytes; fx_param *p;
    float *dst = e ? fx_storage(e, fx_resolve(e, A1(c)), &bytes, &p) : NULL;
    const void *src = void_guest64_mapped(A2(c), A3(c) ? A3(c) : 1);
    if (!dst || !src) { c->rax = 0x8876086Cu; return; }
    memcpy(dst, src, A3(c) < bytes ? A3(c) : bytes);
    c->rax = DX_OK;
}
static void fxe_get_value(CPU *c) {
    fx_effect *e = fxs(c);
    uint32_t bytes; fx_param *p;
    float *src = e ? fx_storage(e, fx_resolve(e, A1(c)), &bytes, &p) : NULL;
    void *dst = void_guest64_mapped(A2(c), A3(c) ? A3(c) : 1);
    if (!src || !dst) { c->rax = 0x8876086Cu; return; }
    memcpy(dst, src, A3(c) < bytes ? A3(c) : bytes);
    c->rax = DX_OK;
}
static void fx_set_words(CPU *c, const void *src, uint32_t count) {      /* count 4-byte words into the parameter, clamped */
    fx_effect *e = fxs(c);
    uint32_t bytes; fx_param *p;
    float *dst = e ? fx_storage(e, fx_resolve(e, A1(c)), &bytes, &p) : NULL;
    if (!dst || !src) { c->rax = 0x8876086Cu; return; }
    uint32_t n = count * 4 < bytes ? count * 4 : bytes;
    memcpy(dst, src, n);
    c->rax = DX_OK;
}
static void fxe_set_bool(CPU *c) { uint32_t v = (uint32_t)A2(c) ? 1u : 0u; fx_set_words(c, &v, 1); }
static void fxe_set_int(CPU *c) { uint32_t v = (uint32_t)A2(c); fx_set_words(c, &v, 1); }
static void fxe_set_float(CPU *c) { uint32_t v = (uint32_t)c->xmm[2].u64[0]; fx_set_words(c, &v, 1); }
static void fxe_set_words_array(CPU *c) { fx_set_words(c, void_guest64_mapped(A2(c), A3(c) ? A3(c) * 4 : 1), (uint32_t)A3(c)); }
static void fxe_set_vector(CPU *c) {                            /* the vector is 4 floats; a smaller parameter takes its first components */
    fx_effect *e = fxs(c);
    uint32_t bytes; fx_param *p;
    float *dst = e ? fx_storage(e, fx_resolve(e, A1(c)), &bytes, &p) : NULL;
    const float *src = (const float *)void_guest64_mapped(A2(c), 16);
    if (!dst || !src) { c->rax = 0x8876086Cu; return; }
    uint32_t n = (uint32_t)(p->cls == FXC_VECTOR || p->cls == FXC_SCALAR ? p->rows * p->cols : 4);
    if (n > 4) n = 4;
    if (p->type == FXT_FLOAT) memcpy(dst, src, n * 4);
    else for (uint32_t i = 0; i < n; i++) ((int32_t *)dst)[i] = (int32_t)src[i];
    c->rax = DX_OK;
}
static void fxe_set_vector_array(CPU *c) {                      /* handle, D3DXVECTOR4*, count */
    fx_effect *e = fxs(c);
    uint32_t bytes; fx_param *p;
    float *dst = e ? fx_storage(e, fx_resolve(e, A1(c)), &bytes, &p) : NULL;
    uint32_t count = (uint32_t)A3(c);
    const float *src = (const float *)void_guest64_mapped(A2(c), count ? 16ull * count : 1);
    if (!dst || !src) { c->rax = 0x8876086Cu; return; }
    uint32_t w = (uint32_t)(p->rows * p->cols);
    for (uint32_t k = 0; k < count && k < (uint32_t)(p->elems ? p->elems : 1); k++) memcpy(dst + (size_t)k * w, src + (size_t)k * 4, (w < 4 ? w : 4) * 4);
    c->rax = DX_OK;
}
static void fx_set_matrix_one(const float *src, float *dst, const fx_param *p, int transpose) {
    for (int r = 0; r < p->rows; r++) for (int k = 0; k < p->cols; k++) dst[r * p->cols + k] = transpose ? src[k * 4 + r] : src[r * 4 + k];
}
static void fxe_set_matrix(CPU *c, int transpose) {
    fx_effect *e = fxs(c);
    uint32_t bytes; fx_param *p;
    float *dst = e ? fx_storage(e, fx_resolve(e, A1(c)), &bytes, &p) : NULL;
    const float *src = (const float *)void_guest64_mapped(A2(c), 64);
    if (!dst || !src) { c->rax = 0x8876086Cu; return; }
    fx_set_matrix_one(src, dst, p, transpose);
    c->rax = DX_OK;
}
static void fxe_set_matrix_n(CPU *c) { fxe_set_matrix(c, 0); }
static void fxe_set_matrix_t(CPU *c) { fxe_set_matrix(c, 1); }
static void fxe_set_matrix_array(CPU *c, int transpose) {
    fx_effect *e = fxs(c);
    uint32_t bytes; fx_param *p;
    float *dst = e ? fx_storage(e, fx_resolve(e, A1(c)), &bytes, &p) : NULL;
    uint32_t count = (uint32_t)A3(c);
    const float *src = (const float *)void_guest64_mapped(A2(c), count ? 64ull * count : 1);
    if (!dst || !src) { c->rax = 0x8876086Cu; return; }
    for (uint32_t k = 0; k < count && k < (uint32_t)(p->elems ? p->elems : 1); k++) fx_set_matrix_one(src + (size_t)k * 16, dst + (size_t)k * (size_t)(p->rows * p->cols), p, transpose);
    c->rax = DX_OK;
}
static void fxe_set_matrix_array_n(CPU *c) { fxe_set_matrix_array(c, 0); }
static void fxe_set_matrix_array_t(CPU *c) { fxe_set_matrix_array(c, 1); }
static void fxe_set_matrix_ptr_array(CPU *c, int transpose) {   /* handle, D3DXMATRIX** (guest pointers), count */
    fx_effect *e = fxs(c);
    uint32_t bytes; fx_param *p;
    float *dst = e ? fx_storage(e, fx_resolve(e, A1(c)), &bytes, &p) : NULL;
    uint32_t count = (uint32_t)A3(c);
    const uint64_t *ptrs = (const uint64_t *)void_guest64_mapped(A2(c), count ? 8ull * count : 1);
    if (!dst || !ptrs) { c->rax = 0x8876086Cu; return; }
    for (uint32_t k = 0; k < count && k < (uint32_t)(p->elems ? p->elems : 1); k++) {
        const float *src = (const float *)void_guest64_mapped(ptrs[k], 64);
        if (src) fx_set_matrix_one(src, dst + (size_t)k * (size_t)(p->rows * p->cols), p, transpose);
    }
    c->rax = DX_OK;
}
static void fxe_set_matrix_ptr_n(CPU *c) { fxe_set_matrix_ptr_array(c, 0); }
static void fxe_set_matrix_ptr_t(CPU *c) { fxe_set_matrix_ptr_array(c, 1); }

static void fx_get_words(CPU *c, uint32_t count, int as_float_out) {     /* handle, out */
    fx_effect *e = fxs(c);
    uint32_t bytes; fx_param *p;
    float *src = e ? fx_storage(e, fx_resolve(e, A1(c)), &bytes, &p) : NULL;
    void *dst = void_guest64_mapped(A2(c), 4ull * (count ? count : 1));
    (void)as_float_out;
    if (!src || !dst) { c->rax = 0x8876086Cu; return; }
    memcpy(dst, src, 4ull * (count * 4 <= bytes ? count : bytes / 4));
    c->rax = DX_OK;
}
static void fxe_get_one(CPU *c) { fx_get_words(c, 1, 0); }
static void fxe_get_array(CPU *c) { fx_get_words(c, (uint32_t)A3(c), 0); }
static void fxe_get_vector(CPU *c) {
    fx_effect *e = fxs(c);
    uint32_t bytes; fx_param *p;
    float *src = e ? fx_storage(e, fx_resolve(e, A1(c)), &bytes, &p) : NULL;
    float *dst = (float *)void_guest64_mapped(A2(c), 16);
    if (!src || !dst) { c->rax = 0x8876086Cu; return; }
    memset(dst, 0, 16);
    memcpy(dst, src, (bytes < 16 ? bytes : 16));
    c->rax = DX_OK;
}
static void fxe_get_matrix(CPU *c, int transpose) {
    fx_effect *e = fxs(c);
    uint32_t bytes; fx_param *p;
    float *src = e ? fx_storage(e, fx_resolve(e, A1(c)), &bytes, &p) : NULL;
    float *dst = (float *)void_guest64_mapped(A2(c), 64);
    if (!src || !dst) { c->rax = 0x8876086Cu; return; }
    memset(dst, 0, 64);
    for (int r = 0; r < p->rows && r < 4; r++) for (int k = 0; k < p->cols && k < 4; k++) dst[transpose ? k * 4 + r : r * 4 + k] = src[r * p->cols + k];
    c->rax = DX_OK;
}
static void fxe_get_matrix_n(CPU *c) { fxe_get_matrix(c, 0); }
static void fxe_get_matrix_t(CPU *c) { fxe_get_matrix(c, 1); }
static void fxe_set_string(CPU *c) { c->rax = DX_OK; }
static void fxe_get_string(CPU *c) { uint64_t *pv = fx_out(A2(c)); if (pv) *pv = 0; c->rax = 0x8876086Cu; }
static void fxe_set_texture(CPU *c) {                           /* handle, texture */
    fx_effect *e = fxs(c);
    fx_ref r = e ? fx_resolve(e, A1(c)) : (fx_ref){0};
    if (r.kind != FXR_PARAM) { c->rax = 0x8876086Cu; return; }
    e->m->params[r.a].texture = A2(c);
    c->rax = DX_OK;
}
static void fxe_get_texture(CPU *c) {
    fx_effect *e = fxs(c);
    fx_ref r = e ? fx_resolve(e, A1(c)) : (fx_ref){0};
    uint64_t *pv = fx_out(A2(c));
    if (r.kind != FXR_PARAM || !pv) { c->rax = 0x8876086Cu; return; }
    *pv = e->m->params[r.a].texture;
    c->rax = DX_OK;
}
static void fxe_get_shader(CPU *c) { uint64_t *pv = fx_out(A2(c)); if (pv) *pv = 0; c->rax = 0x8876086Cu; }
static void fxe_set_array_range(CPU *c) { c->rax = DX_OK; }

/* ID3DXEffect */
static void fxe_get_pool(CPU *c) { uint64_t *pv = fx_out(A1(c)); if (pv) *pv = 0; c->rax = DX_OK; }
static void fxe_set_technique(CPU *c) {
    fx_effect *e = fxs(c);
    fx_ref r = e ? fx_resolve(e, A1(c)) : (fx_ref){0};
    if (r.kind != FXR_TECH) { c->rax = 0x8876086Cu; return; }
    e->current = r.a;
    c->rax = DX_OK;
}
static void fxe_get_current_technique(CPU *c) { fx_effect *e = fxs(c); c->rax = e && e->m->ntechs ? e->m->techs[e->current].handle : 0; }
static void fxe_validate_technique(CPU *c) { c->rax = DX_OK; }
static void fxe_find_next_valid(CPU *c) {                       /* handle (or NULL), out: the next technique, wrapping */
    fx_effect *e = fxs(c);
    fx_ref r = e ? fx_resolve(e, A1(c)) : (fx_ref){0};
    uint64_t *pv = fx_out(A2(c));
    if (!e || !pv || !e->m->ntechs) { c->rax = 0x8876086Cu; return; }
    int next = r.kind == FXR_TECH ? r.a + 1 : 0;
    if (next >= e->m->ntechs) { *pv = 0; c->rax = 0x8876086Cu; return; }
    *pv = e->m->techs[next].handle;
    c->rax = DX_OK;
}
static void fxe_is_parameter_used(CPU *c) { c->rax = 1; }
static void fxe_begin(CPU *c) {                                 /* passes*, flags */
    fx_effect *e = fxs(c);
    uint32_t *np = (uint32_t *)void_guest64_mapped(A1(c), 4);
    if (!e || !e->m->ntechs) { c->rax = 0x8876086Cu; return; }
    if (np) *np = (uint32_t)e->m->techs[e->current].npasses;
    e->in_effect = 1;
    c->rax = DX_OK;
}
static void fxe_begin_pass(CPU *c) { fx_effect *e = fxs(c); if (e) e->in_pass = 1; c->rax = DX_OK; }
static void fxe_commit(CPU *c) { c->rax = DX_OK; }
static void fxe_end_pass(CPU *c) { fx_effect *e = fxs(c); if (e) e->in_pass = 0; c->rax = DX_OK; }
static void fxe_end(CPU *c) { fx_effect *e = fxs(c); if (e) e->in_effect = 0; c->rax = DX_OK; }
static void fxe_get_device(CPU *c) {
    fx_effect *e = fxs(c);
    uint64_t *pv = fx_out(A1(c));
    if (!e || !pv) { c->rax = DX_E_INVALIDARG; return; }
    *pv = e->device;
    c->rax = DX_OK;
}
static void fxe_ok(CPU *c) { c->rax = DX_OK; }                  /* OnLostDevice, OnResetDevice, SetStateManager */
static void fxe_get_state_manager(CPU *c) { uint64_t *pv = fx_out(A1(c)); if (pv) *pv = 0; c->rax = DX_OK; }
static void fxe_begin_block(CPU *c) { c->rax = DX_OK; }
static void fxe_end_block(CPU *c) { c->rax = 0; }
static void fxe_unhandled(CPU *c) {                             /* a slot the model does not answer yet, named by its sentinel */
    fprintf(stderr, "[fx] unhandled effect method (sentinel %llx)\n", (unsigned long long)void_dispatch64_import_target());
    c->rax = 0x80004001u;                                       /* E_NOTIMPL */
}

#define FX_EFFECT_SLOTS 76
static const void_shim64_fn g_fx_effect_methods[FX_EFFECT_SLOTS] = {
    /* 3 */ fxe_get_desc, fxe_param_desc, fxe_tech_desc, fxe_pass_desc, fxe_zero_desc,
    /* 8 */ fxe_get_parameter, fxe_get_parameter_by_name, fxe_get_parameter_by_semantic, fxe_get_parameter,
    /* 12 */ fxe_get_technique, fxe_get_technique_by_name, fxe_get_pass, fxe_get_pass_by_name, fxe_null_function, fxe_null_function,
    /* 18 */ fxe_get_annotation, fxe_get_annotation_by_name,
    /* 20 */ fxe_set_value, fxe_get_value,
    /* 22 */ fxe_set_bool, fxe_get_one, fxe_set_words_array, fxe_get_array,
    /* 26 */ fxe_set_int, fxe_get_one, fxe_set_words_array, fxe_get_array,
    /* 30 */ fxe_set_float, fxe_get_one, fxe_set_words_array, fxe_get_array,
    /* 34 */ fxe_set_vector, fxe_get_vector, fxe_set_vector_array, fxe_unhandled,
    /* 38 */ fxe_set_matrix_n, fxe_get_matrix_n, fxe_set_matrix_array_n, fxe_unhandled, fxe_set_matrix_ptr_n, fxe_unhandled,
    /* 44 */ fxe_set_matrix_t, fxe_get_matrix_t, fxe_set_matrix_array_t, fxe_unhandled, fxe_set_matrix_ptr_t, fxe_unhandled,
    /* 50 */ fxe_set_string, fxe_get_string, fxe_set_texture, fxe_get_texture, fxe_get_shader, fxe_get_shader, fxe_set_array_range,
    /* 57 */ fxe_get_pool, fxe_set_technique, fxe_get_current_technique, fxe_validate_technique, fxe_find_next_valid, fxe_is_parameter_used,
    /* 63 */ fxe_begin, fxe_begin_pass, fxe_commit, fxe_end_pass, fxe_end, fxe_get_device,
    /* 69 */ fxe_ok, fxe_ok, fxe_ok, fxe_get_state_manager, fxe_begin_block, fxe_end_block, fxe_ok, fxe_ok,
    /* 77 */ fxe_unhandled, fxe_ok,
};
/* 3 + 76 = 79 slots: the last is SetRawValue (78). */

/* ID3DXEffectCompiler: the base-effect calls are the same, then SetLiteral, GetLiteral, CompileEffect, CompileShader. */
#define FX_COMPILER_SLOTS 58
static void fxc_set_literal(CPU *c) { c->rax = DX_OK; }
static void fxc_get_literal(CPU *c) { c->rax = 0x8876086Cu; }
static uint64_t fx_make_effect(fx_model *m, uint64_t device);
#define FX_MAGIC 0x46343648u    /* "H64F" */
/* CompileEffect gives the game an ID3DXBuffer holding the "compiled" effect, which it keeps and later hands to
 * D3DXCreateEffect. The buffer here is a private container: the magic and the source text. */
static void fxc_compile_effect(CPU *c) {                        /* flags, ppEffect (an ID3DXBuffer), ppErrors */
    fx_effect *e = fxs(c);
    uint64_t *pv = fx_out(A2(c));
    uint64_t *pe = fx_out(A3(c));
    if (pe) *pe = 0;
    if (!e || !pv) { c->rax = DX_E_INVALIDARG; return; }
    uint32_t size = (uint32_t)e->m->source_len + 4;
    uint64_t buf = make_buffer(size);
    dx_buffer *b = buf ? (dx_buffer *)((const uint64_t *)void_guest64_mapped(buf, 24))[2] : NULL;
    uint8_t *dst = b ? (uint8_t *)void_guest64_mapped(b->data, size) : NULL;
    if (!dst) { c->rax = DX_E_OUTOFMEMORY; return; }
    uint32_t magic = FX_MAGIC;
    memcpy(dst, &magic, 4);
    memcpy(dst + 4, e->m->source, e->m->source_len);
    *pv = buf;
    c->rax = DX_OK;
}
static void fxc_compile_shader(CPU *c) { c->rax = 0x80004001u; }
static void_shim64_fn g_fx_compiler_methods[FX_COMPILER_SLOTS];

static uint64_t fx_make_effect(fx_model *m, uint64_t device) {
    fx_effect *e = (fx_effect *)calloc(1, sizeof *e);
    if (!e) return 0;
    e->m = m; e->device = device;
    return dx_object("ID3DXEffect", g_fx_effect_methods, FX_EFFECT_SLOTS, e);
}
static uint64_t fx_make_compiler(fx_model *m, uint64_t device) {
    if (!g_fx_compiler_methods[0]) {
        for (int i = 0; i < FX_COMPILER_SLOTS; i++) g_fx_compiler_methods[i] = i < 54 ? g_fx_effect_methods[i] : fxe_unhandled;
        g_fx_compiler_methods[54] = fxc_set_literal; g_fx_compiler_methods[55] = fxc_get_literal;
        g_fx_compiler_methods[56] = fxc_compile_effect; g_fx_compiler_methods[57] = fxc_compile_shader;
    }
    fx_effect *e = (fx_effect *)calloc(1, sizeof *e);
    if (!e) return 0;
    e->m = m; e->device = device;
    return dx_object("ID3DXEffectCompiler", g_fx_compiler_methods, FX_COMPILER_SLOTS, e);
}

/* The source the game hands over, as text (the data is not always NUL-terminated). */
static fx_model *fx_model_from_guest(uint64_t data, uint32_t size) {
    const char *p = (const char *)void_guest64_mapped(data, size ? size : 1);
    if (!p || !size) return NULL;
    if (size >= 4 && *(const uint32_t *)p == FX_MAGIC) { p += 4; size -= 4; }
    else if (size >= 4 && (p[0] == 0x01 && p[1] == 0x09 && p[2] == (char)0xFF && p[3] == (char)0xFE)) {
        fprintf(stderr, "[fx] a compiled effect binary (fx_2_0) is not supported yet\n");
        return NULL;
    }
    fx_model *m = fx_parse(p, size);
    if (getenv("HOST64_TRACE_FX")) {
        fprintf(stderr, "[fx] effect: %d parameters, %d techniques\n", m->nparams, m->ntechs);
        for (int i = 0; i < m->nparams; i++) fprintf(stderr, "[fx]   param %s class %d type %d %dx%d[%d] sem '%s'\n", m->params[i].name, m->params[i].cls, m->params[i].type, m->params[i].rows, m->params[i].cols, m->params[i].elems, m->params[i].semantic);
        for (int i = 0; i < m->ntechs; i++) {
            fprintf(stderr, "[fx]   technique %s, %d passes\n", m->techs[i].name, m->techs[i].npasses);
            for (int k = 0; k < m->techs[i].npasses; k++) fprintf(stderr, "[fx]     pass %s vs %s(%s) ps %s(%s)\n", m->techs[i].passes[k].name, m->techs[i].passes[k].vs_entry, m->techs[i].passes[k].vs_args, m->techs[i].passes[k].ps_entry, m->techs[i].passes[k].ps_args);
        }
    }
    return m;
}

/* D3DXCreateEffect(device, data, size, defines, include, flags, pool, ppEffect, ppErrors) */
static void fx_CreateEffect(CPU *c) {
    uint64_t *pv = fx_out(dx_stack(c, 7)), *pe = fx_out(dx_stack(c, 8));
    if (pe) *pe = 0;
    fx_model *m = fx_model_from_guest(A1(c), (uint32_t)A2(c));
    if (!pv || !m) { c->rax = 0x88760B59u; return; }
    *pv = fx_make_effect(m, A0(c));
    c->rax = *pv ? DX_OK : DX_E_OUTOFMEMORY;
}
/* D3DXCreateEffectCompiler(data, size, defines, include, flags, ppCompiler, ppErrors) */
static void fx_CreateEffectCompiler(CPU *c) {
    uint64_t *pv = fx_out(dx_stack(c, 5)), *pe = fx_out(dx_stack(c, 6));
    if (pe) *pe = 0;
    fx_model *m = fx_model_from_guest(A0(c), (uint32_t)A1(c));
    if (!pv || !m) { c->rax = 0x88760B59u; return; }
    *pv = fx_make_compiler(m, 0);
    c->rax = *pv ? DX_OK : DX_E_OUTOFMEMORY;
}

void void_fx64_register(void) {
    void_shim64_register("d3dx9_39.dll", "D3DXCreateEffect", fx_CreateEffect);
    void_shim64_register("d3dx9_39.dll", "D3DXCreateEffectCompiler", fx_CreateEffectCompiler);
}
