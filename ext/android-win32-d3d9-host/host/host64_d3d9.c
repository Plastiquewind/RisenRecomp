/* Direct3D 9 for the 64-bit host: the guest's COM objects over the native Direct3D bridge.
 *
 * A guest object is 16 bytes of guest memory, [vtable VA][index into the host object table]. Each vtable slot holds an
 * import sentinel; every slot is served by one shim (com_thunk) that finds the object, gathers the Win64 arguments
 * (this in rcx, then rdx/r8/r9, then the stack) and hands (interface, slot, arguments) to the bridge, which marshals
 * them to the native object (dxvk/bridge64.cpp in android-port-native-libs; a test harness may stand in for it).
 *
 * The bridge calls back for guest memory, guest allocations and wrapping a native object it returns. */
#include "host64.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "guest_slots64.inc"       /* android-port-native-libs: build/dxvk/, made by tools/generate_dxvk_bridge.py */

#undef A0
#undef A1
#undef A2
#undef A3
#define A0(c) ((c)->rcx)

/* The backend (bridge64.cpp on Android). Results are the method's low 32 bits; a float comes back as its bits. */
extern uint64_t void_dxvk64_native_create9(uint32_t sdk);
extern uint64_t void_dxvk64_native_call(unsigned kind, void *native, unsigned slot, const uint64_t *args);
extern uint32_t void_dxvk64_native_addref(void *native);
extern uint32_t void_dxvk64_native_release(void *native);

#define NKINDS ((unsigned)(sizeof dxvk64_interfaces / sizeof *dxvk64_interfaces))
#define KIND_DEVICE 2u
#define KIND_SURFACE 9u            /* IDirect3DSurface9 in guest_slots64.inc */
#define SLOT_SETNPATCH 79u         /* the only method taking a float by value (xmm1), and GetNPatchMode returns one */
#define SLOT_GETNPATCH 80u
#define MAX_ARGS 9                 /* the most any D3D9 method takes after `this` */
#define MAX_OBJECTS 65536u
#define NBUCKETS 1024u

typedef struct d3d_obj {
    void *native;
    unsigned kind;
    uint64_t guest;
    uint32_t index;
    int refs;                      /* guest references; each one owns one native reference */
    struct d3d_obj *next;          /* bucket chain, by (native, kind) */
} d3d_obj;

static d3d_obj *g_objs[MAX_OBJECTS];
static uint32_t g_hint = 1;
static d3d_obj *g_buckets[NBUCKETS];
static uint64_t g_vtable[32];
static int g_registered;

/* Sentinel -> (kind, slot): open addressing over the sentinel addresses. */
#define SLOT_TABLE 2048u
static struct { uint64_t va; unsigned kind, slot; } g_slot_of[SLOT_TABLE];

static unsigned slot_hash(uint64_t va) { return (unsigned)((va >> 3) * 2654435761u) & (SLOT_TABLE - 1); }
static void slot_put(uint64_t va, unsigned kind, unsigned slot) {
    unsigned h = slot_hash(va);
    while (g_slot_of[h].va && g_slot_of[h].va != va) h = (h + 1) & (SLOT_TABLE - 1);
    g_slot_of[h].va = va; g_slot_of[h].kind = kind; g_slot_of[h].slot = slot;
}
static int slot_get(uint64_t va, unsigned *kind, unsigned *slot) {
    unsigned h = slot_hash(va);
    for (unsigned n = 0; n < SLOT_TABLE && g_slot_of[h].va; n++, h = (h + 1) & (SLOT_TABLE - 1))
        if (g_slot_of[h].va == va) { *kind = g_slot_of[h].kind; *slot = g_slot_of[h].slot; return 1; }
    return 0;
}

static unsigned bucket_of(const void *native, unsigned kind) {
    uintptr_t key = (uintptr_t)native >> 4;
    return (unsigned)(key ^ (key >> 11) ^ ((uintptr_t)kind * 0x9E3779B1u)) & (NBUCKETS - 1);
}

static void com_thunk(CPU *c);

static uint64_t vtable_of(unsigned kind) {
    if (g_vtable[kind]) return g_vtable[kind];
    int n = dxvk64_interfaces[kind].count;
    uint64_t vt = void_heap64_alloc(8ull * (uint64_t)n, 1);
    uint64_t *p = (uint64_t *)void_guest64_mapped(vt, 8ull * (uint64_t)n);
    if (!vt || !p) void_host64_fatal("cannot allocate a Direct3D 9 vtable");
    for (int s = 0; s < n; s++) {
        char name[32];
        snprintf(name, sizeof name, "%u.%d", kind, s);
        uint64_t sentinel = void_hle64_dynamic("d3d9com", name);
        if (!sentinel) void_host64_fatal("import sentinel table full (Direct3D 9 vtable)");
        slot_put(sentinel, kind, (unsigned)s);
        p[s] = sentinel;
    }
    g_vtable[kind] = vt;
    return vt;
}

static d3d_obj *find_obj(uint64_t guest) {
    const uint64_t *h = guest ? (const uint64_t *)void_guest64_mapped(guest, 16) : NULL;
    if (!h) return NULL;
    uint64_t index = h[1];
    d3d_obj *o = index && index < MAX_OBJECTS ? g_objs[index] : NULL;
    return o && o->guest == guest ? o : NULL;
}

/* ---- what the bridge calls ---- */
void *void_dxvk64_guest_memory(uint64_t va, uint64_t bytes, int write) {
    (void)write;
    return void_guest64_mapped(va, bytes ? bytes : 1);        /* NULL if any page is not committed: the bridge refuses it */
}
uint64_t void_dxvk64_guest_alloc(uint64_t bytes) { return void_heap64_alloc(bytes ? bytes : 1, 0); }
void void_dxvk64_guest_free(uint64_t va) { if (va) void_heap64_free(va); }
void void_dxvk64_host_log(const char *text) { fprintf(stderr, "[d3d9] %s\n", text); }

/* The method being served and its arguments: what a failed argument unwrap reports. */
static struct { unsigned kind, slot; uint64_t args[4]; } g_d3d_call;

void *void_dxvk64_unwrap_guest(uint64_t guest) {
    if (!guest) return NULL;
    d3d_obj *o = find_obj(guest);
    if (!o) {
        const uint64_t *w = (const uint64_t *)void_guest64_mapped(guest, 16);
        fprintf(stderr, "[d3d9] %s slot %u: argument 0x%llx is not an object (memory %s, words %llx %llx); args %llx %llx %llx %llx\n",
                dxvk64_interfaces[g_d3d_call.kind].name, g_d3d_call.slot, (unsigned long long)guest, w ? "mapped" : "unmapped",
                w ? (unsigned long long)w[0] : 0ull, w ? (unsigned long long)w[1] : 0ull,
                (unsigned long long)g_d3d_call.args[0], (unsigned long long)g_d3d_call.args[1],
                (unsigned long long)g_d3d_call.args[2], (unsigned long long)g_d3d_call.args[3]);
        void_host64_fatal("Direct3D 9 call with an object that is not one");
    }
    return o->native;
}

/* Each incoming native pointer already owns one native reference, which the wrapper keeps for the guest. */
uint64_t void_dxvk64_wrap_native(unsigned kind, void *native) {
    if (!native) return 0;
    if (kind >= NKINDS) void_host64_fatal("Direct3D 9: unknown interface");
    unsigned b = bucket_of(native, kind);
    for (d3d_obj *o = g_buckets[b]; o; o = o->next)
        if (o->native == native && o->kind == kind) { o->refs++; return o->guest; }
    d3d_obj *o = (d3d_obj *)calloc(1, sizeof *o);
    if (!o) void_host64_fatal("Direct3D 9: out of memory");
    uint32_t index = 0;
    for (uint32_t n = 0; n < MAX_OBJECTS; n++) {
        uint32_t i = (g_hint + n) % MAX_OBJECTS;
        if (i && !g_objs[i]) { index = i; break; }
    }
    if (!index) void_host64_fatal("Direct3D 9 object table full");
    g_hint = index + 1;
    uint64_t guest = void_heap64_alloc(16, 1);
    uint64_t *h = (uint64_t *)void_guest64_mapped(guest, 16);
    if (!guest || !h) void_host64_fatal("cannot allocate a Direct3D 9 object");
    h[0] = vtable_of(kind);
    h[1] = index;
    o->native = native; o->kind = kind; o->guest = guest; o->index = index; o->refs = 1;
    o->next = g_buckets[b]; g_buckets[b] = o;
    g_objs[index] = o;
    return guest;
}

static void destroy_obj(d3d_obj *o) {
    d3d_obj **at = &g_buckets[bucket_of(o->native, o->kind)];
    while (*at && *at != o) at = &(*at)->next;
    if (*at) *at = o->next;
    g_objs[o->index] = NULL;
    uint64_t *h = (uint64_t *)void_guest64_mapped(o->guest, 16);
    if (h) memset(h, 0, 16);
    void_heap64_free(o->guest);
    free(o);
}

/* ---- the one shim behind every vtable slot ---- */
/* HOST64_TRACE_D3D=1: render targets, back buffers, resets; =frames: draw/clear counts every 120 Presents;
 * =frame:N: every call of the device and its objects during the N-th frame (counted in Presents). */
static int g_d3d_trace = -1;
static unsigned g_d3d_frame_at, g_d3d_frames_seen;
static uint64_t g_last_vb_lock; static unsigned g_last_vb_size;
static int d3d_traced(unsigned kind, unsigned slot) {
    if (g_d3d_trace < 0) {
        const char *v = getenv("HOST64_TRACE_D3D");
        g_d3d_trace = !v ? 0 : !strcmp(v, "frames") ? 2 : !strncmp(v, "frame:", 6) ? 3 : 1;
        if (g_d3d_trace == 3) g_d3d_frame_at = (unsigned)strtoul(v + 6, NULL, 10);
    }
    if (g_d3d_trace != 1) return 0;
    if (kind == KIND_DEVICE) return slot == 14 || slot == 16 || slot == 17 || slot == 18 || slot == 28 || slot == 29 || slot == 34 ||
                                    (slot >= 37 && slot <= 40);
    return kind == 9 && slot <= 2;                              /* IDirect3DSurface9 reference counting */
}

/* The native side lists the modes of the one surface it has (the phone's native size). Windows lists every mode the
 * display supports, and a game that was configured for a smaller fullscreen size (1280x720, say) refuses to start when
 * its size is not in the list. So the list gets the usual sizes up to the native one, at 60 Hz, after the native modes;
 * the swap chain scales a smaller back buffer to the surface. */
static const struct { uint32_t w, h; } k_extra_modes[] = {
    { 640, 480 }, { 800, 600 }, { 960, 540 }, { 1024, 576 }, { 1024, 768 }, { 1280, 720 }, { 1280, 768 }, { 1280, 800 },
    { 1280, 960 }, { 1280, 1024 }, { 1360, 768 }, { 1366, 768 }, { 1440, 900 }, { 1600, 900 }, { 1680, 1050 }, { 1920, 1080 },
};
#define MAX_NATIVE_MODES 64
/* Handles IDirect3D9::GetAdapterModeCount (slot 6) and EnumAdapterModes (slot 7); returns 0 to leave the call to the
 * native side (no modes for the format, or an index that belongs to a native mode). */
static int adapter_modes(unsigned kind, d3d_obj *o, unsigned slot, const uint64_t *a, uint64_t *r) {
    uint64_t count_args[2] = { a[0], a[1] };
    uint32_t n = (uint32_t)void_dxvk64_native_call(kind, o->native, 6, count_args);
    if (!n || n > MAX_NATIVE_MODES) return 0;
    uint64_t scratch = void_heap64_alloc(16, 1);
    uint32_t (*nat)[2] = NULL, maxw = 0, maxh = 0;
    uint32_t seen[MAX_NATIVE_MODES][2];
    nat = seen;
    if (!scratch) return 0;
    for (uint32_t i = 0; i < n; i++) {
        uint64_t ea[4] = { a[0], a[1], i, scratch };
        const uint32_t *m = (const uint32_t *)void_guest64_mapped(scratch, 16);
        if (void_dxvk64_native_call(kind, o->native, 7, ea) != 0 || !m) { void_heap64_free(scratch); return 0; }
        nat[i][0] = m[0]; nat[i][1] = m[1];
        if (m[0] > maxw) maxw = m[0];
        if (m[1] > maxh) maxh = m[1];
    }
    void_heap64_free(scratch);
    uint32_t extra_w[sizeof k_extra_modes / sizeof *k_extra_modes], extra_h[sizeof k_extra_modes / sizeof *k_extra_modes], nextra = 0;
    for (size_t k = 0; k < sizeof k_extra_modes / sizeof *k_extra_modes; k++) {
        uint32_t w = k_extra_modes[k].w, h = k_extra_modes[k].h;
        int present = 0;
        for (uint32_t i = 0; i < n; i++) if (nat[i][0] == w && nat[i][1] == h) present = 1;
        if (!present && w <= maxw && h <= maxh) { extra_w[nextra] = w; extra_h[nextra] = h; nextra++; }
    }
    if (slot == 6) { *r = n + nextra; return 1; }
    uint32_t idx = (uint32_t)a[2];
    if (idx < n) return 0;
    uint32_t *out = (uint32_t *)void_guest64_mapped(a[3], 16);
    if (idx - n >= nextra || !out) { *r = 0x8876086Cu; return 1; }                   /* D3DERR_INVALIDCALL */
    out[0] = extra_w[idx - n]; out[1] = extra_h[idx - n]; out[2] = 60; out[3] = (uint32_t)a[1];
    *r = 0;
    return 1;
}

static void com_thunk(CPU *c) {
    unsigned kind, slot;
    if (!slot_get(void_dispatch64_import_target(c), &kind, &slot)) void_host64_fatal("Direct3D 9: unknown method sentinel");
    d3d_obj *o = find_obj(c->rcx);
    if (!o) {
        fprintf(stderr, "[d3d9] %s slot %u called on 0x%llx, which is not an object\n", dxvk64_interfaces[kind].name, slot, (unsigned long long)c->rcx);
        void_host64_fatal("Direct3D 9 call on an invalid object");
        return;
    }
    if (slot == 1) {
        void_dxvk64_native_addref(o->native); c->rax = (uint32_t)++o->refs;
        if (d3d_traced(kind, slot)) fprintf(stderr, "[d3d9] %s %llx AddRef -> %d\n", dxvk64_interfaces[kind].name, (unsigned long long)o->guest, o->refs);
        return;
    }
    if (slot == 2) {
        void_dxvk64_native_release(o->native);
        c->rax = (uint32_t)--o->refs;
        if (d3d_traced(kind, slot)) fprintf(stderr, "[d3d9] %s %llx Release -> %d\n", dxvk64_interfaces[kind].name, (unsigned long long)o->guest, o->refs);
        /* A surface belongs to its container (the swap chain, a texture): a game may drop its reference to the back
         * buffer and go on using the pointer, so the wrapper stays and the next wrap of the same native finds it. */
        if (o->refs <= 0) {
            if (kind == KIND_SURFACE) o->refs = 0;
            else destroy_obj(o);
        }
        return;
    }
    uint64_t a[MAX_ARGS];
    a[0] = c->rdx; a[1] = c->r8; a[2] = c->r9;
    for (int i = 3; i < MAX_ARGS; i++) {                      /* argument i is the (i+1)-th after rcx: [rsp + 8 + 8*(i+1)] */
        const uint64_t *w = (const uint64_t *)void_guest64_mapped(c->rsp + 8 + 8ull * (uint64_t)(i + 1), 8);
        a[i] = w ? *w : 0;
    }
    if (kind == KIND_DEVICE && slot == SLOT_SETNPATCH) a[0] = c->xmm[1].u64[0] & 0xFFFFFFFFull;
    /* Present(src, dst, hDestWindowOverride, dirty): the guest's window handle means nothing to the native side, which
     * has one surface and refuses an override. A game names its own window here, so dropping it changes nothing. */
    static int swapchain_kind = -2;                            /* looked up once: this runs on every Direct3D call */
    if (swapchain_kind == -2) {
        swapchain_kind = -1;
        for (unsigned k = 0; k < NKINDS; k++) if (!strcmp(dxvk64_interfaces[k].name, "IDirect3DSwapChain9")) swapchain_kind = (int)k;
    }
    if ((kind == KIND_DEVICE && slot == 17) || (slot == 3 && (int)kind == swapchain_kind)) a[2] = 0;
    g_d3d_call.kind = kind; g_d3d_call.slot = slot; memcpy(g_d3d_call.args, a, sizeof g_d3d_call.args);
    uint64_t r;
    d3d_traced(kind, slot);                                    /* reads HOST64_TRACE_D3D once */
    if (g_d3d_trace == 2 && kind == KIND_DEVICE) {             /* HOST64_TRACE_D3D=frames: one line per 120 Presents */
        static unsigned draws, clears, textures, locks, frames;
        if (slot >= 81 && slot <= 84) draws++;                 /* DrawPrimitive, DrawIndexedPrimitive and the UP forms */
        else if (slot == 43) clears++;
        else if (slot == 65) textures++;
        if (slot == 17 && ++frames % 120 == 0) {
            fprintf(stderr, "[d3d9] frames %u: last frame-block draws %u clears %u SetTexture %u locks %u\n", frames, draws, clears, textures, locks);
            draws = clears = textures = locks = 0;
        }
    }
    const int frame_traced = g_d3d_trace == 3 && g_d3d_frames_seen == g_d3d_frame_at;
    if (frame_traced) {
        const uint64_t *ra = (const uint64_t *)void_guest64_mapped(c->rsp, 8);       /* the guest caller, for finding it in the lift */
        fprintf(stderr, "[d3d9] %s slot %u (%llx %llx %llx %llx) on %llx from %llx\n", dxvk64_interfaces[kind].name, slot, (unsigned long long)a[0],
                (unsigned long long)a[1], (unsigned long long)a[2], (unsigned long long)a[3], (unsigned long long)o->guest, ra ? (unsigned long long)*ra : 0ull);
    }
    if (g_d3d_trace == 3 && kind == KIND_DEVICE && slot == 17) g_d3d_frames_seen++;
    if (d3d_traced(kind, slot)) fprintf(stderr, "[d3d9] %s slot %u (%llx %llx %llx)\n", dxvk64_interfaces[kind].name, slot, (unsigned long long)a[0], (unsigned long long)a[1], (unsigned long long)a[2]);
    if ((slot == 6 || slot == 7) && !strcmp(dxvk64_interfaces[kind].name, "IDirect3D9") && adapter_modes(kind, o, slot, a, &r)) {
        c->rax = (uint32_t)r;
        return;
    }
    if (frame_traced && kind == KIND_DEVICE && (slot == 94 || slot == 109)) {          /* shader constants: register, pointer, count */
        const float *f = (const float *)void_guest64_mapped(a[1], 16);
        for (unsigned i = 0; f && i < (unsigned)a[2] && i < 8; i++) fprintf(stderr, "[d3d9]   c%u = %g %g %g %g\n", (unsigned)a[0] + i, f[i*4], f[i*4+1], f[i*4+2], f[i*4+3]);
    }
    if (frame_traced && !strcmp(dxvk64_interfaces[kind].name, "IDirect3DVertexBuffer9") && slot == 12) {
        const float *f = g_last_vb_lock && g_last_vb_size ? (const float *)void_guest64_mapped(g_last_vb_lock, g_last_vb_size < 112 ? g_last_vb_size : 112) : NULL;
        for (unsigned i = 0; f && i < 28 && i < g_last_vb_size / 4; i++) fprintf(stderr, "%s%g", i ? " " : "[d3d9]   vb ", f[i]);
        fprintf(stderr, "\n");
    }
    r = void_dxvk64_native_call(kind, o->native, slot, a);
    if (!strcmp(dxvk64_interfaces[kind].name, "IDirect3DVertexBuffer9") && slot == 11 && !r) {
        const uint64_t *pp = (const uint64_t *)void_guest64_mapped(a[2], 8); g_last_vb_lock = pp ? *pp : 0; g_last_vb_size = (unsigned)a[1];   /* Lock(offset, size, ppbData, flags) */
    }
    if (frame_traced) fprintf(stderr, "[d3d9]   slot %u -> %x\n", slot, (unsigned)r);
    if (d3d_traced(kind, slot)) fprintf(stderr, "[d3d9]   -> %x\n", (unsigned)r);
    if (kind == KIND_DEVICE && slot == SLOT_GETNPATCH) { c->xmm[0].u64[0] = r & 0xFFFFFFFFull; c->xmm[0].u64[1] = 0; }
    else c->rax = (uint32_t)r;
}

static void d_Direct3DCreate9(CPU *c) { c->rax = void_dxvk64_native_create9((uint32_t)A0(c)); }

void void_d3d9_64_register(void) {
    if (g_registered) return;
    g_registered = 1;
    for (unsigned k = 0; k < NKINDS; k++)
        for (int s = 0; s < dxvk64_interfaces[k].count; s++) {
            char *name = (char *)malloc(32);
            if (!name) abort();
            snprintf(name, 32, "%u.%d", k, s);
            void_shim64_register("d3d9com", name, com_thunk);
        }
    void_shim64_register("d3d9.dll", "Direct3DCreate9", d_Direct3DCreate9);
}
