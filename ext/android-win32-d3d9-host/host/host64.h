/* The 64-bit host core: guest memory, the dispatcher and the import (HLE) boundary for x86-64 guests lifted by
 * generate64.py against cpu64.h. It is separate from the 32-bit host (host.h, recomp_types.h): a build uses one or
 * the other. Nothing here names a game.
 *
 * The call model, as the lifted code has it: `call` pushes the return address and runs dispatch(c, target) as an
 * ordinary C call; `ret` adjusts rsp and returns from the C function. So a host shim that stands in for an import
 * only has to compute, write rax/xmm0 and return; the dispatcher pops the return address afterwards.
 */
#ifndef HOST64_H
#define HOST64_H

#include "cpu64.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- guest memory (host64_mem.c) ------------------------------------------------------------------------- */

#define VOID64_PAGE 4096ull

/* Reserve a guest window of `size` bytes (rounded to pages), inaccessible until committed, and publish it as
 * recomp_guest_base. Returns 0 on success. Once per process. */
int void_guest64_reserve(uint64_t size);
uint64_t void_guest64_size(void);
/* Host pointer for guest address `va`, or NULL when [va, va+len) is outside the window. */
void *void_guest64_ptr(uint64_t va, uint64_t len);

#define VOID64_PROT_NONE  0
#define VOID64_PROT_READ  1
#define VOID64_PROT_WRITE 2
#define VOID64_PROT_EXEC  4

/* Make [va, va+size) usable (zero-filled) at exactly `va`; for the loader mapping an image. 0 on success. */
int void_vm64_commit(uint64_t va, uint64_t size, int prot);
int void_vm64_protect(uint64_t va, uint64_t size, int prot);
/* Hand pages back (zero-filled again on the next commit) and make them inaccessible. */
int void_vm64_decommit(uint64_t va, uint64_t size);

/* The dynamic region (VirtualAlloc with no address, heaps, stacks, TEBs) is [lo, hi) of the window. */
void void_vm64_set_arena(uint64_t lo, uint64_t hi);
/* Allocate `size` bytes (page-rounded) of zeroed memory in the arena, aligned to `align` (a power of two, at least
 * a page). Returns the guest address, or 0. Callers hold the host lock. */
uint64_t void_vm64_alloc(uint64_t size, uint64_t align, int prot);
/* Release an allocation made by void_vm64_alloc, by its base. Returns 0, or -1 if `va` is not a base. */
int void_vm64_free(uint64_t va);
/* Size of the allocation whose base is `va`, or 0. */
uint64_t void_vm64_size(uint64_t va);

/* ---- dispatch and the import boundary (host64_dispatch.c) ------------------------------------------------ */

/* Layout-compatible with recomp_entry_t / hle_import_t of the generated recomp_dispatch.h (each module has its own
 * copy of those, so the host cannot include them); callers cast the generated arrays. */
typedef struct { uint64_t va; void (*fn)(CPU *); } void_entry64_t;
typedef struct { uint64_t slot; const char *dll; const char *name; } void_import64_t;

/* Add a module's dispatch table (sorted by va, as emitted). The table must outlive the process. */
int void_dispatch64_add(const void_entry64_t *table, uint32_t count);

/* An import shim: reads its arguments from c (rcx, rdx, r8, r9, then the stack at rsp+0x28...), leaves the result
 * in rax (or xmm0) and returns. The dispatcher pops the return address afterwards. */
typedef void (*void_shim64_fn)(CPU *c);
void void_shim64_register(const char *dll, const char *name, void_shim64_fn fn);

/* Bind one module's imports: the loader has written sentinel(i) = base + i*stride into IAT slot i. An import with no
 * registered shim is bound to a stub that logs the DLL and name and stops. Returns the number left unresolved. */
int void_hle64_bind(const void_import64_t *imports, uint32_t count, uint64_t base, uint64_t stride);

/* The address the host pushes before running guest code from host code. */
#define VOID64_HOST_RETURN 0xE5E1FFF0ull

/* Run guest function `va` on the thread's CPU `c` with Win64 arguments: integer args in rcx/rdx/r8/r9 then the
 * stack; an argument whose bit is set in `float_mask` (bit i = argument i, i < 4) goes to xmm_i as a double.
 * Returns rax. The caller's registers are preserved. */
uint64_t void_call_guest64(CPU *c, uint64_t va, const uint64_t *args, int nargs, unsigned float_mask);

/* What the dispatcher and recomp_todo end in. The default logs to stderr and aborts; a test installs a handler
 * that longjmps. */
void void_host64_set_fatal(void (*fn)(const char *msg));

#ifdef __cplusplus
}
#endif
#endif
