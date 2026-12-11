package com.aero.framegen;

import android.content.Context;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.RippleDrawable;
import android.content.res.ColorStateList;
import android.view.Gravity;
import android.view.View;
import android.widget.LinearLayout;
import android.widget.TextView;

/** Colours, type and small view factories for the app screen (no XML, no AndroidX). */
final class Ui {
    // Deep-space palette: near-black blue, glass panels, cyan/violet light.
    static final int BG = 0xFF04050A;
    static final int CARD = 0x8C111526;        // glass fill (translucent over the starfield)
    static final int CARD_TOP = 0xA61A2036;    // glass gradient, lighter at the top
    static final int CARD_STROKE = 0x24FFFFFF; // hairline edge
    static final int TEXT = 0xFFEEF2FA;
    static final int SUB = 0xFF8C95AB;
    static final int DIM = 0xFF343B4F;
    static final int CYAN = 0xFF67E8F9;
    static final int VIOLET = 0xFFA78BFA;
    static final int GREEN = 0xFF34D399;
    static final int AMBER = 0xFFFBBF24;
    static final int RED = 0xFFF87171;

    static final Typeface MEDIUM = Typeface.create("sans-serif-medium", Typeface.NORMAL);
    static final Typeface LIGHT = Typeface.create("sans-serif-light", Typeface.NORMAL);
    static final Typeface BOLD = Typeface.create("sans-serif", Typeface.BOLD);
    static final Typeface MONO = Typeface.create("monospace", Typeface.BOLD);

    private Ui() {}

    static int dp(Context c, float v) { return Math.round(v * c.getResources().getDisplayMetrics().density); }

    static GradientDrawable rounded(int fill, float radiusPx, int stroke, int strokePx) {
        GradientDrawable g = new GradientDrawable();
        g.setColor(fill);
        g.setCornerRadius(radiusPx);
        if (strokePx > 0) g.setStroke(strokePx, stroke);
        return g;
    }

    static GradientDrawable gradient(float radiusPx, int... colors) {
        GradientDrawable g = new GradientDrawable(GradientDrawable.Orientation.LEFT_RIGHT, colors);
        g.setCornerRadius(radiusPx);
        return g;
    }

    /** Touch feedback on top of a background. */
    static RippleDrawable ripple(android.graphics.drawable.Drawable bg) {
        return new RippleDrawable(ColorStateList.valueOf(0x33FFFFFF), bg, null);
    }

    static TextView text(Context c, String s, float sp, int color, Typeface tf) {
        TextView t = new TextView(c);
        t.setText(s);
        t.setTextSize(sp);
        t.setTextColor(color);
        if (tf != null) t.setTypeface(tf);
        return t;
    }

    /** Frosted-glass panel background: vertical gradient + hairline edge. */
    static GradientDrawable glass(Context c, float radiusDp, int stroke) {
        GradientDrawable g = new GradientDrawable(GradientDrawable.Orientation.TOP_BOTTOM, new int[] {CARD_TOP, CARD});
        g.setCornerRadius(dp(c, radiusDp));
        g.setStroke(dp(c, 1), stroke);
        return g;
    }

    /** A glass card with a title row; returns the card (add content to it). */
    static LinearLayout card(Context c, String title, String subtitle) {
        LinearLayout card = new LinearLayout(c);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setBackground(glass(c, 26, CARD_STROKE));
        int p = dp(c, 18);
        card.setPadding(p, p, p, p);
        if (title != null) {
            card.addView(text(c, title, 17, TEXT, MEDIUM));
            if (subtitle != null) {
                TextView s = text(c, subtitle, 13, SUB, null);
                s.setPadding(0, dp(c, 2), 0, dp(c, 12));
                card.addView(s);
            }
        }
        return card;
    }

    static LinearLayout.LayoutParams cardLp(Context c) {
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT,
                LinearLayout.LayoutParams.WRAP_CONTENT);
        lp.topMargin = dp(c, 12);
        return lp;
    }

    /** Pill button: filled with the accent gradient when primary, outlined otherwise. */
    static TextView pill(Context c, String label, boolean primary, View.OnClickListener l) {
        TextView b = text(c, label, 14, primary ? Color.BLACK : TEXT, MEDIUM);
        b.setGravity(Gravity.CENTER);
        int h = dp(c, 10), w = dp(c, 16);
        b.setPadding(w, h, w, h);
        b.setBackground(ripple(primary ? gradient(dp(c, 24), CYAN, VIOLET)
                                       : rounded(0x00000000, dp(c, 24), DIM, dp(c, 1))));
        b.setOnClickListener(l);
        b.setClickable(true);
        return b;
    }

    static LinearLayout row(Context c) {
        LinearLayout r = new LinearLayout(c);
        r.setOrientation(LinearLayout.HORIZONTAL);
        r.setGravity(Gravity.CENTER_VERTICAL);
        return r;
    }

    static LinearLayout.LayoutParams weight(float w) {
        return new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, w);
    }

    static int blend(int a, int b, float t) {
        t = Math.max(0f, Math.min(1f, t));
        return Color.argb(Math.round(Color.alpha(a) + (Color.alpha(b) - Color.alpha(a)) * t),
                Math.round(Color.red(a) + (Color.red(b) - Color.red(a)) * t),
                Math.round(Color.green(a) + (Color.green(b) - Color.green(a)) * t),
                Math.round(Color.blue(a) + (Color.blue(b) - Color.blue(a)) * t));
    }
}
