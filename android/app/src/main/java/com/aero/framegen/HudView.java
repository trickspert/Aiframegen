package com.aero.framegen;

import android.content.Context;
import android.content.Intent;
import android.graphics.Color;
import android.view.Gravity;
import android.view.HapticFeedbackConstants;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewConfiguration;
import android.view.WindowManager;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.util.Locale;

/**
 * The in-game HUD: a small touchable window above the (touch-through) frame overlay.
 *
 *   pill  (default)  live dot + "60 → 120 fps · 50 %". Tap: expand. Drag: move. Long-press: hide.
 *   panel            glass card with the numbers, the active mode and quick toggles
 *                    (pause, Hyper Realistic, AI realism −/+, hide).
 *   dot              hidden: a faint 14 dp dot on the screen edge. Tap: back to the pill.
 *
 * Mode and position are remembered. Only this small window takes touches; the game
 * gets everything else.
 */
final class HudView extends FrameLayout {
    static final int PILL = 0, PANEL = 1, DOT = 2;

    private final WindowManager wm;
    private final WindowManager.LayoutParams lp;
    private int mode;
    private final LinearLayout pill, panel;
    private final View dot;
    private final TextView pillDot, pillText, pTitle, pFps, pGen, pLag, pMode, pWarn, bPause, bHyper, bNeural;
    private float downX, downY;
    private int startX, startY;
    private boolean dragging, longPressed;
    private final Runnable longPress = () -> {
        longPressed = true;
        performHapticFeedback(HapticFeedbackConstants.LONG_PRESS);
        setMode(DOT);
    };

    HudView(Context c, WindowManager wm, WindowManager.LayoutParams lp) {
        super(c);
        this.wm = wm;
        this.lp = lp;
        int pad = Ui.dp(c, 10);

        pill = Ui.row(c);
        pill.setBackground(Ui.glass(c, 18, Ui.CARD_STROKE));
        pill.setPadding(Ui.dp(c, 12), Ui.dp(c, 7), Ui.dp(c, 14), Ui.dp(c, 7));
        pillDot = Ui.text(c, "●", 10, Ui.GREEN, null);
        pill.addView(pillDot);
        pillText = Ui.text(c, "AERO", 12, Ui.TEXT, Ui.MEDIUM);
        pillText.setPadding(Ui.dp(c, 8), 0, 0, 0);
        pill.addView(pillText);
        addView(pill, new LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.WRAP_CONTENT));

        panel = new LinearLayout(c);
        panel.setOrientation(LinearLayout.VERTICAL);
        panel.setBackground(Ui.glass(c, 22, 0x55A78BFA));
        panel.setPadding(Ui.dp(c, 16), Ui.dp(c, 14), Ui.dp(c, 16), Ui.dp(c, 14));
        LinearLayout head = Ui.row(c);
        pTitle = Ui.text(c, "AERO", 13, Ui.CYAN, Ui.LIGHT);
        pTitle.setLetterSpacing(0.35f);
        head.addView(pTitle, Ui.weight(1));
        TextView collapse = Ui.text(c, "—", 16, Ui.SUB, null);
        collapse.setPadding(pad, 0, 0, 0);
        collapse.setOnClickListener(v -> setMode(PILL));
        head.addView(collapse);
        panel.addView(head);
        LinearLayout nums = Ui.row(c);
        nums.setPadding(0, Ui.dp(c, 10), 0, 0);
        pFps = stat(nums, "fps");
        pGen = stat(nums, "generated");
        pLag = stat(nums, "added lag");
        panel.addView(nums);
        pMode = Ui.text(c, "", 11, Ui.SUB, null);
        pMode.setPadding(0, Ui.dp(c, 8), 0, 0);
        panel.addView(pMode);
        pWarn = Ui.text(c, "", 11, Ui.RED, Ui.MEDIUM);
        pWarn.setVisibility(GONE);
        panel.addView(pWarn);
        LinearLayout btns = Ui.row(c);
        btns.setPadding(0, Ui.dp(c, 10), 0, 0);
        bPause = chip(btns, "Pause", v -> {
            getContext().startService(new Intent(getContext(), CaptureService.class).setAction(CaptureService.ACTION_TOGGLE));
            postDelayed(this::refresh, 150);
        });
        bHyper = chip(btns, "Hyper", v -> {
            boolean on = !Prefs.hyperRealistic(getContext());
            Prefs.get(getContext()).edit().putInt(Prefs.PASSES, on ? 4 : 1).putInt(Prefs.UPSCALER, on ? 1 : 0)
                    .putInt(Prefs.LOOK, on ? 4 : 0).putInt(Prefs.NEURAL, on ? 80 : 0).apply();
            Engine.applyOptions(getContext());
            refresh();
        });
        bNeural = chip(btns, "AI 0%", v -> {
            int n = Prefs.neural(getContext());
            n = n >= 100 ? 0 : Math.min(100, n + 20);
            Prefs.get(getContext()).edit().putInt(Prefs.NEURAL, n).apply();
            Engine.applyOptions(getContext());
            refresh();
        });
        chip(btns, "Hide", v -> setMode(DOT));
        panel.addView(btns);
        addView(panel, new LayoutParams(Ui.dp(c, 280), LayoutParams.WRAP_CONTENT));

        dot = new View(c);
        dot.setBackground(Ui.rounded(0x8067E8F9, Ui.dp(c, 7), 0x55FFFFFF, Ui.dp(c, 1)));
        addView(dot, new LayoutParams(Ui.dp(c, 14), Ui.dp(c, 14)));

        mode = Prefs.get(c).getInt("hud_mode", PILL);
        lp.x = Prefs.get(c).getInt("hud_x", Ui.dp(c, 16));
        lp.y = Prefs.get(c).getInt("hud_y", Ui.dp(c, 40));
        applyMode();
    }

    private TextView stat(LinearLayout parent, String caption) {
        Context c = getContext();
        LinearLayout box = new LinearLayout(c);
        box.setOrientation(LinearLayout.VERTICAL);
        TextView v = Ui.text(c, "--", 20, Ui.TEXT, Ui.LIGHT);
        box.addView(v);
        box.addView(Ui.text(c, caption, 10, Ui.SUB, null));
        parent.addView(box, Ui.weight(1));
        return v;
    }

    private TextView chip(LinearLayout parent, String label, View.OnClickListener l) {
        Context c = getContext();
        TextView t = Ui.text(c, label, 11, Ui.TEXT, Ui.MEDIUM);
        t.setGravity(Gravity.CENTER);
        t.setPadding(Ui.dp(c, 8), Ui.dp(c, 7), Ui.dp(c, 8), Ui.dp(c, 7));
        t.setBackground(Ui.ripple(Ui.rounded(0x1FFFFFFF, Ui.dp(c, 14), 0, 0)));
        t.setOnClickListener(v -> {
            v.performHapticFeedback(HapticFeedbackConstants.CLOCK_TICK);
            l.onClick(v);
        });
        LinearLayout.LayoutParams p = Ui.weight(1);
        if (parent.getChildCount() > 0) p.setMarginStart(Ui.dp(c, 6));
        parent.addView(t, p);
        return t;
    }

    void setMode(int m) {
        mode = m;
        Prefs.get(getContext()).edit().putInt("hud_mode", m).apply();
        applyMode();
        refresh();
    }

    private void applyMode() {
        pill.setVisibility(mode == PILL ? VISIBLE : GONE);
        panel.setVisibility(mode == PANEL ? VISIBLE : GONE);
        dot.setVisibility(mode == DOT ? VISIBLE : GONE);
        setAlpha(mode == DOT ? 0.6f : 1f);
        if (isAttachedToWindow()) wm.updateViewLayout(this, lp);
    }

    /** Called twice a second by the overlay service. */
    void refresh() {
        float[] m = Engine.metrics();
        boolean live = m != null && m.length > 11 && m[11] > 0.5f;
        boolean loop = m != null && m.length > 12 && m[12] > 0.5f;
        boolean paused = !Prefs.enabled(getContext());
        int dotColor = loop ? Ui.RED : paused ? Ui.AMBER : live ? Ui.GREEN : Ui.SUB;
        pillDot.setTextColor(dotColor);
        if (loop) {
            pillText.setText("Capture loop · restart with “A single app”");
        } else if (live) {
            float shown = m[1] * (m[3] + m[4]) / 100f;
            pillText.setText(String.format(Locale.US, "%.0f → %.0f fps · %.0f%%", m[0], paused ? m[0] : shown, m[3]));
        } else {
            pillText.setText(paused ? "AERO · paused" : "AERO · starting");
        }
        if (mode != PANEL) return;
        pFps.setText(live ? String.format(Locale.US, "%.0f→%.0f", m[0], m[1] * (m[3] + m[4]) / 100f) : "--");
        pGen.setText(live ? Math.round(m[3]) + "%" : "--");
        pLag.setText(live ? Math.round(m[8]) + " ms" : "--");
        String[] passes = {"Fast", "Balanced", "Quality", "Hyper", "AI"};
        String[] looks = {"", " · Natural", " · Vivid", " · Cinema", " · Photoreal"};
        Context c = getContext();
        String s = passes[Math.max(0, Math.min(4, Prefs.passes(c)))] + (Prefs.upscaler(c) == 1 ? " · Aero SR" : "")
                + looks[Math.max(0, Math.min(4, Prefs.look(c)))] + (Prefs.neural(c) > 0 ? " · AI realism " + Prefs.neural(c) + "%" : "");
        pMode.setText(s);
        pWarn.setVisibility(loop ? VISIBLE : GONE);
        pWarn.setText("Aero is recording its own overlay. Stop, start again and choose “A single app” → your game.");
        bPause.setText(paused ? "Resume" : "Pause");
        boolean hyper = Prefs.hyperRealistic(c);
        bHyper.setTextColor(hyper ? Color.BLACK : Ui.TEXT);
        bHyper.setBackground(Ui.ripple(hyper ? Ui.gradient(Ui.dp(c, 14), Ui.CYAN, Ui.VIOLET)
                                             : Ui.rounded(0x1FFFFFFF, Ui.dp(c, 14), 0, 0)));
        bNeural.setText("AI " + Prefs.neural(c) + "%");
    }

    // Drag anywhere on the HUD to move it; a short tap changes mode.
    @Override
    public boolean onInterceptTouchEvent(MotionEvent e) {
        if (mode == PANEL && e.getActionMasked() != MotionEvent.ACTION_MOVE) {
            // Let the panel's buttons work; drags still move the window (handled below on MOVE).
            if (e.getActionMasked() == MotionEvent.ACTION_DOWN) startDrag(e);
            return false;
        }
        return true;
    }

    private void startDrag(MotionEvent e) {
        downX = e.getRawX();
        downY = e.getRawY();
        startX = lp.x;
        startY = lp.y;
        dragging = false;
        longPressed = false;
    }

    @Override
    public boolean onTouchEvent(MotionEvent e) {
        int slop = ViewConfiguration.get(getContext()).getScaledTouchSlop();
        switch (e.getActionMasked()) {
            case MotionEvent.ACTION_DOWN:
                startDrag(e);
                if (mode == PILL) postDelayed(longPress, ViewConfiguration.getLongPressTimeout());
                return true;
            case MotionEvent.ACTION_MOVE: {
                float dx = e.getRawX() - downX, dy = e.getRawY() - downY;
                if (!dragging && Math.hypot(dx, dy) > slop) {
                    dragging = true;
                    removeCallbacks(longPress);
                }
                if (dragging) {
                    lp.x = Math.max(0, startX + Math.round(dx));
                    lp.y = Math.max(0, startY + Math.round(dy));
                    wm.updateViewLayout(this, lp);
                }
                return true;
            }
            case MotionEvent.ACTION_UP:
                removeCallbacks(longPress);
                if (dragging) {
                    Prefs.get(getContext()).edit().putInt("hud_x", lp.x).putInt("hud_y", lp.y).apply();
                } else if (!longPressed && mode != PANEL) {
                    performHapticFeedback(HapticFeedbackConstants.CLOCK_TICK);
                    setMode(mode == PILL ? PANEL : PILL);
                }
                return true;
            case MotionEvent.ACTION_CANCEL:
                removeCallbacks(longPress);
                return true;
        }
        return super.onTouchEvent(e);
    }
}
