package com.risenrecomp.port;

import android.app.Activity;
import android.content.Intent;
import android.os.Bundle;
import android.os.Handler;
import android.view.Gravity;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.Surface;
import android.view.View;
import android.view.WindowManager;
import android.widget.FrameLayout;
import android.widget.TextView;
import java.io.File;
import java.io.IOException;
import java.util.ArrayList;
import java.util.BitSet;
import java.util.List;
import java.util.Map;

import com.risenrecomp.port.launcher.Launch;
import port.app.CrashReport;
import port.app.FpsCounter;
import port.app.FpsOverlay;
import port.app.MenuOption;
import port.app.OverlayMenu;
import port.app.PadLayouts;
import port.app.SystemInfo;
import port.app.TouchPad;

/** The game's activity: the launcher starts it with the chosen renderer and folders (Launch), it loads the native
 *  library (the lifted game and the Win32 host), hands it the surface and the userdata folder, and reports the
 *  game's state back to the launcher. A starting point: add the game's controls, settings and text input here
 *  (see the Arkham City port's GameActivity for a full one). */
public final class GameActivity extends Activity implements SurfaceHolder.Callback {
    /* The host's entry points (android-win32-d3d9-host, host/android_main.c); PORT_JNI in port_game.h must name
       this package and class. */
    static native void nativeSurface(Surface surface);
    static native int nativeConfigure(int fps, int queryWaitUs, int precacheWaitUs, boolean benchmark);
    static native int nativeStart(String userdata, String renderer, boolean fixedSeed, int renderWidth, int renderHeight, int executionMode);
    static native int nativeStatus();
    static native void nativePause(boolean paused);
    /** Stops the game itself, for a menu over it: it stands in its next frame until let go (nativePause only stops
     *  the sound and the drawing). */
    static native void nativeHold(boolean hold);
    /** The frame limit from the next frame on. */
    static native void nativeFpsLimit(int fps);
    static native void nativeKey(int vk, boolean down);
    static native boolean nativeGamepad(boolean present, int buttons, int leftTrigger, int rightTrigger,
                                        int leftX, int leftY, int rightX, int rightY);
    static native void nativePointer(float x, float y, int buttons);
    static native long nativeFrameTimes(int[] intervalsUs);
    static native String nativeGpuStrings();

    private final Handler handler = new Handler();
    private Launch launch;
    private FrameLayout root;
    private TextView status;
    private android.widget.ImageView splash;
    private FpsOverlay fpsOverlay;
    private TouchPad touchPad;
    private TouchPad.Options padOptions;
    private OverlayMenu overlay;
    private boolean overlayTouch;
    private int fpsLimit;
    private String fpsCounter;
    private boolean surfaceReady, started;
    private int displayWidth, displayHeight;

    private static boolean crashHandlerInstalled;

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        fadeIn(this);
        /* The launcher's crash monitor (port.json: crash_monitor): GameWatchActivity, in a second process that stays
           for the whole game, starts the game and shows the reason after a crash. Off, the game starts here. */
        if (!getIntent().getBooleanExtra(GameWatchActivity.EXTRA_WATCHED, false) && GameWatchActivity.wanted(this)) {
            Intent watch = new Intent(this, GameWatchActivity.class);
            if (getIntent().getExtras() != null) watch.putExtras(getIntent().getExtras());
            startActivity(watch);
            finish();
            return;
        }
        setResult(RESULT_OK);
        if (!crashHandlerInstalled) {   /* a Java crash leaves its reason where the crash monitor reads it */
            Thread.UncaughtExceptionHandler previous = Thread.getDefaultUncaughtExceptionHandler();
            File crashFile = new File(getExternalFilesDir(null), "userdata/" + PortConfig.CRASH_FILE);
            Thread.setDefaultUncaughtExceptionHandler((thread, error) -> {
                try {
                    java.io.StringWriter text = new java.io.StringWriter();
                    error.printStackTrace(new java.io.PrintWriter(text));
                    CrashReport.write(crashFile, "Java crash on " + thread.getName() + ":\n" + text);
                } catch (Throwable storageError) { android.util.Log.e(PortConfig.LOG_TAG, "Java crash journal", storageError); }
                if (previous != null) previous.uncaughtException(thread, error);
            });
            crashHandlerInstalled = true;
        }
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        root = new FrameLayout(this);
        SurfaceView surface = new SurfaceView(this);
        surface.getHolder().addCallback(this);
        root.addView(surface, new FrameLayout.LayoutParams(-1, -1));
        /* The loading screen (composed at build time by tools/launcher_art.py; a build without it has no splash)
           covers the surface from Play until the game's first frame. */
        int splashImage = getResources().getIdentifier("game_splash", "drawable", getPackageName());
        if (splashImage != 0) {
            splash = new android.widget.ImageView(this);
            splash.setScaleType(android.widget.ImageView.ScaleType.CENTER_CROP);
            splash.setImageResource(splashImage);
            splash.setBackgroundColor(0xFF000000);
            root.addView(splash, new FrameLayout.LayoutParams(-1, -1));
        }
        status = new TextView(this);
        status.setTextColor(0xFFFFFFFF);
        status.setGravity(Gravity.CENTER);
        status.setText("Loading…");
        if (splash != null) status.setVisibility(View.GONE);   /* the splash says it; the label stays for messages */
        root.addView(status, new FrameLayout.LayoutParams(-1, -1));
        setContentView(root);
        getWindow().getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
            | View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY);

        System.loadLibrary(PortConfig.LIBRARY);
        try {
            launch = Launch.attach(this);   /* before native code: PORT_* in the process environment */
        } catch (RuntimeException noLauncher) {
            android.util.Log.w(PortConfig.LOG_TAG, "launcher: " + noLauncher);
        }
        /* The on-screen pad (port.json: touch_controls, touch_controls_alpha) sits over the surface and
           under the splash: it shows once the game starts and stays while no physical gamepad is in use. */
        String touchOption = android.system.Os.getenv("PORT_OPTION_TOUCH_CONTROLS");
        String alphaOption = android.system.Os.getenv("PORT_OPTION_TOUCH_CONTROLS_ALPHA");
        int touchAlpha = 60;
        try { if (alphaOption != null) touchAlpha = Integer.parseInt(alphaOption); }
        catch (NumberFormatException ignored) { }
        TouchPad.Options pad = new TouchPad.Options();
        pad.mode = touchOption != null ? touchOption : "auto";
        pad.alphaPercent = touchAlpha;
        /* The game's menus cannot be told from play (port_game_state is always gameplay): a quick tap off the
           buttons clicks there. */
        pad.tapClicks = true;
        /* touch_camera: the right stick where the finger lands ("stick", the default) or the finger's swipe ("swipe") */
        pad.camera = TouchPad.Options.camera(android.system.Os.getenv("PORT_OPTION_TOUCH_CAMERA"));
        /* The player's own layout, next to the saves in userdata, so a copy of that folder has it too. */
        pad.layouts = new PadLayouts(new File(getExternalFilesDir(null), "userdata/touch-layout.txt"));
        padOptions = pad;
        touchPad = new TouchPad(this, new TouchPad.Host() {
            /* No game state from this game: always play. */
            @Override public int gameState() { return 1; }
            @Override public void pad(boolean active, int buttons, int leftTrigger, int rightTrigger, int lx, int ly, int rx, int ry) {
                touchActive = active; touchButtons = buttons; touchLeftTrigger = leftTrigger; touchRightTrigger = rightTrigger;
                touchLx = lx; touchLy = ly; touchRx = rx; touchRy = ry;
                sendPad();
            }
            @Override public void pointer(float x, float y) { pointerX = x; pointerY = y; nativePointer(x, y, 0); }
            @Override public void mouseButton(boolean down) { nativePointer(pointerX, pointerY, down ? 1 : 0); }
            @Override public void mouseWheel(int delta) { }
        }, pad);
        root.addView(touchPad, 1, new FrameLayout.LayoutParams(-1, -1));
        try {
            PortCrypto.init(getExternalFilesDir(null));
        } catch (IOException error) {
            refuse("Game storage: " + error.getMessage());
            return;
        }
        SystemInfo.gpuStrings = GameActivity::nativeGpuStrings;
    }

    private void startIfReady() {
        if (started || !surfaceReady || displayWidth == 0) return;
        File userdata = new File(getExternalFilesDir(null), "userdata");
        if (!userdata.isDirectory() && !userdata.mkdirs()) { refuse("Cannot create " + userdata); return; }
        String renderer = launch != null && launch.renderer() != null ? launch.renderer() : "gles";
        fpsLimit = fpsLimit(android.system.Os.getenv("PORT_OPTION_FPS_LIMIT"));
        int error = nativeConfigure(fpsLimit, getIntent().getIntExtra("queryWaitUs", 0), getIntent().getIntExtra("precacheWaitUs", 50), false);
        if (error == 0) error = nativeStart(userdata.getAbsolutePath(), renderer, false, displayWidth, displayHeight, 0);
        if (error != 0) { refuse("Could not start the game thread: " + error); return; }
        started = true;
        padConnectedChanged();

        if (touchPad != null) touchPad.start();
        if (launch != null) launch.starting();
        showCounter(android.system.Os.getenv("PORT_OPTION_FPS_COUNTER"));
        handler.post(progress);
    }

    /** The launcher's "fps_limit": a number, or "display" for the screen's rate. */
    private int fpsLimit(String chosen) {
        if ("display".equals(chosen)) {
            android.view.Display d = getDisplay();
            if (d != null) return Math.round(d.getRefreshRate());
        } else {
            try { if (chosen != null) return Integer.parseInt(chosen); }
            catch (NumberFormatException ignored) { }
        }
        return 60;
    }

    /** The FPS counter in one of its modes (fps_counter), in place of the one that shows. */
    private void showCounter(String option) {
        if (fpsOverlay != null) {
            fpsOverlay.stop();
            root.removeView(fpsOverlay);
            fpsOverlay = null;
        }
        fpsCounter = option;
        String renderer = launch != null && launch.renderer() != null ? launch.renderer() : "gles";
        int counter = FpsCounter.mode(option, FpsCounter.OFF);
        if (counter != FpsCounter.OFF) {
            float scale = FpsCounter.hudScale(getResources().getDisplayMetrics().density);
            if (counter == FpsCounter.FRAME_RATE) fpsOverlay = FpsOverlay.frameRateOnly(this, scale, GameActivity::nativeFrameTimes);
            else fpsOverlay = new FpsOverlay(this, scale, GameActivity::nativeFrameTimes, counter == FpsCounter.SYSTEM
                ? new SystemInfo(this, renderer, displayWidth, displayHeight, fpsLimit,
                    getDisplay() != null ? getDisplay().getRefreshRate() : 0) : null);
            root.addView(fpsOverlay, 1, new FrameLayout.LayoutParams(-1, -1));
            fpsOverlay.start();
        }
    }

    /** The settings menu over the running game (port.json: app.overlayMenu), from the game's first frame on. */
    private void addOverlay() {
        List<MenuOption> entries = new ArrayList<>();
        for (Map<String, Object> option : launch.overlayOptions()) entries.add(MenuOption.of(option));
        overlay = new OverlayMenu(this, launch.language(), launch.overlayStyle(), entries, new OverlayMenu.Host() {
            @Override public boolean opened(boolean open) {
                releaseInput();
                if (open) touchPad.stop(); else touchPad.start();
                if (fpsOverlay != null) { if (open) fpsOverlay.stop(); else fpsOverlay.start(); }   // not the pause's rate
                /* Held before it is paused: a frame between the two would find no surface to draw into. */
                if (open) nativeHold(true);
                nativePause(open);
                if (!open) nativeHold(false);
                return true;
            }
            @Override public boolean live(String key) {
                switch (key) {
                    case "touch_controls": case "touch_controls_alpha": case "touch_camera":
                    case "fps_limit": case "fps_counter": return true;
                    default: return false;
                }
            }
            @Override public void apply(String key, String value) {
                switch (key) {
                    case "touch_controls": padOptions.mode = value; break;
                    case "touch_controls_alpha": padOptions.alphaPercent = Integer.parseInt(value); break;
                    case "touch_camera": padOptions.camera = TouchPad.Options.camera(value); break;
                    case "fps_counter": showCounter(value); return;
                    case "fps_limit":
                        fpsLimit = fpsLimit(value);
                        nativeFpsLimit(fpsLimit);
                        if (FpsCounter.mode(fpsCounter, FpsCounter.OFF) == FpsCounter.SYSTEM) showCounter(fpsCounter);   // it names the limit
                        return;
                    default: return;
                }
                touchPad.apply(padOptions);
            }
            @Override public void save(String key, String value) { launch.setOption(key, value); }
            @Override public boolean preview(String key, boolean on) {
                if (!key.equals("touch_controls_alpha")) return false;
                touchPad.preview(on);
                return true;
            }
            @Override public TouchPad pad() { return touchPad; }
            @Override public void gameKey(KeyEvent event) { GameActivity.this.gameKey(event); }
            @Override public boolean free(int left, int top, int right, int bottom) { return touchPad.free(left, top, right, bottom); }
        });
        root.addView(overlay, new FrameLayout.LayoutParams(-1, -1));
    }

    private boolean menuOpen() { return overlay != null && overlay.isOpen(); }

    /** The game's state twice a second: Integer.MAX_VALUE once a frame was shown, MIN_VALUE while it runs
     *  without one, else its exit code. */
    /** Opens with a cross-fade instead of the system's slide: the launcher's backdrop is the loading screen
     *  blurred on the same canvas, so Play looks like the blur lifting off the picture. */
    @SuppressWarnings("deprecation")
    static void fadeIn(android.app.Activity activity) {
        if (android.os.Build.VERSION.SDK_INT >= 34)
            activity.overrideActivityTransition(android.app.Activity.OVERRIDE_TRANSITION_OPEN,
                android.R.anim.fade_in, android.R.anim.fade_out);
        else activity.overridePendingTransition(android.R.anim.fade_in, android.R.anim.fade_out);
    }

    private final Runnable progress = new Runnable() {
        @Override public void run() {
            int result = nativeStatus();
            if (result == Integer.MAX_VALUE) {
                status.setVisibility(View.GONE);
                if (splash != null) {
                    android.widget.ImageView shown = splash;
                    splash = null;
                    shown.animate().alpha(0f).setDuration(250).withEndAction(() -> root.removeView(shown)).start();
                }
                if (launch != null) launch.firstFrame(root);
                if (overlay == null && launch != null && launch.overlayMenu()) addOverlay();
            } else if (result != Integer.MIN_VALUE) {
                if (result != 0 && getIntent().getBooleanExtra(GameWatchActivity.EXTRA_WATCHED, false)) {
                    /* The crash monitor shows the report; without it the message below stays. */
                    setResult(RESULT_FIRST_USER, new Intent().putExtra(GameWatchActivity.EXTRA_EXIT_CODE, result));
                    finish();
                    android.os.Process.killProcess(android.os.Process.myPid());
                    return;
                }
                if (launch != null) launch.exited(result);
                removeSplash();
                status.setText("The game stopped: code " + result + ". Log: userdata/" + PortConfig.LOG_FILE);
                status.setVisibility(View.VISIBLE);
                return;
            }
            handler.postDelayed(this, 500);
        }
    };

    /** An error or the game's exit code must be readable: the splash goes at once. */
    private void removeSplash() {
        if (splash == null) return;
        root.removeView(splash);
        splash = null;
    }

    private void refuse(String message) {
        if (launch != null) launch.failed(message);
        removeSplash();
        status.setText(message);
        status.setVisibility(View.VISIBLE);
    }

    @Override public void surfaceCreated(SurfaceHolder holder) { nativeSurface(holder.getSurface()); surfaceReady = true; startIfReady(); }
    @Override public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {
        displayWidth = width;
        displayHeight = height;
        nativeSurface(holder.getSurface());
        startIfReady();
    }
    @Override public void surfaceDestroyed(SurfaceHolder holder) { surfaceReady = false; nativeSurface(null); }
    /* A gamepad that comes or goes changes whether the on-screen pad shows. */
    private final android.hardware.input.InputManager.InputDeviceListener gamepads =
        new android.hardware.input.InputManager.InputDeviceListener() {
            @Override public void onInputDeviceAdded(int id) {
                if (touchPad != null) touchPad.deviceAdded(id);
                padConnectedChanged();
            }
            @Override public void onInputDeviceChanged(int id) { }
            @Override public void onInputDeviceRemoved(int id) {
                if (touchPad != null) touchPad.deviceRemoved();
                padConnectedChanged();
            }
        };

    /* Windows reports a connected controller from the start, before any button is pressed: the game may look for one
       once, early (it does when the opening videos are skipped, as nobody presses a button to skip them). */
    private static boolean gamepadConnected() {
        for (int id : InputDevice.getDeviceIds()) {
            InputDevice device = InputDevice.getDevice(id);
            if (device != null && !device.isVirtual() && isGamepad(device.getSources())) return true;
        }
        return false;
    }

    private void padConnectedChanged() {
        boolean connected = gamepadConnected();
        if (connected == padSeen) return;
        padSeen = connected;
        if (!connected) { padButtons = padLeftTrigger = padRightTrigger = padLx = padLy = padRx = padRy = 0; }
        sendPad();
    }

    @Override protected void onResume() {
        super.onResume();
        ((android.hardware.input.InputManager) getSystemService(INPUT_SERVICE))
            .registerInputDeviceListener(gamepads, handler);
        nativePause(menuOpen());
        if (started) padConnectedChanged();
        if (fpsOverlay != null && !menuOpen()) fpsOverlay.start();
        if (touchPad != null && started && !menuOpen()) touchPad.start();
    }
    @Override protected void onPause() {
        ((android.hardware.input.InputManager) getSystemService(INPUT_SERVICE))
            .unregisterInputDeviceListener(gamepads);
        if (touchPad != null) touchPad.stop();
        if (fpsOverlay != null) fpsOverlay.stop();
        nativePause(true);
        super.onPause();
    }
    @Override protected void onDestroy() { handler.removeCallbacks(progress); if (overlay != null) nativeHold(false); super.onDestroy(); }

    /** The on-screen pad takes the touches while it is shown; without it, one finger is the mouse: it moves the
     *  pointer, and touching holds the left button. Positions go as fractions of the surface; the host scales them
     *  to the game's window. */
    @Override public boolean dispatchTouchEvent(MotionEvent event) {
        /* The menu over the game comes first: its open panel, or a gesture that begins on its handle. */
        if (overlay != null && event.getActionMasked() == MotionEvent.ACTION_DOWN) overlayTouch = overlay.dispatchTouchEvent(event);
        else if (overlayTouch) overlay.dispatchTouchEvent(event);
        if (overlayTouch) return true;
        if (touchPad != null && touchPad.showing()) return super.dispatchTouchEvent(event);
        int w = root.getWidth(), h = root.getHeight();
        if (!started || w <= 0 || h <= 0) return super.dispatchTouchEvent(event);
        int action = event.getActionMasked();
        /* Auto mode with a gamepad in use: a finger brings the pad back. That touch is spent on it, so it does not
           click the game; the rest of the gesture goes to the now visible pad, which ignores a gesture it did not
           see start. */
        if (action == MotionEvent.ACTION_DOWN && touchPad != null && touchPad.wake()) return true;
        boolean down = action == MotionEvent.ACTION_DOWN || action == MotionEvent.ACTION_MOVE;
        if (action != MotionEvent.ACTION_DOWN && action != MotionEvent.ACTION_MOVE && action != MotionEvent.ACTION_UP
            && action != MotionEvent.ACTION_CANCEL) return true;
        float x = event.getX() / w, y = event.getY() / h;
        if (action == MotionEvent.ACTION_DOWN) nativePointer(x, y, 0);   /* the pointer arrives before the button */
        pointerX = x; pointerY = y;
        nativePointer(x, y, down ? 1 : 0);
        return true;
    }

    /** Keyboard keys go to the game as Windows virtual-key codes; extend the map (and add gamepad handling through
     *  nativeGamepad) as the game needs. */
    @Override public boolean dispatchKeyEvent(KeyEvent event) {
        if (overlay != null && overlay.key(event)) return true;
        return gameKey(event) || super.dispatchKeyEvent(event);
    }

    private boolean gameKey(KeyEvent event) {
        if (started && isGamepad(event.getSource())) {
            if (touchPad != null) touchPad.padUsed(event.getDeviceId());
            if (padButton(event.getKeyCode(), event.getAction() == KeyEvent.ACTION_DOWN)) {
                sendPad();
                return true;
            }
        }
        int vk = virtualKey(event.getKeyCode());
        if (vk != 0 && started) {
            boolean down = event.getAction() == KeyEvent.ACTION_DOWN;
            keysDown.set(vk, down);
            nativeKey(vk, down);
            return true;
        }
        return false;
    }

    /** Lets go of everything the player holds: what is lifted while the menu is open never reaches the game. */
    private void releaseInput() {
        for (int vk = keysDown.nextSetBit(0); vk >= 0; vk = keysDown.nextSetBit(vk + 1)) nativeKey(vk, false);
        keysDown.clear();
        nativePointer(pointerX, pointerY, 0);
        padButtons = padLeftTrigger = padRightTrigger = padLx = padLy = padRx = padRy = 0;
        sendPad();
    }

    /* A physical gamepad is the game's XInput pad: wButtons bits, triggers 0-255, sticks -32768..32767 with up
       positive (android-win32-d3d9-host, nativeGamepad). */
    private int padButtons, padLeftTrigger, padRightTrigger, padLx, padLy, padRx, padRy;
    /* The on-screen pad's controller 0 (TouchPad.Host.pad) and the last pointer position it sent. */
    private boolean touchActive;
    private int touchButtons, touchLeftTrigger, touchRightTrigger, touchLx, touchLy, touchRx, touchRy;
    private float pointerX, pointerY;
    private boolean padSeen;
    private final BitSet keysDown = new BitSet();

    private static boolean isGamepad(int source) {
        return (source & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD
            || (source & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK;
    }

    private boolean padButton(int keyCode, boolean down) {
        int bit;
        switch (keyCode) {
            case KeyEvent.KEYCODE_DPAD_UP: bit = 0x0001; break;
            case KeyEvent.KEYCODE_DPAD_DOWN: bit = 0x0002; break;
            case KeyEvent.KEYCODE_DPAD_LEFT: bit = 0x0004; break;
            case KeyEvent.KEYCODE_DPAD_RIGHT: bit = 0x0008; break;
            case KeyEvent.KEYCODE_BUTTON_START: bit = 0x0010; break;
            case KeyEvent.KEYCODE_BUTTON_SELECT: bit = 0x0020; break;
            case KeyEvent.KEYCODE_BUTTON_THUMBL: bit = 0x0040; break;
            case KeyEvent.KEYCODE_BUTTON_THUMBR: bit = 0x0080; break;
            case KeyEvent.KEYCODE_BUTTON_L1: bit = 0x0100; break;
            case KeyEvent.KEYCODE_BUTTON_R1: bit = 0x0200; break;
            case KeyEvent.KEYCODE_BUTTON_A: bit = 0x1000; break;
            case KeyEvent.KEYCODE_BUTTON_B: bit = 0x2000; break;
            case KeyEvent.KEYCODE_BUTTON_X: bit = 0x4000; break;
            case KeyEvent.KEYCODE_BUTTON_Y: bit = 0x8000; break;
            case KeyEvent.KEYCODE_BUTTON_L2: padLeftTrigger = down ? 255 : 0; padSeen = true; return true;
            case KeyEvent.KEYCODE_BUTTON_R2: padRightTrigger = down ? 255 : 0; padSeen = true; return true;
            default: return false;
        }
        padButtons = down ? padButtons | bit : padButtons & ~bit;
        padSeen = true;
        return true;
    }

    private static int axis(MotionEvent event, int axis, boolean invert) {
        float value = event.getAxisValue(axis);
        return Math.round((invert ? -value : value) * 32767f);
    }

    private static int trigger(MotionEvent event, int axis) {
        return Math.round(Math.max(0f, Math.min(1f, event.getAxisValue(axis))) * 255f);
    }

    @Override public boolean dispatchGenericMotionEvent(MotionEvent event) {
        if (overlay != null && overlay.motion(event)) return true;
        if (started && event.getAction() == MotionEvent.ACTION_MOVE && isGamepad(event.getSource())) {
            if (touchPad != null) touchPad.padUsed(event.getDeviceId());
            padLx = axis(event, MotionEvent.AXIS_X, false);
            padLy = axis(event, MotionEvent.AXIS_Y, true);
            padRx = axis(event, MotionEvent.AXIS_Z, false);
            padRy = axis(event, MotionEvent.AXIS_RZ, true);
            padLeftTrigger = Math.max(trigger(event, MotionEvent.AXIS_LTRIGGER), trigger(event, MotionEvent.AXIS_BRAKE));
            padRightTrigger = Math.max(trigger(event, MotionEvent.AXIS_RTRIGGER), trigger(event, MotionEvent.AXIS_GAS));
            float hatX = event.getAxisValue(MotionEvent.AXIS_HAT_X), hatY = event.getAxisValue(MotionEvent.AXIS_HAT_Y);
            padButtons = (padButtons & ~0x000F) | (hatY < -0.5f ? 1 : 0) | (hatY > 0.5f ? 2 : 0) | (hatX < -0.5f ? 4 : 0) | (hatX > 0.5f ? 8 : 0);
            padSeen = true;
            sendPad();
            return true;
        }
        return super.dispatchGenericMotionEvent(event);
    }

    /** Controller 0: the on-screen pad while it is active, else the physical gamepad. */
    private void sendPad() {
        if (!started) return;
        if (touchActive) {
            nativeGamepad(true, touchButtons, touchLeftTrigger, touchRightTrigger, touchLx, touchLy, touchRx, touchRy);
        } else {
            nativeGamepad(padSeen, padButtons, padLeftTrigger, padRightTrigger, padLx, padLy, padRx, padRy);
        }
    }

    private static int virtualKey(int keyCode) {
        switch (keyCode) {
            case KeyEvent.KEYCODE_ESCAPE: case KeyEvent.KEYCODE_BACK: return 0x1B;
            case KeyEvent.KEYCODE_ENTER: return 0x0D;
            case KeyEvent.KEYCODE_SPACE: return 0x20;
            case KeyEvent.KEYCODE_DPAD_LEFT: return 0x25;
            case KeyEvent.KEYCODE_DPAD_UP: return 0x26;
            case KeyEvent.KEYCODE_DPAD_RIGHT: return 0x27;
            case KeyEvent.KEYCODE_DPAD_DOWN: return 0x28;
            default:
                if (keyCode >= KeyEvent.KEYCODE_A && keyCode <= KeyEvent.KEYCODE_Z) return 'A' + keyCode - KeyEvent.KEYCODE_A;
                if (keyCode >= KeyEvent.KEYCODE_0 && keyCode <= KeyEvent.KEYCODE_9) return '0' + keyCode - KeyEvent.KEYCODE_0;
                return 0;
        }
    }
}
