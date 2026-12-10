package com.aero.framegen;

import android.content.Context;
import android.graphics.BlurMaskFilter;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.RectF;
import android.view.MotionEvent;
import android.view.View;

/**
 * Interactive before/after. Two lanes run the same motion: the top one only
 * updates at the chosen game frame rate, the bottom one at the screen's rate
 * (what frame generation fills in). Tap toggles slow motion so the steps are
 * easy to see; drag sideways to change the speed.
 */
final class DemoView extends View {
    private final Paint lane = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint orb = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint halo = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint label = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint tick = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final RectF rr = new RectF();
    private float gameFps = 30f, screenHz = 120f, speed = 0.55f;  // speed: lane widths per second
    private boolean slow;
    private double simTime;
    private long last;
    private float dragX = Float.NaN, dragSpeed0;

    DemoView(Context c) {
        super(c);
        lane.setColor(0xFF10131B);
        halo.setMaskFilter(new BlurMaskFilter(Ui.dp(c, 10), BlurMaskFilter.Blur.NORMAL));
        label.setTypeface(Ui.MEDIUM);
        label.setTextSize(Ui.dp(c, 12));
        tick.setColor(0xFF20263A);
        setLayerType(LAYER_TYPE_SOFTWARE, null);
        setClickable(true);
    }

    void setGameFps(float fps) { gameFps = Math.max(5f, fps); }
    void setScreenHz(float hz) { screenHz = Math.max(30f, hz); }
    float gameFps() { return gameFps; }

    @Override
    protected void onMeasure(int w, int h) {
        int width = MeasureSpec.getSize(w);
        setMeasuredDimension(width, Ui.dp(getContext(), 170));
    }

    @Override
    public boolean onTouchEvent(MotionEvent e) {
        switch (e.getAction()) {
            case MotionEvent.ACTION_DOWN:
                dragX = e.getX();
                dragSpeed0 = speed;
                return true;
            case MotionEvent.ACTION_MOVE:
                if (!Float.isNaN(dragX)) speed = Math.max(0.15f, Math.min(1.6f, dragSpeed0 + (e.getX() - dragX) / getWidth()));
                return true;
            case MotionEvent.ACTION_UP:
                if (!Float.isNaN(dragX) && Math.abs(e.getX() - dragX) < Ui.dp(getContext(), 8)) {
                    slow = !slow;
                    performClick();
                }
                dragX = Float.NaN;
                return true;
            default:
                return super.onTouchEvent(e);
        }
    }

    @Override
    public boolean performClick() { return super.performClick(); }

    @Override
    protected void onAttachedToWindow() {
        super.onAttachedToWindow();
        last = 0;
        postInvalidateOnAnimation();
    }

    /** Position along the lane (0..1, wrapping) at time s. */
    private float pos(double s) {
        double p = (s * speed) % 1.0;
        return (float) (p < 0 ? p + 1 : p);
    }

    @Override
    protected void onDraw(Canvas c) {
        long now = System.nanoTime();
        double dt = last == 0 ? 0 : Math.min(0.05, (now - last) * 1e-9);
        last = now;
        simTime += dt * (slow ? 0.2 : 1.0);

        float w = getWidth(), h = getHeight(), pad = Ui.dp(getContext(), 6);
        float laneH = (h - pad * 3) / 2f;
        double stepped = Math.floor(simTime * gameFps) / gameFps;  // what the game alone shows
        // The smooth lane is quantised to the screen refresh (what you'd actually see).
        double smooth = Math.floor(simTime * screenHz) / screenHz;
        drawLane(c, pad, pad, w - 2 * pad, laneH, stepped, 1.0 / gameFps, Ui.SUB,
                "Game alone · " + Math.round(gameFps) + " fps");
        drawLane(c, pad, pad * 2 + laneH, w - 2 * pad, laneH, smooth, 1.0 / screenHz, Ui.CYAN,
                "With Aero · " + Math.round(Math.max(gameFps, screenHz)) + " fps" + (slow ? "   (slow motion)" : ""));
        postInvalidateOnAnimation();
    }

    private void drawLane(Canvas c, float x, float y, float w, float h, double t, double frame, int color, String text) {
        rr.set(x, y, x + w, y + h);
        float rad = Ui.dp(getContext(), 14);
        c.drawRoundRect(rr, rad, rad, lane);
        float cy = y + h * 0.62f, r = h * 0.16f;
        float x0 = x + r * 2, span = w - r * 4;
        for (int i = 0; i <= 10; ++i) c.drawCircle(x0 + span * i / 10f, cy, Ui.dp(getContext(), 1.5f), tick);
        // Trail: previous shown positions, fading out.
        for (int k = 6; k >= 1; --k) {
            float p = pos(t - k * frame);
            float a = (1f - k / 7f) * 0.35f;
            orb.setColor(color);
            orb.setAlpha(Math.round(255 * a));
            c.drawCircle(x0 + span * p, cy, r * (1f - k * 0.06f), orb);
        }
        float p = pos(t);
        float px = x0 + span * p;
        halo.setColor(color);
        halo.setAlpha(150);
        c.drawCircle(px, cy, r * 1.4f, halo);
        orb.setColor(color);
        orb.setAlpha(255);
        c.drawCircle(px, cy, r, orb);
        label.setColor(color == Ui.SUB ? Ui.SUB : Ui.TEXT);
        c.drawText(text, x + Ui.dp(getContext(), 12), y + Ui.dp(getContext(), 18), label);
    }
}
