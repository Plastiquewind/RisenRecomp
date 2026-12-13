package com.risenrecomp.port;

/** Names this port shares between Java and native code: keep them equal to android/game/build.json ("library")
 *  and android/game/port_game.h (PORT_LOG_TAG, PORT_LOG_FILE, PORT_CRASH_FILE). */
final class PortConfig {
    static final String LIBRARY = "risen";         /* lib<library>.so */
    static final String LOG_TAG = "RIsen";         /* PORT_LOG_TAG */
    static final String LOG_FILE = "risen.log";    /* PORT_LOG_FILE, in userdata */
    static final String CRASH_FILE = "risen-crash.txt";   /* PORT_CRASH_FILE, in userdata: why the game stopped */
    private PortConfig() {}
}
