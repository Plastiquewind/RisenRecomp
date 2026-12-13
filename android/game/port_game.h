/* What the generic host (android-win32-d3d9-host/host) needs to know about the game it runs. The host includes it as
 * "port_game.h"; the definitions it declares live in the game layer's C files (template/game.c). */
#ifndef PORT_GAME_H
#define PORT_GAME_H
#include <stddef.h>
#include <stdint.h>

/* ------------------------------------------------------------ identity */
#define PORT_GAME_NAME "Risen"
/* Android log tag (logcat) and the files the host writes into userdata. */
#define PORT_LOG_TAG "RIsen"
#define PORT_LOG_FILE "risen.log"
#define PORT_CRASH_FILE "risen-crash.txt"
/* The Java package of the game's activity, for JNI names and FindClass: both spellings must match. */
#define PORT_JAVA_PACKAGE "com/risenrecomp/port"
#define PORT_JNI(cls, method) Java_com_risenrecomp_port_##cls##_##method

/* ------------------------------------------------------- guest layout */
/* The installation directory as the guest sees it, the executable's folder below it and its name.
 * The executable's folder and name come from the Steam install; the root is where the game's files are expected
 * on the guest (the launcher maps the player's own folder here). */
#define PORT_GAME_ROOT "C:\\Games\\Risen"
#define PORT_GAME_BIN "bin"                                 /* the Steam install's executable folder */
#define PORT_GAME_EXE "Risen.exe"                           /* the Steam build is 64-bit */
#define PORT_GAME_EXE_PATH PORT_GAME_ROOT "\\" PORT_GAME_BIN "\\" PORT_GAME_EXE
/* The arguments after the executable when nothing else gives a command line. */
/* -controllermode: gamepad mode from the start, as Steam launches the game for a controller. Risen.exe passes it on
 * to the engine and Game.dll then forces the controller input mode. A -keyboardmode in VOID_EXTRA_ARGS still wins:
 * Risen.exe checks -keyboardmode first and passes on only one of the two. */
#define PORT_GAME_ARGS "-nosplash -controllermode "
/* The game's data and userdata when no launcher passes folders (the command-line build). */
#define PORT_GAME_STORAGE "/sdcard/Risen"

/* ---------------------------------------------------------- platform */
#define PORT_STEAM_APP_ID 0u                                /* no Steam app id yet: 0 without Steam */
/* Stack of guest threads. Large lifted bodies compiled without optimisation need more. */
#define PORT_HOST_STACK_SIZE (64u << 20)
/* 1: Turnip renders in sysmem unless the player's turnip-flags.txt says "gmem". */
#define PORT_TURNIP_SYSMEM 0
/* The game thread trades the host lock with other guest threads many times a frame: with 200 retries it
 * slept about a fifth of its time waiting. On the beach (Low preset, 960x540, 60 s runs) 5000 gave 51.4 and 51.7 fps
 * against 50.9 and 50.2, with no difference in temperature. */
#define PORT_HOST64_LOCK_SPIN 5000
/* The launcher's "Skip the opening videos": Engine.dll reads the startup logo movies, one per line, from
 * data\extern\videos\logo.ini and plays none when the file cannot be opened (the reader at 0x1904C68B0 skips the
 * list). The story intro (Intro.bik, <language>_Intro.bik) is not in it and still plays on a new game. */
#define PORT_HOST64_INTRO_FILES "logo.ini"

/* ------------------------------------------------------------- tables */
/* System DLLs the host answers itself besides its own list (pe.c): no file is looked for. */
extern const char *const port_game_pseudo_dlls[];
extern const size_t port_game_pseudo_dll_count;

/* An import of one DLL that another lifted or host DLL answers (pe.c find_by_name). */
typedef struct { const char *from, *to; } port_dll_alias;
extern const port_dll_alias port_game_dll_aliases[];
extern const size_t port_game_dll_alias_count;

/* Registry values the guest reads (system.c), and the keys that exist without values. */
typedef struct { const char *key, *name; uint32_t type, dword; const char *text; } port_reg_value;
extern const port_reg_value port_game_registry[];
extern const size_t port_game_registry_count;
extern const char *const port_game_registry_keys[];
extern const size_t port_game_registry_key_count;

/* Lines of the installation's UTF-16 text files (with a BOM) the port serves changed, from the overlay
 * (files.c void_files_port_texts): "key=" lines of `path` (below PORT_GAME_ROOT, '\\' separated) get `text`
 * (UTF-8, BMP only). Entries of one file are adjacent. */
typedef struct { const char *path, *key, *text; } port_text;
extern const port_text port_game_texts[];
extern const size_t port_game_text_count;

/* -------------------------------------------------------------- hooks */
/* The game thread, once a frame (XInputGetState of controller 0). */
void port_game_frame(void);
/* PORT_STATE_* bits from any thread; PORT_STATE_UNKNOWN before the game can tell. The touch pad shows in
 * PORT_STATE_GAMEPLAY. */
enum {
    PORT_STATE_UNKNOWN = -1,
    PORT_STATE_GAMEPLAY = 1, PORT_STATE_PROMPT = 2, PORT_STATE_NO_PLAYER = 4, PORT_STATE_MOVIE = 8,
    PORT_STATE_CINEMATIC = 16, PORT_STATE_MENU = 32, PORT_STATE_PAUSED = 64,
};
int port_game_state(void);
/* Whether CreateFile of an existing file (leaf name) reports it missing, e.g. startup movies. */
int port_game_hidden_file(const char *leaf);

#endif
