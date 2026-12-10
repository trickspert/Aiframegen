package com.aero.framegen;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.LinearGradient;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;
import android.graphics.Shader;
import android.view.View;

/**
 * Live performance panel: two arc gauges (game fps -> what you see), a
 * stacked bar of what each refresh showed (generated / original / pass-through
 * / paused) and a short sparkline of the output frame rate. Values ease
 * towards their targets so the numbers glide instead of jumping.
 */
final class GaugeView extends View {
    private final Paint track = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint arc = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint big = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint small = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint seg = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint line = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final RectF r = new RectF();
    private final Path path = new Path();
    private final float[] history = new float[60];
    private int histLen;
    private float game, out, gen, real, pass, paused;  // displayed (eased)
    private float tGame, tOut, tGen, tReal, tPass, tPaused;  // targets
    private float maxHz = 120f;
    private boolean live;
    private long last;

    GaugeView(Context c) {
        super(c);
        track.setStyle(Paint.Style.STROKE);
        track.setStrokeCap(Paint.Cap.ROUND);
        track.setColor(0xFF20263A);
        arc.setStyle(Paint.Style.STROKE);
        arc.setStrokeCap(Paint.Cap.ROUND);
        big.setTypeface(Ui.BOLD);
        big.setColor(Ui.TEXT);
        big.setTextAlign(Paint.Align.CENTER);
        small.setColor(Ui.SUB);
        small.setTextAlign(Paint.Align.CENTER);
        line.setStyle(Paint.Style.STROKE);
        line.setStrokeWidth(Ui.dp(c, 2));
        line.setStrokeJoin(Paint.Join.ROUND);
    }

    /** m = Engine.metrics() layout, or null when stopped. */
    void update(float[] m, float targetHz) {
        maxHz = Math.max(60f, targetHz);
        live = m != null && m[11] > 0.5f;
        if (!live) {
            tGame = tOut = tGen = tReal = tPass = tPaused = 0;
        } else {
            tGame = m[0];
            tOut = m[1];
            tGen = m[3];
            tReal = m[4];
            tPass = m[5];
            tPaused = m[6];
            history[histLen % history.length] = m[1];
            histLen++;
        }
        invalidate();
    }

    @Override
    protected void onMeasure(int w, int h) {
        int width = MeasureSpec.getSize(w);
        setMeasuredDimension(width, Math.round(width * 0.62f));
    }

    private static float ease(float v, float target, float dt) { return v + (target - v) * Math.min(1f, dt * 6f); }

    @Override
    protected void onDraw(Canvas c) {
        long now = System.nanoTime();
        float dt = last == 0 ? 1f : Math.min(0.1f, (now - last) * 1e-9f);
        last = now;
        game = ease(game, tGame, dt);
        out = ease(out, tOut, dt);
        gen = ease(gen, tGen, dt);
        real = ease(real, tReal, dt);
        pass = ease(pass, tPass, dt);
        paused = ease(paused, tPaused, dt);

        float w = getWidth(), h = getHeight();
        float gaugeH = h * 0.66f;
        drawGauge(c, w * 0.27f, gaugeH * 0.56f, Math.min(w * 0.19f, gaugeH * 0.44f), game, "GAME", Ui.SUB, Ui.DIM);
        drawGauge(c, w * 0.70f, gaugeH * 0.52f, Math.min(w * 0.25f, gaugeH * 0.50f), out, "YOU SEE", Ui.CYAN, Ui.VIOLET);
        // arrow between gauges
        small.setTextSize(Ui.dp(getContext(), 22));
        small.setColor(live ? Ui.CYAN : Ui.DIM);
        c.drawText("➜", w * 0.475f, gaugeH * 0.58f, small);

        // stacked bar
        float bx = Ui.dp(getContext(), 4), bw = w - 2 * bx, by = gaugeH + Ui.dp(getContext(), 8), bh = Ui.dp(getContext(), 10);
        r.set(bx, by, bx + bw, by + bh);
        seg.setShader(null);
        seg.setColor(0xFF20263A);
        c.drawRoundRect(r, bh / 2, bh / 2, seg);
        float total = Math.max(1f, gen + real + pass + paused);
        float x = bx;
        float[] parts = {gen, real, pass, paused};
        int[] cols = {Ui.CYAN, Ui.VIOLET, Ui.GREEN, Ui.AMBER};
        c.save();
        path.reset();
        path.addRoundRect(r, bh / 2, bh / 2, Path.Direction.CW);
        c.clipPath(path);
        for (int i = 0; i < 4; ++i) {
            float pw = bw * parts[i] / total;
            seg.setColor(cols[i]);
            c.drawRect(x, by, x + pw, by + bh, seg);
            x += pw;
        }
        c.restore();
        // legend
        String[] names = {"generated", "original", "pass-through", "paused"};
        small.setTextSize(Ui.dp(getContext(), 11));
        small.setTextAlign(Paint.Align.LEFT);
        float lx = bx, ly = by + bh + Ui.dp(getContext(), 16);
        for (int i = 0; i < 4; ++i) {
            if (i >= 2 && parts[i] < 0.5f) continue;
            seg.setColor(cols[i]);
            c.drawCircle(lx + Ui.dp(getContext(), 4), ly - Ui.dp(getContext(), 4), Ui.dp(getContext(), 4), seg);
            small.setColor(Ui.SUB);
            String s = names[i] + " " + Math.round(parts[i]) + "%";
            c.drawText(s, lx + Ui.dp(getContext(), 12), ly, small);
            lx += small.measureText(s) + Ui.dp(getContext(), 24);
        }
        small.setTextAlign(Paint.Align.CENTER);

        // sparkline of output fps (bottom right)
        int n = Math.min(histLen, history.length);
        if (live && n > 2) {
            float sx = w * 0.62f, sw = w * 0.36f, sy = h - Ui.dp(getContext(), 4), sh = h - ly - Ui.dp(getContext(), 10);
            if (sh > Ui.dp(getContext(), 8)) {
                path.reset();
                for (int i = 0; i < n; ++i) {
                    float v = history[(histLen - n + i) % history.length] / (maxHz * 1.1f);
                    float px = sx + sw * i / (history.length - 1f), py = sy - sh * Math.min(1f, v);
                    if (i == 0) path.moveTo(px, py);
                    else path.lineTo(px, py);
                }
                line.setShader(new LinearGradient(sx, 0, sx + sw, 0, Ui.VIOLET, Ui.CYAN, Shader.TileMode.CLAMP));
                c.drawPath(path, line);
            }
        }
        if (Math.abs(out - tOut) > 0.3f || Math.abs(game - tGame) > 0.3f || Math.abs(gen - tGen) > 0.3f)
            postInvalidateOnAnimation();
    }

    private void drawGauge(Canvas c, float cx, float cy, float radius, float value, String caption, int c0, int c1) {
        float stroke = radius * 0.16f;
        r.set(cx - radius, cy - radius, cx + radius, cy + radius);
        track.setStrokeWidth(stroke);
        c.drawArc(r, 135, 270, false, track);
        float frac = Math.max(0f, Math.min(1f, value / (maxHz * 1.05f)));
        if (frac > 0.002f) {
            arc.setStrokeWidth(stroke);
            arc.setShader(new LinearGradient(cx - radius, cy, cx + radius, cy, c0, c1, Shader.TileMode.CLAMP));
            c.drawArc(r, 135, 270 * frac, false, arc);
        }
        big.setTextSize(radius * 0.55f);
        big.setColor(live ? Ui.TEXT : Ui.DIM);
        c.drawText(live ? String.valueOf(Math.round(value)) : "--", cx, cy + radius * 0.18f, big);
        small.setTextSize(radius * 0.17f);
        small.setColor(Ui.SUB);
        c.drawText("fps", cx, cy + radius * 0.45f, small);
        small.setColor(c0 == Ui.SUB ? Ui.SUB : Ui.CYAN);
        c.drawText(caption, cx, cy + radius * 0.95f, small);
    }
}
