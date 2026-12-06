/* D3DX 9 for the 64-bit host. Objects are guest COM objects made of host shims; D3DX work that needs the device
 * goes to the device through its COM methods (the same path a guest call takes), with guest addresses as arguments.
 *
 * This is the part of D3DX the game has used so far: the font and sprite helpers (which draw nothing yet), buffers,
 * a few math and size functions. Everything else the game imports stops with its name until it is needed. */
#include "host64.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#undef A0
#undef A1
#undef A2
#undef A3
#define A0(c) ((c)->rcx)
#define A1(c) ((c)->rdx)
#define A2(c) ((c)->r8)
#define A3(c) ((c)->r9)

#define DX_OK 0u
#define DX_E_INVALIDARG 0x80070057u
#define DX_E_OUTOFMEMORY 0x8007000Eu

/* Stack argument i (i >= 4) of the shim now running: 0-based, 4 is the fifth. */
static uint64_t dx_stack(CPU *c, int i) {
    const uint64_t *w = (const uint64_t *)void_guest64_mapped(c->rsp + 8 + 8ull * (uint64_t)i, 8);
    return w ? *w : 0;
}
static uint32_t dx_float_bits(uint64_t slot) { return (uint32_t)slot; }
static float dx_float(uint64_t slot) { uint32_t b = (uint32_t)slot; float f; memcpy(&f, &b, 4); return f; }

/* ---- objects: [vtable][refs u32][pad][host state pointer], the vtable shared by every object of a tag ---- */
typedef struct { const char *tag; uint64_t vt; } dx_vtable;
static dx_vtable g_dx_vt[16];
static int g_dx_nvt;

static void dx_ref(CPU *c);
static void dx_unref(CPU *c);
static void dx_qi(CPU *c);

static uint64_t dx_object(const char *tag, const void_shim64_fn *methods, int nmethods, void *state) {
    uint64_t vt = 0;
    for (int i = 0; i < g_dx_nvt; i++) if (!strcmp(g_dx_vt[i].tag, tag)) vt = g_dx_vt[i].vt;
    if (!vt) {
        if (g_dx_nvt >= 16) void_host64_fatal("too many D3DX interfaces");
        vt = void_heap64_alloc(8ull * (uint64_t)(3 + nmethods), 1);
        uint64_t *v = (uint64_t *)void_guest64_mapped(vt, 8ull * (uint64_t)(3 + nmethods));
        if (!vt || !v) void_host64_fatal("cannot allocate a D3DX vtable");
        static const void_shim64_fn base[3] = { dx_qi, dx_ref, dx_unref };
        for (int i = 0; i < 3 + nmethods; i++) {
            char *name = (char *)malloc(64);
            if (!name) abort();
            snprintf(name, 64, "%s.%d", tag, i);
            void_shim64_register("d3dxcom", name, i < 3 ? base[i] : methods[i - 3]);
            v[i] = void_hle64_dynamic("d3dxcom", name);
        }
        g_dx_vt[g_dx_nvt].tag = tag; g_dx_vt[g_dx_nvt].vt = vt; g_dx_nvt++;
    }
    uint64_t obj = void_heap64_alloc(24, 1);
    uint64_t *o = (uint64_t *)void_guest64_mapped(obj, 24);
    if (!obj || !o) void_host64_fatal("cannot allocate a D3DX object");
    o[0] = vt;
    ((uint32_t *)o)[2] = 1;
    o[2] = (uint64_t)(uintptr_t)state;
    return obj;
}
static void *dx_state(CPU *c) {
    const uint64_t *o = (const uint64_t *)void_guest64_mapped(c->rcx, 24);
    return o ? (void *)(uintptr_t)o[2] : NULL;
}
static void dx_qi(CPU *c) {
    uint64_t *pv = (uint64_t *)void_guest64_mapped(A2(c), 8);
    uint32_t *refs = (uint32_t *)void_guest64_mapped(c->rcx + 8, 4);
    if (!pv || !refs) { c->rax = DX_E_INVALIDARG; return; }
    *pv = c->rcx; ++*refs;
    c->rax = DX_OK;
}
static void dx_ref(CPU *c) {
    uint32_t *refs = (uint32_t *)void_guest64_mapped(c->rcx + 8, 4);
    c->rax = refs ? ++*refs : 0;
}
static void (*g_dx_free_state)(void *);
static void dx_unref(CPU *c) {
    uint32_t *refs = (uint32_t *)void_guest64_mapped(c->rcx + 8, 4);
    if (!refs || !*refs) { c->rax = 0; return; }
    c->rax = --*refs;
    if (!*refs) {                                              /* the state is plain heap memory owned by the object */
        void *st = dx_state(c);
        free(st);
        void_heap64_free(c->rcx);
    }
}
static void dx_zero(CPU *c) { c->rax = 0; }
static void dx_invalid(CPU *c) { c->rax = 0x8876086Cu; }       /* D3DERR_INVALIDCALL */

/* ---- ID3DXBuffer: GetBufferPointer, GetBufferSize ---- */
typedef struct { uint64_t data; uint32_t size; } dx_buffer;
static void buf_ptr(CPU *c) { dx_buffer *b = (dx_buffer *)dx_state(c); c->rax = b ? b->data : 0; }
static void buf_size(CPU *c) { dx_buffer *b = (dx_buffer *)dx_state(c); c->rax = b ? b->size : 0; }
static uint64_t make_buffer(uint32_t size) {
    static const void_shim64_fn m[] = { buf_ptr, buf_size };
    dx_buffer *b = (dx_buffer *)calloc(1, sizeof *b);
    if (!b) return 0;
    b->size = size;
    b->data = void_heap64_alloc(size ? size : 1, 1);
    return dx_object("ID3DXBuffer", m, 2, b);
}
static void d_CreateBuffer(CPU *c) {                           /* size, ppBuffer */
    uint64_t *pv = (uint64_t *)void_guest64_mapped(A1(c), 8);
    if (!pv) { c->rax = DX_E_INVALIDARG; return; }
    *pv = make_buffer((uint32_t)A0(c));
    c->rax = *pv ? DX_OK : DX_E_OUTOFMEMORY;
}

/* ---- ID3DXFont: nothing is drawn yet, but the sizes and the calls succeed ---- */
typedef struct { uint64_t device; int32_t height; } dx_font;
static void font_get_device(CPU *c) {
    dx_font *f = (dx_font *)dx_state(c);
    uint64_t *pv = (uint64_t *)void_guest64_mapped(A1(c), 8);
    if (!f || !pv) { c->rax = DX_E_INVALIDARG; return; }
    *pv = f->device;                                           /* the device keeps its reference to itself */
    c->rax = DX_OK;
}
static void font_zero_desc_a(CPU *c) { dx_font *f = (dx_font *)dx_state(c); void *p = void_guest64_mapped(A1(c), 56); if (!p || !f) { c->rax = DX_E_INVALIDARG; return; } memset(p, 0, 56); *(int32_t *)p = f->height; c->rax = DX_OK; }
static void font_zero_desc_w(CPU *c) { dx_font *f = (dx_font *)dx_state(c); void *p = void_guest64_mapped(A1(c), 92); if (!p || !f) { c->rax = DX_E_INVALIDARG; return; } memset(p, 0, 92); *(int32_t *)p = f->height; c->rax = DX_OK; }
static void font_metrics_a(CPU *c) { dx_font *f = (dx_font *)dx_state(c); void *p = void_guest64_mapped(A1(c), 56); if (p && f) { memset(p, 0, 56); *(int32_t *)p = f->height; } c->rax = 1; }
static void font_metrics_w(CPU *c) { dx_font *f = (dx_font *)dx_state(c); void *p = void_guest64_mapped(A1(c), 60); if (p && f) { memset(p, 0, 60); *(int32_t *)p = f->height; } c->rax = 1; }
static void font_get_dc(CPU *c) { c->rax = 0x00040002u; }
static void font_draw(CPU *c) { dx_font *f = (dx_font *)dx_state(c); c->rax = f ? (uint32_t)f->height : 0; }
static uint64_t make_font(uint64_t device, int32_t height) {
    static const void_shim64_fn m[] = {
        font_get_device, font_zero_desc_a, font_zero_desc_w, font_metrics_a, font_metrics_w, font_get_dc, dx_invalid,   /* GetDevice .. GetGlyphData */
        dx_zero, dx_zero, dx_zero, dx_zero,                                                                             /* Preload* x4 */
        font_draw, font_draw, dx_zero, dx_zero };                                                                      /* DrawTextA/W, OnLostDevice, OnResetDevice */
    dx_font *f = (dx_font *)calloc(1, sizeof *f);
    if (!f) return 0;
    f->device = device; f->height = height;
    return dx_object("ID3DXFont", m, (int)(sizeof m / sizeof *m), f);
}
static void d_CreateFont(CPU *c) {                             /* device, height, ..., faceName(10), ppFont(11) */
    uint64_t *pv = (uint64_t *)void_guest64_mapped(dx_stack(c, 11), 8);
    if (!pv) { c->rax = DX_E_INVALIDARG; return; }
    *pv = make_font(A0(c), (int32_t)A1(c));
    c->rax = *pv ? DX_OK : DX_E_OUTOFMEMORY;
}

/* ---- ID3DXSprite ---- */
static void sprite_get_device(CPU *c) {
    uint64_t *pv = (uint64_t *)void_guest64_mapped(A1(c), 8);
    uint64_t *dev = (uint64_t *)dx_state(c);
    if (!pv || !dev) { c->rax = DX_E_INVALIDARG; return; }
    *pv = *dev;
    c->rax = DX_OK;
}
static void sprite_get_transform(CPU *c) {
    float *m = (float *)void_guest64_mapped(A1(c), 64);
    if (!m) { c->rax = DX_E_INVALIDARG; return; }
    memset(m, 0, 64); m[0] = m[5] = m[10] = m[15] = 1.0f;
    c->rax = DX_OK;
}
static void d_CreateSprite(CPU *c) {                           /* device, ppSprite */
    static const void_shim64_fn m[] = {
        sprite_get_device, sprite_get_transform, dx_zero /*SetTransform*/, dx_zero /*SetWorldViewRH*/, dx_zero /*SetWorldViewLH*/,
        dx_zero /*Begin*/, dx_zero /*Draw*/, dx_zero /*Flush*/, dx_zero /*End*/, dx_zero /*OnLostDevice*/, dx_zero /*OnResetDevice*/ };
    uint64_t *pv = (uint64_t *)void_guest64_mapped(A1(c), 8);
    uint64_t *dev = (uint64_t *)malloc(8);
    if (!pv || !dev) { free(dev); c->rax = DX_E_INVALIDARG; return; }
    *dev = A0(c);
    *pv = dx_object("ID3DXSprite", m, (int)(sizeof m / sizeof *m), dev);
    c->rax = *pv ? DX_OK : DX_E_OUTOFMEMORY;
}

/* ---- sizes and math ---- */
static void d_GetFVFVertexSize(CPU *c) {
    uint32_t fvf = (uint32_t)A0(c), size = 0;
    switch (fvf & 0x400E) {
    case 0x002: size = 12; break;
    case 0x004: size = 16; break;
    case 0x006: size = 16; break;
    case 0x008: size = 20; break;
    case 0x00A: size = 24; break;
    case 0x00C: size = 28; break;
    case 0x00E: size = 32; break;
    default: break;
    }
    if (fvf & 0x10) size += 12;                                /* normal */
    if (fvf & 0x20) size += 4;                                 /* point size */
    if (fvf & 0x40) size += 4;                                 /* diffuse */
    if (fvf & 0x80) size += 4;                                 /* specular */
    unsigned n = (fvf >> 8) & 0xF;
    for (unsigned i = 0; i < n; i++) {
        switch ((fvf >> (16 + 2 * i)) & 3) { case 0: size += 8; break; case 1: size += 12; break; case 2: size += 16; break; default: size += 4; break; }
    }
    c->rax = size;
}
static void d_GetShaderSize(CPU *c) {                          /* the bytes of a shader up to and including its end token */
    uint64_t va = A0(c);
    uint32_t off = 4;
    for (;;) {
        const uint32_t *t = (const uint32_t *)void_guest64_mapped(va + off, 4);
        if (!t || off > (16u << 20)) { c->rax = 0; return; }
        uint32_t tok = *t, len = (tok & 0xFFFF) == 0xFFFE ? (tok >> 16) & 0x7FFF : (tok >> 24) & 15;
        if ((tok & 0xFFFF) == 0xFFFF) { c->rax = off + 4; return; }
        off += 4 * (len + 1);
    }
}
static void d_Vec3Normalize(CPU *c) {                          /* out, v: returns out */
    float *o = (float *)void_guest64_mapped(A0(c), 12);
    const float *v = (const float *)void_guest64_mapped(A1(c), 12);
    if (!o || !v) { c->rax = 0; return; }
    float x = v[0], y = v[1], z = v[2], l = sqrtf(x * x + y * y + z * z);
    if (l > 0.0f) { float r = 1.0f / l; o[0] = x * r; o[1] = y * r; o[2] = z * r; } else { o[0] = o[1] = o[2] = 0.0f; }
    c->rax = A0(c);
}
static void d_MatrixOrthoOffCenterLH(CPU *c) {                 /* out, l(xmm1), r(xmm2), b(xmm3), t, zn, zf on the stack */
    float *m = (float *)void_guest64_mapped(A0(c), 64);
    if (!m) { c->rax = 0; return; }
    float l = c->xmm[1].f32[0], r = c->xmm[2].f32[0], b = c->xmm[3].f32[0];
    float t = dx_float(dx_stack(c, 4)), zn = dx_float(dx_stack(c, 5)), zf = dx_float(dx_stack(c, 6));
    memset(m, 0, 64);
    m[0] = 2.0f / (r - l); m[5] = 2.0f / (t - b); m[10] = 1.0f / (zf - zn);
    m[12] = (l + r) / (l - r); m[13] = (t + b) / (b - t); m[14] = zn / (zn - zf); m[15] = 1.0f;
    c->rax = A0(c);
}

/* ---- ID3DXEffectPool: only a token to pass back to D3DXCreateEffect ---- */
static void d_CreateEffectPool(CPU *c) {
    uint64_t *pv = (uint64_t *)void_guest64_mapped(A0(c), 8);
    if (!pv) { c->rax = DX_E_INVALIDARG; return; }
    *pv = dx_object("ID3DXEffectPool", NULL, 0, NULL);
    c->rax = *pv ? DX_OK : DX_E_OUTOFMEMORY;
}

/* D3DXCreateEffect(device, data, size, defines, include, flags, pool, ppEffect, ppErrors): what the game hands over. */
static void d_CreateEffect(CPU *c) {
    uint64_t data = A1(c);
    uint32_t size = (uint32_t)A2(c);
    const uint8_t *p = (const uint8_t *)void_guest64_mapped(data, size ? size : 1);
    char head[161] = {0};
    if (p) for (uint32_t i = 0; i < 160 && i < size; i++) head[i] = p[i] >= 32 && p[i] < 127 ? (char)p[i] : '.';
    fprintf(stderr, "[d3dx] D3DXCreateEffect: %u bytes, flags 0x%llx, first bytes %02x %02x %02x %02x \"%s\"\n", size,
            (unsigned long long)dx_stack(c, 5), p ? p[0] : 0, p && size > 1 ? p[1] : 0, p && size > 2 ? p[2] : 0, p && size > 3 ? p[3] : 0, head);
    void_host64_fatal("D3DXCreateEffect is not implemented yet");
}

void void_d3dx64_register(void) {
    static const struct { const char *name; void_shim64_fn fn; } t[] = {
        {"D3DXCreateBuffer", d_CreateBuffer}, {"D3DXCreateFontA", d_CreateFont}, {"D3DXCreateFontW", d_CreateFont},
        {"D3DXCreateSprite", d_CreateSprite}, {"D3DXGetFVFVertexSize", d_GetFVFVertexSize},
        {"D3DXGetShaderSize", d_GetShaderSize}, {"D3DXVec3Normalize", d_Vec3Normalize},
        {"D3DXMatrixOrthoOffCenterLH", d_MatrixOrthoOffCenterLH}, {"D3DXCreateEffectPool", d_CreateEffectPool},
        {"D3DXCreateEffect", d_CreateEffect},
    };
    (void)dx_float_bits; (void)g_dx_free_state;
    for (size_t i = 0; i < sizeof t / sizeof *t; i++) void_shim64_register("d3dx9_39.dll", t[i].name, t[i].fn);
}
