package com.aero.framegen;

import android.accessibilityservice.AccessibilityService;
import android.graphics.PixelFormat;
import android.hardware.display.DisplayManager;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;
import android.view.Display;
import android.view.Gravity;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.WindowManager;
import android.view.accessibility.AccessibilityEvent;
import android.widget.FrameLayout;

/**
 * Hosts the full-screen output window. An accessibility overlay is used
 * because Android treats it as a trusted window: with FLAG_NOT_TOUCHABLE,
 * touches pass straight through to the game underneath (plain app overlays
 * are blocked from doing that since Android 12 unless nearly transparent).
 * It also tells us which app is in front, so the overlay only appears over games.
 */
public class OverlayService extends AccessibilityService implements Engine.Listener {
    private static final String TAG = "AeroFG";
    static volatile String lastForegroundPkg;
    static volatile boolean connected;

    private final Handler main = new Handler(Looper.getMainLooper());
    private WindowManager wm;
    private FrameLayout root;
    private HudView hud;
    private boolean shown;

    private final Runnable statsTick = new Runnable() {
        @Override
        public void run() {
            if (hud != null && shown) {
                hud.refresh();
                main.postDelayed(this, 500);
            }
        }
    };

    @Override
    protected void onServiceConnected() {
        wm = (WindowManager) getSystemService(WINDOW_SERVICE);
        connected = true;
        Engine.addListener(this);
        update();
    }

    @Override
    public void onAccessibilityEvent(AccessibilityEvent e) {
        if (e.getEventType() != AccessibilityEvent.TYPE_WINDOW_STATE_CHANGED || e.getPackageName() == null) return;
        String pkg = e.getPackageName().toString();
        // Shade, IME and our own windows do not change which game is in front.
        if (pkg.equals("com.android.systemui") || pkg.equals(getPackageName()) || pkg.contains("inputmethod")
                || pkg.contains(".keyboard")) return;
        if (!pkg.equals(lastForegroundPkg)) {
            lastForegroundPkg = pkg;
            update();
        }
    }

    @Override
    public void onEngineStateChanged() {
        main.post(this::update);
    }

    private void update() {
        boolean want = Engine.running() && GameProfiles.isTarget(this, lastForegroundPkg);
        if (want && !shown) show();
        else if (!want && shown) hide();
    }

    private void show() {
        WindowManager.LayoutParams lp = new WindowManager.LayoutParams(
                WindowManager.LayoutParams.MATCH_PARENT, WindowManager.LayoutParams.MATCH_PARENT,
                WindowManager.LayoutParams.TYPE_ACCESSIBILITY_OVERLAY,
                WindowManager.LayoutParams.FLAG_NOT_TOUCHABLE | WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE
                        | WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN | WindowManager.LayoutParams.FLAG_LAYOUT_NO_LIMITS
                        | WindowManager.LayoutParams.FLAG_HARDWARE_ACCELERATED,
                PixelFormat.TRANSLUCENT);
        lp.gravity = Gravity.TOP | Gravity.START;
        if (Build.VERSION.SDK_INT >= 30)
            lp.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_ALWAYS;
        else
            lp.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
        if (Prefs.touchSafe(this)) lp.alpha = 0.8f;  // fallback if a ROM still blocks touches
        // Ask for the high refresh mode itself. Our window is the top-most one, so
        // the window manager takes its preference before the game's (which may ask for 60).
        lp.preferredRefreshRate = Prefs.refresh(this);
        Display.Mode mode = bestMode(Prefs.refresh(this));
        if (mode != null) {
            lp.preferredDisplayModeId = mode.getModeId();
            Log.i(TAG, "requesting display mode " + mode.getModeId() + " (" + mode.getRefreshRate() + " Hz)");
        }

        root = new FrameLayout(this);
        SurfaceView sv = new SurfaceView(this);
        sv.setZOrderOnTop(true);
        sv.getHolder().setFormat(PixelFormat.TRANSLUCENT);
        sv.getHolder().addCallback(new SurfaceHolder.Callback() {
            @Override
            public void surfaceCreated(SurfaceHolder h) {
                if (!Engine.attachOutput(h.getSurface())) Log.e(TAG, "attach failed: " + Engine.lastError());
            }

            @Override
            public void surfaceChanged(SurfaceHolder h, int format, int w, int hh) {}

            @Override
            public void surfaceDestroyed(SurfaceHolder h) {
                Engine.detachOutput();
            }
        });
        root.addView(sv, new FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT));
        try {
            wm.addView(root, lp);
            shown = true;
            if (Prefs.stats(this)) showHud();
            main.post(statsTick);
            Log.i(TAG, "overlay shown over " + lastForegroundPkg);
        } catch (RuntimeException ex) {
            Log.e(TAG, "addView failed", ex);
            root = null;
        }
    }

    /** Small touchable window above the frame overlay (the overlay itself never takes touches). */
    private void showHud() {
        WindowManager.LayoutParams hl = new WindowManager.LayoutParams(
                WindowManager.LayoutParams.WRAP_CONTENT, WindowManager.LayoutParams.WRAP_CONTENT,
                WindowManager.LayoutParams.TYPE_ACCESSIBILITY_OVERLAY,
                WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE | WindowManager.LayoutParams.FLAG_LAYOUT_NO_LIMITS
                        | WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN | WindowManager.LayoutParams.FLAG_HARDWARE_ACCELERATED,
                PixelFormat.TRANSLUCENT);
        hl.gravity = Gravity.TOP | Gravity.START;
        if (Build.VERSION.SDK_INT >= 30)
            hl.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_ALWAYS;
        hud = new HudView(this, wm, hl);
        try {
            wm.addView(hud, hl);
        } catch (RuntimeException ex) {
            Log.e(TAG, "HUD addView failed", ex);
            hud = null;
        }
    }

    private Display defaultDisplay() {
        DisplayManager dm = (DisplayManager) getSystemService(DISPLAY_SERVICE);
        return dm != null ? dm.getDisplay(Display.DEFAULT_DISPLAY) : null;
    }

    /** Highest refresh mode <= target at the current resolution (else the lowest above it). */
    private Display.Mode bestMode(float target) {
        Display d = defaultDisplay();
        if (d == null) return null;
        Display.Mode cur = d.getMode(), best = null;
        for (Display.Mode m : d.getSupportedModes()) {
            if (m.getPhysicalWidth() != cur.getPhysicalWidth() || m.getPhysicalHeight() != cur.getPhysicalHeight()) continue;
            float r = m.getRefreshRate();
            if (best == null) { best = m; continue; }
            float b = best.getRefreshRate();
            boolean rOk = r <= target + 1, bOk = b <= target + 1;
            if ((rOk && !bOk) || (rOk && r > b) || (!rOk && !bOk && r < b)) best = m;
        }
        return best;
    }

    private void hide() {
        Engine.detachOutput();
        if (root != null) {
            try {
                wm.removeView(root);
            } catch (RuntimeException ignored) {
            }
        }
        root = null;
        if (hud != null) {
            try {
                wm.removeView(hud);
            } catch (RuntimeException ignored) {
            }
        }
        hud = null;
        shown = false;
        main.removeCallbacks(statsTick);
    }

    @Override
    public void onInterrupt() {}

    @Override
    public void onDestroy() {
        connected = false;
        Engine.removeListener(this);
        hide();
        super.onDestroy();
    }
}
