package com.aero.framegen;

import android.content.Context;
import android.graphics.BlurMaskFilter;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.RectF;
import android.graphics.SweepGradient;
import android.view.HapticFeedbackConstants;
import android.view.MotionEvent;
import android.view.View;

/**
 * The big round start/stop control. Idle: dim ring. Running: a rotating
 * cyan-violet ring with a soft glow that breathes with the output frame rate.
 * Paused: amber ring.
 */
final class PowerButton extends View {
    enum State { IDLE, RUNNING, PAUSED }

    private final Paint ring = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint glow = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint label = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint sub = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint orbit = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint moon = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final RectF oval = new RectF();
    private State state = State.IDLE;
    private float angle, press, glowLevel;
    private String subText = "tap to start";
    private long lastFrame;

    PowerButton(Context c) {
        super(c);
        ring.setStyle(Paint.Style.STROKE);
        ring.setStrokeCap(Paint.Cap.ROUND);
        glow.setStyle(Paint.Style.STROKE);
        glow.setMaskFilter(new BlurMaskFilter(Ui.dp(c, 18), BlurMaskFilter.Blur.NORMAL));
        fill.setColor(0xD90A0D18);
        orbit.setStyle(Paint.Style.STROKE);
        orbit.setStrokeWidth(Ui.dp(c, 1));
        orbit.setColor(0x2EFFFFFF);
        moon.setColor(Ui.CYAN);
        moon.setMaskFilter(new BlurMaskFilter(Ui.dp(c, 4), BlurMaskFilter.Blur.SOLID));
        label.setColor(Ui.TEXT);
        label.setTypeface(Ui.LIGHT);
        label.setLetterSpacing(0.25f);
        label.setTextAlign(Paint.Align.CENTER);
        sub.setColor(Ui.SUB);
        sub.setTextAlign(Paint.Align.CENTER);
        setLayerType(LAYER_TYPE_SOFTWARE, null);  // BlurMaskFilter needs a software layer
        setClickable(true);
    }

    void setState(State s, String subtitle) {
        if (s != state || !subtitle.equals(subText)) {
            state = s;
            subText = subtitle;
            invalidate();
        }
    }

    @Override
    protected void onMeasure(int w, int h) {
        int size = Math.min(MeasureSpec.getSize(w), Ui.dp(getContext(), 230));
        setMeasuredDimension(size, size);
    }

    @Override
    public boolean onTouchEvent(MotionEvent e) {
        if (e.getAction() == MotionEvent.ACTION_DOWN) press = 1f;
        if (e.getAction() == MotionEvent.ACTION_UP) performHapticFeedback(HapticFeedbackConstants.CONFIRM);
        if (e.getAction() == MotionEvent.ACTION_UP || e.getAction() == MotionEvent.ACTION_CANCEL) press = 0f;
        invalidate();
        return super.onTouchEvent(e);
    }

    @Override
    protected void onDraw(Canvas c) {
        long now = System.nanoTime();
        float dt = lastFrame == 0 ? 0 : Math.min(0.05f, (now - lastFrame) * 1e-9f);
        lastFrame = now;
        float w = getWidth(), h = getHeight(), cx = w / 2f, cy = h / 2f;
        float stroke = Ui.dp(getContext(), 6);
        float r = Math.min(w, h) / 2f - Ui.dp(getContext(), 30);
        float scale = 1f - 0.04f * press;
        c.save();
        c.scale(scale, scale, cx, cy);

        boolean live = state == State.RUNNING;
        glowLevel += ((live ? 1f : 0f) - glowLevel) * Math.min(1f, dt * 4f);
        if (live) angle = (angle + dt * 120f) % 360f;

        c.drawCircle(cx, cy, r - stroke, fill);
        oval.set(cx - r, cy - r, cx + r, cy + r);
        int[] colors = state == State.PAUSED ? new int[] {Ui.AMBER, 0xFFF59E0B, Ui.AMBER}
                : state == State.RUNNING ? new int[] {Ui.CYAN, Ui.VIOLET, Ui.CYAN}
                : new int[] {Ui.DIM, 0xFF4B5468, Ui.DIM};
        SweepGradient sg = new SweepGradient(cx, cy, colors, null);
        android.graphics.Matrix m = new android.graphics.Matrix();
        m.setRotate(angle, cx, cy);
        sg.setLocalMatrix(m);
        if (glowLevel > 0.01f) {
            float breathe = 0.75f + 0.25f * (float) Math.sin(now * 1e-9 * 2.4);
            glow.setShader(sg);
            glow.setStrokeWidth(stroke * 1.6f);
            glow.setAlpha(Math.round(150 * glowLevel * breathe));
            c.drawArc(oval, 0, 360, false, glow);
        }
        ring.setShader(sg);
        ring.setStrokeWidth(stroke);
        c.drawArc(oval, 0, 360, false, ring);

        // Orbit with a small moon: the satellite circles while generation runs.
        float ro = r + Ui.dp(getContext(), 18);
        c.drawCircle(cx, cy, ro, orbit);
        double ma = Math.toRadians(live ? angle * 0.6 - 90 : -90);
        moon.setColor(state == State.PAUSED ? Ui.AMBER : live ? Ui.CYAN : Ui.SUB);
        c.drawCircle(cx + (float) Math.cos(ma) * ro, cy + (float) Math.sin(ma) * ro, Ui.dp(getContext(), 4), moon);
        label.setTextSize(r * 0.26f);
        sub.setTextSize(r * 0.12f);
        String text = state == State.RUNNING ? "ON" : state == State.PAUSED ? "PAUSED" : "START";
        c.drawText(text, cx, cy + r * 0.08f, label);
        c.drawText(subText, cx, cy + r * 0.36f, sub);
        c.restore();
        if (live || glowLevel > 0.01f || press > 0) postInvalidateOnAnimation();
    }
}
