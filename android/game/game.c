/* game.c of this port: the definitions port_game.h declares. */
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "port_game.h"
#include "host64.h"
#include "menu_shape.h"

/* System DLLs the game imports that the host answers without a file (besides the host's own list in pe.c). */
const char *const port_game_pseudo_dlls[] = { "" };
const size_t port_game_pseudo_dll_count = 0;

/* Imports of one DLL answered by another, e.g. {"msvcr80.dll", "msvcr90.dll"}. */
const port_dll_alias port_game_dll_aliases[] = { {"", ""} };
const size_t port_game_dll_alias_count = 0;

/* Registry values the game reads, e.g. its installation directory: {"HKLM\\Software\\Vendor\\Game",
 * "InstallDir", 1 (REG_SZ), 0, PORT_GAME_ROOT}; and every key that exists, parents included. */
const port_reg_value port_game_registry[] = { {"", "", 0, 0, ""} };
const size_t port_game_registry_count = 0;
const char *const port_game_registry_keys[] = { "" };
const size_t port_game_registry_key_count = 0;

/* "key=" lines of the installation's UTF-16 text files to serve changed, e.g. PC-only prompts. */
const port_text port_game_texts[] = { {"", "", ""} };
const size_t port_game_text_count = 0;

/* The game thread, once a frame: poll the game's state here if the port needs it. */
void port_game_frame(void) {}

/* Boot defaults for this game. The game waits on an event query every frame until the GPU is done. The host's
 * event-query helper lets it run one frame ahead instead, but on Turnip it can leave the GetData poll spinning forever
 * (a freeze), so it is on with PanVK only. There the wait kept the GPU from ever looking busy, and Android left its
 * clock low: 28 fps instead of 45 on a Mali-G78. The host sets VOID_DXVK_PANVK before it calls this. setenv with
 * overwrite 0 keeps a value from env.txt, e.g. HOST64_EVENT_LAG=0 to compare. */
void port_game_boot(void) {
    const char *panvk = getenv("VOID_DXVK_PANVK");
    setenv("HOST64_EVENT_LAG", panvk && *panvk == '1' ? "1" : "0", 0);
}

/* The graphics menu lists only the sizes within 0.01 of four shapes, a table in Game.dll that
 * gCHudResolutionManager2::BuildResolutions and three copies of the same check read: 16:10, 16:9, 5:4 and 4:3. A 3:2
 * tablet or a 20:9 phone found no size that fills its screen. The screen's own shape takes the place of 5:4. */
#define MENU_SHAPES 0x1A0F63520ull
void port_game_loaded64(void) {
    const char *w = getenv("VOID_RENDER_WIDTH"), *h = getenv("VOID_RENDER_HEIGHT");   /* the display, set by the host */
    float *shapes = (float *)void_guest64_mapped(MENU_SHAPES, sizeof menu_shapes);
    float shape = menu_shape(w ? atoi(w) : 0, h ? atoi(h) : 0);
    uint64_t page = MENU_SHAPES & ~0xFFFull;
    if (shape == 0.0f || !shapes || memcmp(shapes, menu_shapes, sizeof menu_shapes)) return;
    if (void_vm64_protect(page, 0x1000, VOID64_PROT_READ | VOID64_PROT_WRITE)) return;
    shapes[MENU_SHAPE_5_4] = shape;
    void_vm64_protect(page, 0x1000, VOID64_PROT_READ);
}

/* PORT_STATE_* bits; the touch pad shows in PORT_STATE_GAMEPLAY. Without a way to tell, report gameplay. */
int port_game_state(void) { return PORT_STATE_GAMEPLAY; }

/* 1 to make CreateFile of an existing file report it missing (leaf name), e.g. unskippable startup movies. */
int port_game_hidden_file(const char *leaf) { (void)leaf; return 0; }

/* The GLES renderer's shader pairs to prelink while a map loads (FNV-1a 64 of the vertex and pixel bytecode,
 * (D3DCOLOR input mask << 8) | alpha-test variant); none until collected from devices (shader_pairs.py). */
const uint64_t d3d_shipped_pairs[][3] = { {0, 0, 0} };
const uint32_t d3d_shipped_pair_count = 0;
