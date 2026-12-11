package com.aero.framegen;

import android.content.Context;
import android.view.Gravity;
import android.view.HapticFeedbackConstants;
import android.widget.LinearLayout;
import android.widget.TextView;

/** Glass card whose body folds away behind its title row (keeps the screen minimal). */
final class Section extends LinearLayout {
    private final LinearLayout body;
    private final TextView chevron;
    private final String prefKey;
    private boolean open;

    Section(Context c, String title, String subtitle, String prefKey, boolean defaultOpen) {
        super(c);
        setOrientation(VERTICAL);
        setBackground(Ui.glass(c, 26, Ui.CARD_STROKE));
        int p = Ui.dp(c, 18);
        setPadding(p, p, p, p);
        this.prefKey = prefKey;
        LinearLayout head = Ui.row(c);
        LinearLayout titles = new LinearLayout(c);
        titles.setOrientation(VERTICAL);
        titles.addView(Ui.text(c, title, 17, Ui.TEXT, Ui.MEDIUM));
        if (subtitle != null) titles.addView(Ui.text(c, subtitle, 12, Ui.SUB, null));
        head.addView(titles, Ui.weight(1));
        chevron = Ui.text(c, "›", 24, Ui.SUB, Ui.LIGHT);
        chevron.setGravity(Gravity.CENTER);
        head.addView(chevron);
        addView(head);
        body = new LinearLayout(c);
        body.setOrientation(VERTICAL);
        body.setPadding(0, Ui.dp(c, 12), 0, 0);
        addView(body);
        head.setOnClickListener(v -> {
            v.performHapticFeedback(HapticFeedbackConstants.CLOCK_TICK);
            setOpen(!open, true);
        });
        setOpen(Prefs.get(c).getBoolean(prefKey, defaultOpen), false);
    }

    LinearLayout body() { return body; }

    void setOpen(boolean on, boolean animate) {
        open = on;
        body.setVisibility(on ? VISIBLE : GONE);
        if (animate) chevron.animate().rotation(on ? 90 : 0).setDuration(180).start();
        else chevron.setRotation(on ? 90 : 0);
        Prefs.get(getContext()).edit().putBoolean(prefKey, on).apply();
    }
}
