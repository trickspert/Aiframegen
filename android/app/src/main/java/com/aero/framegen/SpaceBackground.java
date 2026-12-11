package com.aero.framegen;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.RadialGradient;
import android.graphics.Shader;
import android.view.View;

import java.util.Random;

/**
 * Slow, quiet space behind the app: three parallax star layers drifting upward,
 * a little twinkle, and two soft nebula glows. Cheap: ~180 points per frame,
 * redrawn at ~30 fps and paused when the activity is not visible.
 */
final class SpaceBackground extends View {
    private static final int N = 180;
    private final float[] x = new float[N], y = new float[N], z = new float[N], ph = new float[N];
    private final Paint star = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint neb = new Paint(Paint.ANTI_ALIAS_FLAG);
    private long last;
    private float t;
    private boolean running = true;

    SpaceBackground(Context c) {
        super(c);
        Random r = new Random(42);
        for (int i = 0; i < N; ++i) {
            x[i] = r.nextFloat();
            y[i] = r.nextFloat();
            z[i] = 0.2f + 0.8f * r.nextFloat() * r.nextFloat();  // most stars far away
            ph[i] = r.nextFloat() * 6.283f;
        }
        star.setColor(0xFFFFFFFF);
        setBackgroundColor(Ui.BG);
    }

    void setRunning(boolean on) {
        running = on;
        if (on) postInvalidateOnAnimation();
    }

    @Override
    protected void onDraw(Canvas c) {
        long now = System.nanoTime();
        float dt = last == 0 ? 0 : Math.min(0.1f, (now - last) * 1e-9f);
        last = now;
        t += dt;
        float w = getWidth(), h = getHeight();
        // Nebulae: violet top-right, cyan lower-left, breathing very slowly.
        float a = 0.5f + 0.5f * (float) Math.sin(t * 0.15);
        neb.setShader(new RadialGradient(w * (0.85f + 0.05f * a), h * 0.12f, w * 0.9f,
                0x332A1B5E, 0x00000000, Shader.TileMode.CLAMP));
        c.drawRect(0, 0, w, h, neb);
        neb.setShader(new RadialGradient(w * 0.1f, h * (0.75f - 0.04f * a), w * 0.8f,
                0x2214506B, 0x00000000, Shader.TileMode.CLAMP));
        c.drawRect(0, 0, w, h, neb);
        float density = getResources().getDisplayMetrics().density;
        for (int i = 0; i < N; ++i) {
            y[i] -= dt * 0.006f * z[i];  // parallax drift
            if (y[i] < 0) y[i] += 1f;
            float tw = 0.55f + 0.45f * (float) Math.sin(t * (0.6f + z[i]) + ph[i]);
            star.setAlpha(Math.round(255 * z[i] * tw));
            c.drawCircle(x[i] * w, y[i] * h, density * (0.4f + 1.1f * z[i]), star);
        }
        if (running) postOnAnimationDelayed(this::invalidate, 33);
    }
}
