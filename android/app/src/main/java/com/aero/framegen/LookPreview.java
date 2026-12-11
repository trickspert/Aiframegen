package com.aero.framegen;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.LinearGradient;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RadialGradient;
import android.graphics.Rect;
import android.graphics.RectF;
import android.graphics.Shader;
import android.os.Handler;
import android.os.Looper;
import android.view.MotionEvent;
import android.view.View;

import java.util.Random;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/**
 * Before/after preview of the look and sharpening passes on a procedural blocky
 * landscape (no game assets). The right side is processed by the same C++ code
 * the GPU shaders are tested against. Drag to move the divider.
 */
final class LookPreview extends View {
    private static final int W = 360, H = 200;
    private final Bitmap original = Bitmap.createBitmap(W, H, Bitmap.Config.ARGB_8888);
    private Bitmap processed;
    private final Paint img = new Paint(Paint.FILTER_BITMAP_FLAG);
    private final Paint line = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint label = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint chip = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final ExecutorService worker = Executors.newSingleThreadExecutor();
    private final Handler ui = new Handler(Looper.getMainLooper());
    private float split = 0.5f;
    private int generation = 0;

    LookPreview(Context c) {
        super(c);
        paintScene(new Canvas(original));
        line.setColor(Color.WHITE);
        line.setStrokeWidth(Ui.dp(c, 2));
        label.setColor(Color.WHITE);
        label.setTextSize(Ui.dp(c, 11));
        label.setTypeface(Ui.BOLD);
        chip.setColor(0x99000000);
    }

    /** Re-process with new settings (off the UI thread). */
    void update(int look, float strength, float sharpen, float neural) {
        final int gen = ++generation;
        worker.execute(() -> {
            int[] px = new int[W * H];
            original.getPixels(px, 0, W, 0, 0, W, H);
            int[] out = null;
            try {
                out = NativeBridge.nativePostPreview(px, W, H, look, 0, strength, sharpen, neural);
            } catch (UnsatisfiedLinkError e) {
                // library not loaded yet: show the original on both sides
            }
            if (out == null) out = px;
            Bitmap b = Bitmap.createBitmap(out, W, H, Bitmap.Config.ARGB_8888);
            ui.post(() -> {
                if (gen != generation) return;
                processed = b;
                invalidate();
            });
        });
    }

    @Override
    protected void onMeasure(int wSpec, int hSpec) {
        int w = MeasureSpec.getSize(wSpec);
        setMeasuredDimension(w, w * H / W);
    }

    @Override
    public boolean onTouchEvent(MotionEvent e) {
        if (e.getAction() == MotionEvent.ACTION_DOWN) getParent().requestDisallowInterceptTouchEvent(true);
        split = Math.max(0.02f, Math.min(0.98f, e.getX() / Math.max(1, getWidth())));
        invalidate();
        return true;
    }

    @Override
    protected void onDraw(Canvas c) {
        int w = getWidth(), h = getHeight();
        float r = Ui.dp(getContext(), 14);
        Path clip = new Path();
        clip.addRoundRect(new RectF(0, 0, w, h), r, r, Path.Direction.CW);
        c.save();
        c.clipPath(clip);
        Rect dst = new Rect(0, 0, w, h);
        c.drawBitmap(original, null, dst, img);
        int sx = Math.round(split * w);
        if (processed != null) {
            c.save();
            c.clipRect(sx, 0, w, h);
            c.drawBitmap(processed, null, dst, img);
            c.restore();
        }
        c.drawLine(sx, 0, sx, h, line);
        float knob = Ui.dp(getContext(), 11);
        c.drawCircle(sx, h / 2f, knob, chip);
        c.drawCircle(sx, h / 2f, knob, line);
        drawChip(c, "ORIGINAL", Ui.dp(getContext(), 8), Ui.dp(getContext(), 8), false);
        drawChip(c, "AERO", w - Ui.dp(getContext(), 8), Ui.dp(getContext(), 8), true);
        c.restore();
    }

    private void drawChip(Canvas c, String s, float x, float y, boolean right) {
        float tw = label.measureText(s), p = Ui.dp(getContext(), 6), th = label.getTextSize();
        float left = right ? x - tw - 2 * p : x;
        c.drawRoundRect(new RectF(left, y, left + tw + 2 * p, y + th + 2 * p), p, p, chip);
        c.drawText(s, left + p, y + p + th * 0.85f, label);
    }

    // A blocky outdoor scene with sky, sun, haze, shadowed terrain, trees and water:
    // enough highlights and shadows for tone mapping and bloom to show.
    private static void paintScene(Canvas c) {
        Paint p = new Paint();
        p.setShader(new LinearGradient(0, 0, 0, H * 0.6f, 0xFF5B8FD0, 0xFFC9DCEB, Shader.TileMode.CLAMP));
        c.drawRect(0, 0, W, H, p);
        p.setShader(new RadialGradient(270, 48, 46, 0xFFFFF6D8, 0x00FFF6D8, Shader.TileMode.CLAMP));
        c.drawCircle(270, 48, 46, p);
        p.setShader(null);
        p.setColor(0xFFFFFDF2);
        c.drawCircle(270, 48, 13, p);
        Random rnd = new Random(7);
        p.setColor(0xFF7F97AE);  // distant mountains
        Path m = new Path();
        m.moveTo(0, 120);
        for (int x = 0; x <= W; x += 24) m.lineTo(x, 88 + rnd.nextInt(26));
        m.lineTo(W, 130);
        m.lineTo(0, 130);
        c.drawPath(m, p);
        int bs = 12;  // block size
        int[] top = new int[W / bs + 1];
        int hgt = 9;
        for (int i = 0; i < top.length; ++i) {
            hgt = Math.max(5, Math.min(11, hgt + rnd.nextInt(3) - 1));
            top[i] = hgt;
        }
        for (int i = 0; i < top.length; ++i) {
            int x = i * bs;
            int y0 = H - top[i] * bs;
            for (int y = y0; y < H; y += bs) {
                boolean grass = y == y0;
                int base = grass ? 0xFF5DA83A : (y > H - 2 * bs ? 0xFF6B6B6B : 0xFF8A5A33);
                float shade = 0.55f + 0.45f * (1f - (float) (y - y0) / (H - y0 + 1)) * (i % 7 < 3 ? 0.6f : 1f);
                p.setColor(scale(base, shade + (rnd.nextFloat() - 0.5f) * 0.12f));
                c.drawRect(x, y, x + bs, y + bs, p);
                p.setColor(scale(base, shade * 0.75f));
                c.drawRect(x, y + bs - 2, x + bs, y + bs, p);
            }
            if (i % 5 == 2 && top[i] > 6) {  // tree
                int tx = x + bs / 2 - 2, ty = y0;
                p.setColor(0xFF5A3B1E);
                c.drawRect(tx, ty - 30, tx + 4, ty, p);
                for (int k = 0; k < 6; ++k) {
                    p.setColor(scale(0xFF2F7A2A, 0.7f + rnd.nextFloat() * 0.4f));
                    int lx = tx - 12 + (k % 3) * 9, ly = ty - 48 + (k / 3) * 10;
                    c.drawRect(lx, ly, lx + 10, ly + 10, p);
                }
            }
        }
        p.setColor(0xCC3A78B8);  // water
        c.drawRect(0, H - 34, 96, H, p);
        p.setColor(0x66FFFFFF);
        for (int k = 0; k < 6; ++k) c.drawRect(8 + k * 15, H - 28 + (k % 2) * 8, 16 + k * 15, H - 26 + (k % 2) * 8, p);
    }

    private static int scale(int c, float k) {
        k = Math.max(0f, k);
        return Color.rgb(Math.min(255, Math.round(Color.red(c) * k)), Math.min(255, Math.round(Color.green(c) * k)),
                Math.min(255, Math.round(Color.blue(c) * k)));
    }
}
