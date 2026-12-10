package com.aero.framegen;

import android.content.Context;
import android.graphics.Color;
import android.view.Gravity;
import android.view.HapticFeedbackConstants;
import android.widget.LinearLayout;
import android.widget.TextView;

/** Segmented control: a rounded track with one highlighted option. */
final class Segmented extends LinearLayout {
    interface OnPick {
        void picked(int index);
    }

    private final TextView[] items;
    private int selected = -1;

    Segmented(Context c, String[] labels, int initial, OnPick cb) {
        super(c);
        setOrientation(HORIZONTAL);
        int p = Ui.dp(c, 3);
        setPadding(p, p, p, p);
        setBackground(Ui.rounded(0xFF0F121A, Ui.dp(c, 14), Ui.CARD_STROKE, Ui.dp(c, 1)));
        items = new TextView[labels.length];
        for (int i = 0; i < labels.length; ++i) {
            final int idx = i;
            TextView t = Ui.text(c, labels[i], 13, Ui.SUB, Ui.MEDIUM);
            t.setGravity(Gravity.CENTER);
            t.setPadding(0, Ui.dp(c, 9), 0, Ui.dp(c, 9));
            t.setOnClickListener(v -> {
                if (idx == selected) return;
                v.performHapticFeedback(HapticFeedbackConstants.CLOCK_TICK);
                select(idx);
                cb.picked(idx);
            });
            items[i] = t;
            addView(t, Ui.weight(1));
        }
        select(initial);
    }

    void select(int idx) {
        selected = idx;
        Context c = getContext();
        for (int i = 0; i < items.length; ++i) {
            boolean on = i == idx;
            items[i].setTextColor(on ? Color.BLACK : Ui.SUB);
            items[i].setBackground(on ? Ui.gradient(Ui.dp(c, 11), Ui.CYAN, Ui.VIOLET) : null);
        }
    }
}
