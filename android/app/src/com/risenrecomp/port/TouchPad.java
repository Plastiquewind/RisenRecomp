package com.risenrecomp.port;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.view.Choreographer;
import android.view.HapticFeedbackConstants;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;

/** The on-screen Xbox 360 pad for Risen. Feeds XInput controller 0 through
 *  GameActivity.nativeGamepad. Shown when no physical gamepad is attached; the
 *  opacity is set by port.json's touch_controls_alpha.
 *
 *  Layout matches the Batman: Arkham City port: left floating move stick, right
 *  camera drag, face/shoulder/trigger/d-pad/Back/Start buttons in the same
 *  positions and style. A quick tap that is not a button clicks the mouse there
 *  (the game's menus accept it). */
final class TouchPad extends View {
    private static final int DPAD_UP = 0x0001, DPAD_DOWN = 0x0002, DPAD_LEFT = 0x0004, DPAD_RIGHT = 0x0008;
    private static final int START = 0x0010, BACK = 0x0020, LTHUMB = 0x0040, RTHUMB = 0x0080;
    private static final int LB = 0x0100, RB = 0x0200;
    private static final int A = 0x1000, B = 0x2000, X = 0x4000, Y = 0x8000;
    /** Pseudo-masks for the triggers, which XInput reports as axes. */
    private static final int LT = 0x10000, RT = 0x20000;

    private static final int KIND_STICK = 1, KIND_LOOK = 2, KIND_BUTTON = 3;
    /** Visibility mode from port.json's touch_controls option. */
    private static final int MODE_AUTO = 0, MODE_ALWAYS = 1, MODE_HIDDEN = 2;

    private static final class Button {
        final int mask;
        final String label;
        final int color;
        final boolean round;
        final boolean face;
        float x, y, w, h;
        Button(int mask, String label, int color, boolean round, boolean face) {
            this.mask = mask; this.label = label; this.color = color;
            this.round = round; this.face = face;
        }
        boolean hit(float px, float py, float slop) {
            if (round) {
                float dx = px - x, dy = py - y, r = w / 2 + slop;
                return dx * dx + dy * dy <= r * r;
            }
            return Math.abs(px - x) <= w / 2 + slop && Math.abs(py - y) <= h / 2 + slop;
        }
    }

    private final Button[] buttons = {
        new Button(A,          "A",     0xFF5DBB3A, true,  true),
        new Button(B,          "B",     0xFFE0453A, true,  true),
        new Button(X,          "X",     0xFF3C82E0, true,  true),
        new Button(Y,          "Y",     0xFFF0C030, true,  true),
        new Button(LT,         "LT",    0xFFE6E6E6, false, false),
        new Button(RT,         "RT",    0xFFE6E6E6, false, false),
        new Button(LB,         "LB",    0xFFE6E6E6, false, false),
        new Button(RB,         "RB",    0xFFE6E6E6, false, false),
        new Button(DPAD_UP,    "\u25B2", 0xFFE6E6E6, false, false),
        new Button(DPAD_DOWN,  "\u25BC", 0xFFE6E6E6, false, false),
        new Button(DPAD_LEFT,  "\u25C0", 0xFFE6E6E6, false, false),
        new Button(DPAD_RIGHT, "\u25B6", 0xFFE6E6E6, false, false),
        new Button(BACK,       "BACK",  0xFFE6E6E6, false, false),
        new Button(START,      "START", 0xFFE6E6E6, false, false),
        new Button(LTHUMB,     "LS",    0xFFE6E6E6, true,  false),
        new Button(RTHUMB,     "RS",    0xFFE6E6E6, true,  false),
    };

    private static final class Touch {
        int id = -1, kind, mask;
        float downX, downY, x, y, lastX, lastY;
        long downTime;
        boolean moved;
    }

    private final Touch[] touches = new Touch[10];
    private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final RectF rect = new RectF();
    private final Path path = new Path();
    private final Runnable onChange;
    private final int mode;

    private float alphaMul = 1f;

    private boolean shown;
    private boolean padInUse;
    private int padDevice = -1;

    private float unit;
    private float stickRadius, stickSplit, stickHomeX, stickHomeY;
    private float stickAnchorX, stickAnchorY;
    private boolean stickHeld;
    private float moveX, moveY;
    private float lookDX, lookDY, lookX, lookY;
    private boolean frameQueued;

    /** The hide/show toggle button: centre, half-size, and the finger tracking it. */
    private float toggleX, toggleY, toggleW, toggleH;
    private int toggleId = -1;
    private boolean userHidden;



    private final Choreographer.FrameCallback frame = new Choreographer.FrameCallback() {
        @Override public void doFrame(long time) { frameQueued = false; stepLook(); }
    };

    TouchPad(Context context, String option, int alphaPercent, Runnable onChange) {
        super(context);
        this.onChange = onChange;
        this.mode = "visible".equals(option) ? MODE_ALWAYS : "hidden".equals(option) ? MODE_HIDDEN : MODE_AUTO;
        for (int i = 0; i < touches.length; ++i) touches[i] = new Touch();
        paint.setTypeface(Typeface.create(Typeface.DEFAULT, Typeface.BOLD));
        paint.setTextAlign(Paint.Align.CENTER);
        setHapticFeedbackEnabled(true);
        setAlphaPercent(alphaPercent);
        padDevice = findGamepad();
        padInUse = padDevice >= 0;
        setVisibility(GONE);
    }

    void setAlphaPercent(int percent) {
        alphaMul = Math.max(10, Math.min(100, percent)) / 100f;
        invalidate();
    }

    /** The first gamepad Android lists, or -1: a device with gamepad or joystick sources and A/B keys. */
    static int findGamepad() {
        for (int id : InputDevice.getDeviceIds()) {
            if (isRealGamepad(InputDevice.getDevice(id))) return id;
        }
        return -1;
    }

    static boolean isRealGamepad(InputDevice device) {
        if (device == null) return false;
        int sources = device.getSources();
        boolean gamepad = (sources & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD;
        boolean joystick = (sources & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK;
        if (!gamepad && !joystick) return false;
        boolean[] has = device.hasKeys(KeyEvent.KEYCODE_BUTTON_A, KeyEvent.KEYCODE_BUTTON_B);
        return has[0] && has[1];
    }

    /** The game started: show the pad if there is no controller. */
    void start() { updateVisibility(); }

    /** The game paused: hide the pad and release its controller state. */
    void stop() { show(false); }

    /** True while the pad supplies controller 0. */
    boolean isActive() { return shown; }

    /** A physical controller was used: the pad hides. */
    void padUsed(int deviceId) {
        padDevice = deviceId;
        if (!padInUse) {
            padInUse = true;
            updateVisibility();
        }
    }

    /** A controller was connected: the pad hides. */
    void deviceAdded(int deviceId) {
        if (!isRealGamepad(InputDevice.getDevice(deviceId))) return;
        padDevice = deviceId;
        padInUse = true;
        updateVisibility();
    }

    /** A controller went away: the pad shows again if no other one is left. */
    void deviceRemoved(int deviceId) {
        if (deviceId != padDevice) return;
        padDevice = findGamepad();
        padInUse = padDevice >= 0;
        updateVisibility();
    }

    private int rawMask() {
        int mask = 0;
        for (Touch t : touches) if (t.id >= 0 && t.kind == KIND_BUTTON) mask |= t.mask;
        return mask;
    }
    int buttons() { return rawMask() & 0xFFFF; }
    int leftTrigger()  { return (rawMask() & LT) != 0 ? 255 : 0; }
    int rightTrigger() { return (rawMask() & RT) != 0 ? 255 : 0; }
    int leftX()  { return Math.round(clamp(moveX) * 32767f); }
    int leftY()  { return Math.round(clamp(moveY) * 32767f); }
    int rightX() { return Math.round(clamp(lookX) * 32767f); }
    int rightY() { return Math.round(clamp(lookY) * 32767f); }

    private void updateVisibility() {
        if (mode == MODE_ALWAYS) show(true);
        else if (mode == MODE_HIDDEN) show(false);
        else show(!padInUse);   /* MODE_AUTO: hide while a gamepad is connected */
    }

    private void show(boolean value) {
        if (shown == value) return;
        shown = value;
        if (!shown) { clearTouches(); userHidden = false; toggleId = -1; }
        setVisibility(shown ? VISIBLE : GONE);
        if (onChange != null) onChange.run();
        invalidate();
    }

    @Override protected void onSizeChanged(int w, int h, int oldw, int oldh) { layout(w, h); }

    private void layout(int w, int h) {
        unit = Math.min(w, h) / 400f;
        float u = unit;

        stickRadius = 52 * u;
        stickHomeX  = 115 * u;
        stickHomeY  = h - 110 * u;
        stickSplit  = w * 0.42f;

        float fx = w - 100 * u, fy = h - 110 * u, gap = 52 * u, face = 50 * u;
        place(A, fx,       fy + gap, face, face);
        place(B, fx + gap, fy,       face, face);
        place(X, fx - gap, fy,       face, face);
        place(Y, fx,       fy - gap, face, face);

        /* LT above LB on the left, RT above RB on the right — same as Arkham. */
        place(LT, 60 * u,       50 * u, 80 * u, 44 * u);
        place(LB, 155 * u,      44 * u, 80 * u, 32 * u);
        place(RT, w - 60 * u,   50 * u, 80 * u, 44 * u);
        place(RB, w - 155 * u,  44 * u, 80 * u, 32 * u);

        float dx = 80 * u, dy = 165 * u, d = 34 * u;
        place(DPAD_UP,    dx,     dy - d, d, d);
        place(DPAD_DOWN,  dx,     dy + d, d, d);
        place(DPAD_LEFT,  dx - d, dy,     d, d);
        place(DPAD_RIGHT, dx + d, dy,     d, d);

        place(BACK,  w / 2f - 50 * u, 24 * u, 70 * u, 26 * u);
        place(START, w / 2f + 50 * u, 24 * u, 70 * u, 26 * u);
        place(LTHUMB, 235 * u, h - 40 * u, 36 * u, 36 * u);
        place(RTHUMB, w - 230 * u, h - 40 * u, 36 * u, 36 * u);
        /* Toggle (hide/show): between LS and RS, bottom edge. */
        toggleX = w / 2f; toggleY = h - 13 * u; toggleW = 40 * u; toggleH = 18 * u;
    }

    private void place(int mask, float x, float y, float w, float h) {
        for (Button b : buttons) if (b.mask == mask) { b.x = x; b.y = y; b.w = w; b.h = h; return; }
    }

    private boolean toggleHit(float x, float y) {
        return Math.abs(x - toggleX) <= toggleW / 2 + 8 * unit
            && Math.abs(y - toggleY) <= toggleH / 2 + 8 * unit;
    }

    /** The hide/show button: a finger that lands and lifts on it switches the pad. */
    private boolean toggleTouch(MotionEvent event) {
        int action = event.getActionMasked(), index = event.getActionIndex();
        if ((action == MotionEvent.ACTION_DOWN || action == MotionEvent.ACTION_POINTER_DOWN)
                && toggleId < 0 && toggleHit(event.getX(index), event.getY(index))) {
            toggleId = event.getPointerId(index);
            performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY);
            return true;
        }
        if (toggleId < 0 || event.getPointerId(index) != toggleId)
            return action == MotionEvent.ACTION_MOVE && toggleId >= 0 && event.getPointerCount() == 1;
        if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_POINTER_UP) {
            toggleId = -1;
            if (toggleHit(event.getX(index), event.getY(index))) {
                userHidden = !userHidden;
                clearTouches();
                if (onChange != null) onChange.run();
            }
            return true;
        }
        if (action == MotionEvent.ACTION_CANCEL) { toggleId = -1; return true; }
        return action == MotionEvent.ACTION_MOVE && event.getPointerCount() == 1;
    }

    @Override protected void onDraw(Canvas canvas) {
        if (!shown) return;
        int alpha = Math.round(alphaMul * 255f);

        drawToggle(canvas, alpha);
        if (userHidden) return;

        int held = 0;
        for (Touch t : touches) if (t.id >= 0) held |= t.mask;

        /* Move stick: its anchor while held, home position otherwise. */
        float cx = stickHeld ? stickAnchorX : stickHomeX;
        float cy = stickHeld ? stickAnchorY : stickHomeY;
        paint.setStyle(Paint.Style.FILL);
        paint.setColor(applyAlpha(stickHeld ? 0x40FFFFFF : 0x24FFFFFF, alpha));
        canvas.drawCircle(cx, cy, stickRadius, paint);
        paint.setStyle(Paint.Style.STROKE);
        paint.setStrokeWidth(2 * unit);
        paint.setColor(applyAlpha(0x60FFFFFF, alpha));
        canvas.drawCircle(cx, cy, stickRadius, paint);
        paint.setStyle(Paint.Style.FILL);
        paint.setColor(applyAlpha(stickHeld ? 0xA0FFFFFF : 0x50FFFFFF, alpha));
        canvas.drawCircle(cx + moveX * stickRadius, cy - moveY * stickRadius, stickRadius * 0.45f, paint);

        for (Button b : buttons) drawButton(canvas, b, (held & b.mask) != 0, alpha);
    }

    /** Scales the alpha channel of a pre-multiplied ARGB color by alphaMul.
     *  The RGB channels are unchanged so colors look right at any opacity. */
    private static int applyAlpha(int color, int alpha) {
        int a = (color >>> 24) * alpha / 255;
        return (color & 0x00FFFFFF) | (a << 24);
    }

    /** The hide/show button: a rounded pill with a double chevron, same as Arkham. */
    private void drawToggle(Canvas canvas, int alpha) {
        boolean pressed = toggleId >= 0;
        rect.set(toggleX - toggleW / 2, toggleY - toggleH / 2, toggleX + toggleW / 2, toggleY + toggleH / 2);
        float radius = toggleH / 2;
        paint.setStyle(Paint.Style.FILL);
        paint.setColor(applyAlpha(pressed ? 0x90FFFFFF : 0x38000000, alpha));
        canvas.drawRoundRect(rect, radius, radius, paint);
        paint.setStyle(Paint.Style.STROKE);
        paint.setStrokeWidth(2 * unit);
        paint.setColor(applyAlpha(0x80FFFFFF, alpha));
        canvas.drawRoundRect(rect, radius, radius, paint);
        paint.setColor(applyAlpha(pressed ? 0xFFFFFFFF : 0xB0FFFFFF, alpha));
        paint.setStrokeWidth(2 * unit);
        paint.setStrokeCap(Paint.Cap.ROUND);
        paint.setStrokeJoin(Paint.Join.ROUND);
        float half = 6 * unit, rise = 2.5f * unit, gap = 4 * unit;
        float dir = userHidden ? -1 : 1;   /* down = hide, up = show */
        for (int k = 0; k < 2; ++k) {
            float tipY = toggleY + dir * (rise + (k == 0 ? -gap / 2 : gap / 2));
            float armY = tipY - dir * rise * 2;
            path.reset();
            path.moveTo(toggleX - half, armY);
            path.lineTo(toggleX,        tipY);
            path.lineTo(toggleX + half, armY);
            canvas.drawPath(path, paint);
        }
        paint.setStrokeCap(Paint.Cap.BUTT);
        paint.setStrokeJoin(Paint.Join.MITER);
    }

    private void drawButton(Canvas canvas, Button b, boolean pressed, int alpha) {        /* Arkham style: dark fill, colored border (face buttons keep the button color; others white). */
        int fill = pressed
            ? (b.face ? applyAlpha((b.color & 0x00FFFFFF) | 0xC0000000, alpha) : applyAlpha(0x90FFFFFF, alpha))
            : applyAlpha(0x38000000, alpha);
        paint.setStyle(Paint.Style.FILL);
        paint.setColor(fill);
        rect.set(b.x - b.w / 2, b.y - b.h / 2, b.x + b.w / 2, b.y + b.h / 2);
        if (b.round) canvas.drawCircle(b.x, b.y, b.w / 2, paint);
        else canvas.drawRoundRect(rect, 8 * unit, 8 * unit, paint);

        paint.setStyle(Paint.Style.STROKE);
        paint.setStrokeWidth(2 * unit);
        paint.setColor(b.face
            ? applyAlpha((b.color & 0x00FFFFFF) | 0xB0000000, alpha)
            : applyAlpha(0x80FFFFFF, alpha));
        if (b.round) canvas.drawCircle(b.x, b.y, b.w / 2, paint);
        else canvas.drawRoundRect(rect, 8 * unit, 8 * unit, paint);

        paint.setStyle(Paint.Style.FILL);
        paint.setColor(pressed ? applyAlpha(0xFFFFFFFF, alpha)
            : b.face ? applyAlpha((b.color & 0x00FFFFFF) | 0xD0000000, alpha)
            : applyAlpha(0xB0FFFFFF, alpha));
        float size = b.label.length() > 2 ? 11 * unit : b.face ? 24 * unit : 15 * unit;
        paint.setTextSize(size);
        canvas.drawText(b.label, b.x, b.y + size * 0.36f, paint);
    }

    @Override public boolean onTouchEvent(MotionEvent event) {
        int action = event.getActionMasked();
        int index  = event.getActionIndex();
        if (toggleTouch(event)) { invalidate(); return true; }
        if (userHidden) return true;
        switch (action) {
            case MotionEvent.ACTION_DOWN:
            case MotionEvent.ACTION_POINTER_DOWN:
                down(event.getPointerId(index), event.getX(index), event.getY(index), event.getEventTime());
                break;
            case MotionEvent.ACTION_MOVE:
                for (int i = 0; i < event.getPointerCount(); ++i)
                    move(event.getPointerId(i), event.getX(i), event.getY(i));
                break;
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_POINTER_UP:
                up(event.getPointerId(index), event.getEventTime(), action == MotionEvent.ACTION_UP);
                break;
            case MotionEvent.ACTION_CANCEL:
                clearTouches();
                break;
        }
        changed();
        return true;
    }

    /** A finger touched the screen while the pad is hidden. In auto mode the pad comes back, and the touch is
     *  spent on that (true); GameActivity sends touches to the mouse while the pad is hidden, so they never
     *  reach this view's onTouchEvent. */
    boolean wake() {
        if (mode != MODE_AUTO || !padInUse) return false;
        padInUse = false;
        updateVisibility();
        return true;
    }

    private void down(int id, float x, float y, long time) {
        if (!shown || userHidden) return;
        Touch t = slot(id);
        if (t == null) t = freeSlot();
        if (t == null) return;
        t.id = id;
        t.downX = t.lastX = t.x = x;
        t.downY = t.lastY = t.y = y;
        t.downTime = time;
        t.moved = false;
        t.mask  = 0;

        Button b = hitButton(x, y);
        if (b != null) {
            t.kind = KIND_BUTTON;
            t.mask = b.mask;
            performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY);
        } else if (x < stickSplit) {
            t.kind = KIND_STICK;
            stickAnchorX = x;
            stickAnchorY = y;
            stickHeld = true;
            moveX = moveY = 0;
        } else {
            t.kind = KIND_LOOK;
            lookDX = lookDY = 0;
        }
    }

    private void move(int id, float x, float y) {
        Touch t = slot(id);
        if (t == null || t.kind == 0) return;
        t.x = x; t.y = y;
        float density = getResources().getDisplayMetrics().density;
        if (Math.abs(x - t.downX) > 8f * density || Math.abs(y - t.downY) > 8f * density) t.moved = true;

        if (t.kind == KIND_BUTTON) {
            Button b = hitButton(x, y);
            t.mask = b != null ? b.mask : 0;
        } else if (t.kind == KIND_STICK) {
            float dx = x - stickAnchorX, dy = y - stickAnchorY;   /* screen-space delta */
            float len = (float) Math.hypot(dx, dy);
            /* Past the rim the stick follows the thumb so turning back answers at once. */
            if (len > stickRadius && len > 0.001f) {
                stickAnchorX += dx - dx / len * stickRadius;
                stickAnchorY += dy - dy / len * stickRadius;
                dx = x - stickAnchorX;
                dy = y - stickAnchorY;
                len = stickRadius;
            }
            moveX = len > 0 ?  dx / stickRadius : 0;
            moveY = len > 0 ? -dy / stickRadius : 0;   /* up positive: invert screen-y */
        } else if (t.kind == KIND_LOOK) {
            lookDX += x - t.lastX;
            lookDY += y - t.lastY;
            t.lastX = x;
            t.lastY = y;
            ensureFrame();
        }
    }

    private void up(int id, long time, boolean lastPointer) {
        Touch t = slot(id);
        if (t == null) return;
        if (t.kind == KIND_STICK) {
            moveX = moveY = 0;
            stickHeld = false;
        } else if (t.kind == KIND_LOOK) {
            ensureFrame();
        }
        /* A tap that did not hit a button clicks the menu under the finger. */
        if (t.kind != KIND_BUTTON && !t.moved && time - t.downTime < 350) {
            click(t.x, t.y);
        }
        t.id = -1; t.kind = 0; t.mask = 0;
        if (lastPointer) clearTouches();
    }

    private void clearTouches() {
        for (Touch t : touches) { t.id = -1; t.kind = 0; t.mask = 0; }
        moveX = moveY = 0;
        lookDX = lookDY = 0;
        stickHeld = false;
    }

    private void click(float x, float y) {
        float fx = x / Math.max(1, getWidth());
        float fy = y / Math.max(1, getHeight());
        GameActivity.nativePointer(fx, fy, 0);
        GameActivity.nativePointer(fx, fy, 1);
        GameActivity.nativePointer(fx, fy, 0);
    }

    private Button hitButton(float x, float y) {
        Button best = null;
        float bestDist = Float.MAX_VALUE;
        for (Button b : buttons) {
            float slop = 6 * unit;
            if (!b.hit(x, y, slop)) continue;
            float dx = x - b.x, dy = y - b.y, dist = dx * dx + dy * dy;
            if (dist < bestDist) { bestDist = dist; best = b; }
        }
        return best;
    }

    private Touch slot(int id) {
        for (Touch t : touches) if (t.id == id) return t;
        return null;
    }

    private Touch freeSlot() {
        for (Touch t : touches) if (t.id < 0) return t;
        return null;
    }

    private void changed() {
        if (onChange != null) onChange.run();
        invalidate();
    }

    private void ensureFrame() {
        if (frameQueued) return;
        frameQueued = true;
        Choreographer.getInstance().postFrameCallback(frame);
    }

    /** Camera stick from finger speed: about 3 units a frame turns at full tilt,
     *  matching the Arkham port's feel (lookDX/lookDY accumulated since last frame). */
    private void stepLook() {
        boolean looking = false;
        for (Touch t : touches) looking |= t.id >= 0 && t.kind == KIND_LOOK;
        float scale = 1f / (3 * unit);
        float targetX =  clamp(lookDX * scale);
        float targetY = -clamp(lookDY * scale);
        lookDX = lookDY = 0;
        float keep = looking ? 0.3f : 0.2f;
        lookX = lookX * keep + targetX * (1 - keep);
        lookY = lookY * keep + targetY * (1 - keep);
        if (Math.abs(lookX) < 0.01f) lookX = 0;
        if (Math.abs(lookY) < 0.01f) lookY = 0;
        changed();
        if (looking || lookX != 0 || lookY != 0) ensureFrame();
    }

    private static float clamp(float v) { return v > 1 ? 1 : v < -1 ? -1 : v; }
}
