package com.aero.framegen;

import android.Manifest;
import android.app.Activity;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.graphics.Color;
import android.graphics.Typeface;
import android.media.projection.MediaProjectionManager;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.provider.Settings;
import android.text.Editable;
import android.text.TextWatcher;
import android.view.View;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.RadioButton;
import android.widget.RadioGroup;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

/** Setup and control screen. Built in code: no layout XML, no AndroidX. */
public class MainActivity extends Activity {
    private static final int REQ_CAPTURE = 1;
    private final Handler main = new Handler(Looper.getMainLooper());
    private TextView status, lastApp;
    private LinearLayout col;

    private final Runnable refresh = new Runnable() {
        @Override
        public void run() {
            updateStatus();
            main.postDelayed(this, 1000);
        }
    };

    @Override
    protected void onCreate(Bundle b) {
        super.onCreate(b);
        ScrollView sv = new ScrollView(this);
        col = new LinearLayout(this);
        col.setOrientation(LinearLayout.VERTICAL);
        int pad = dp(16);
        col.setPadding(pad, pad, pad, pad);
        sv.addView(col);
        setContentView(sv);
        SharedPreferences p = Prefs.get(this);

        TextView title = text("Aero FrameGen", 24);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        col.addView(title);
        col.addView(text("Smoother games by generating in-between frames on your GPU. Works from outside the game: "
                + "nothing is injected into Roblox, Minecraft, Brawl Stars or any other app.", 14));
        status = text("", 14);
        status.setPadding(0, dp(12), 0, dp(12));
        col.addView(status);

        header("1. Overlay permission");
        col.addView(text("Enable \"Aero FrameGen\" under Accessibility. It only draws the smooth frames on top of the game "
                + "and lets your touches pass through.", 13));
        LinearLayout row = hrow();
        row.addView(button("Open settings", v -> startActivity(new Intent(Settings.ACTION_ACCESSIBILITY_SETTINGS))));
        row.addView(button("Enable with root", v -> new Thread(() -> {
            boolean ok = RootHelper.available() && RootHelper.enableOverlayService(this);
            main.post(() -> toast(ok ? "Overlay service enabled with root" : "Root not available or refused"));
        }).start()));
        col.addView(row);

        header("2. Quality");
        RadioGroup rg = new RadioGroup(this);
        for (int i = 0; i < Prefs.QUALITY_NAMES.length; ++i) {
            RadioButton r = new RadioButton(this);
            r.setText(Prefs.QUALITY_NAMES[i]);
            r.setId(100 + i);
            rg.addView(r);
        }
        rg.check(100 + Prefs.quality(this));
        rg.setOnCheckedChangeListener((g, id) -> p.edit().putInt(Prefs.QUALITY, id - 100).apply());
        col.addView(rg);
        col.addView(text("Applies on next start. Lower capture = faster and lower latency; the result is scaled to full screen.", 12));

        header("Output refresh rate");
        RadioGroup hz = new RadioGroup(this);
        hz.setOrientation(RadioGroup.HORIZONTAL);
        for (int r : Prefs.REFRESH_OPTIONS) {
            RadioButton rb = new RadioButton(this);
            rb.setText(r + " Hz");
            rb.setId(1000 + r);
            hz.addView(rb);
        }
        hz.check(1000 + Prefs.refresh(this));
        hz.setOnCheckedChangeListener((g, id) -> {
            p.edit().putInt(Prefs.REFRESH, id - 1000).apply();
            Engine.applyOptions(this);
        });
        col.addView(hz);
        col.addView(text("Best results: cap the game at half this rate (e.g. 60 FPS game -> 120 Hz output). "
                + "If the stats line shows \"screen 60 Hz\", the phone is holding the panel at 60: set Display > Motion "
                + "smoothness to High, and in Game Booster turn off any frame-rate or refresh-rate limit for the game.", 12));
        col.addView(check("Force high refresh with root while running (restored on Stop)", Prefs.FORCE_HZ, true));

        header("Anti-ghosting");
        RadioGroup ag = new RadioGroup(this);
        ag.setOrientation(RadioGroup.HORIZONTAL);
        String[] agNames = {"Normal", "Strong"};
        for (int i = 0; i < agNames.length; ++i) {
            RadioButton rb = new RadioButton(this);
            rb.setText(agNames[i]);
            rb.setId(2000 + i);
            ag.addView(rb);
        }
        ag.check(2000 + Prefs.antiGhost(this));
        ag.setOnCheckedChangeListener((g, id) -> {
            p.edit().putInt(Prefs.ANTI_GHOST, id - 2000).apply();
            Engine.applyOptions(this);
        });
        col.addView(ag);
        col.addView(text("Strong: where the two real frames disagree (fast or overlapping objects), show one "
                + "clean frame instead of a blend. Less haze/double images, slightly less smooth there. "
                + "Changes apply instantly. Quality (100% capture) also makes everything sharper.", 12));

        header("3. Games");
        col.addView(check("Run over every app (not only the games below)", Prefs.ALL_APPS, false));
        StringBuilder known = new StringBuilder();
        for (String[] k : GameProfiles.KNOWN) known.append("• ").append(k[1]).append('\n');
        col.addView(text(known.toString().trim(), 13));
        col.addView(text("Extra package names (comma separated):", 13));
        EditText extra = new EditText(this);
        extra.setText(Prefs.extraPkgs(this));
        extra.setSingleLine(true);
        extra.addTextChangedListener(new TextWatcher() {
            public void beforeTextChanged(CharSequence s, int a, int b, int c) {}
            public void onTextChanged(CharSequence s, int a, int b, int c) {}
            public void afterTextChanged(Editable s) { p.edit().putString(Prefs.EXTRA_PKGS, s.toString()).apply(); }
        });
        col.addView(extra);
        lastApp = text("", 13);
        LinearLayout row2 = hrow();
        row2.addView(lastApp);
        row2.addView(button("Add it", v -> {
            String pkg = OverlayService.lastForegroundPkg;
            if (pkg == null) return;
            String cur = Prefs.extraPkgs(this).trim();
            if (!("," + cur + ",").contains("," + pkg + ",")) {
                String next = cur.isEmpty() ? pkg : cur + "," + pkg;
                extra.setText(next);
            }
        }));
        col.addView(row2);

        header("Options");
        col.addView(check("Show FPS stats on the overlay", Prefs.STATS, true));
        col.addView(check("Tint generated frames magenta (debug)", Prefs.TINT, false));
        col.addView(check("Touch-safe mode (overlay 80% opacity, only if touches don't reach the game)", Prefs.TOUCH_SAFE, false));

        header("4. Run");
        col.addView(text("When Android asks what to share, pick \"A single app\" and choose your game "
                + "(Android 14+). Sharing the entire screen also captures this overlay and makes a feedback loop.", 13));
        LinearLayout row3 = hrow();
        row3.addView(button("Start", v -> start()));
        row3.addView(button("Stop", v -> CaptureService.stop(this)));
        row3.addView(button("Pause/Resume", v -> startService(new Intent(this, CaptureService.class)
                .setAction(CaptureService.ACTION_TOGGLE))));
        col.addView(row3);
    }

    @Override
    protected void onResume() {
        super.onResume();
        main.post(refresh);
    }

    @Override
    protected void onPause() {
        super.onPause();
        main.removeCallbacks(refresh);
    }

    private void updateStatus() {
        String comp = RootHelper.component(this);
        String enabled = Settings.Secure.getString(getContentResolver(), Settings.Secure.ENABLED_ACCESSIBILITY_SERVICES);
        boolean overlay = enabled != null && enabled.contains(comp);
        status.setText("Overlay service: " + (overlay ? "enabled" : "NOT enabled (step 1)")
                + "\nFrame generation: " + (Engine.running() ? "running (live stats are on the game overlay)" : "stopped")
                + "\nGenerated frames: " + (Prefs.enabled(this) ? "on" : "paused (pass-through)"));
        status.setTextColor(overlay ? Color.rgb(60, 180, 90) : Color.rgb(230, 120, 40));
        String pkg = OverlayService.lastForegroundPkg;
        lastApp.setText("Last app seen: " + (pkg == null ? "—" : GameProfiles.label(pkg)) + "  ");
    }

    private void start() {
        if (Build.VERSION.SDK_INT >= 33
                && checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED)
            requestPermissions(new String[] {Manifest.permission.POST_NOTIFICATIONS}, 2);
        if (!OverlayService.connected) toast("Enable the overlay service first (step 1)");
        MediaProjectionManager mpm = (MediaProjectionManager) getSystemService(MEDIA_PROJECTION_SERVICE);
        startActivityForResult(mpm.createScreenCaptureIntent(), REQ_CAPTURE);
    }

    @Override
    protected void onActivityResult(int req, int result, Intent data) {
        super.onActivityResult(req, result, data);
        if (req != REQ_CAPTURE) return;
        if (result != RESULT_OK || data == null) {
            toast("Capture permission denied");
            return;
        }
        Intent svc = new Intent(this, CaptureService.class)
                .putExtra(CaptureService.EXTRA_CODE, result)
                .putExtra(CaptureService.EXTRA_DATA, data);
        startForegroundService(svc);
        toast("Started. Open your game.");
    }

    // ---- tiny view helpers ----
    private int dp(int v) { return Math.round(v * getResources().getDisplayMetrics().density); }

    private TextView text(String s, int sp) {
        TextView t = new TextView(this);
        t.setText(s);
        t.setTextSize(sp);
        return t;
    }

    private void header(String s) {
        TextView t = text(s, 17);
        t.setTypeface(Typeface.DEFAULT_BOLD);
        t.setPadding(0, dp(18), 0, dp(4));
        col.addView(t);
    }

    private LinearLayout hrow() {
        LinearLayout l = new LinearLayout(this);
        l.setOrientation(LinearLayout.HORIZONTAL);
        return l;
    }

    private Button button(String s, View.OnClickListener l) {
        Button b = new Button(this);
        b.setText(s);
        b.setAllCaps(false);
        b.setOnClickListener(l);
        return b;
    }

    private CheckBox check(String label, String key, boolean def) {
        CheckBox c = new CheckBox(this);
        c.setText(label);
        c.setChecked(Prefs.get(this).getBoolean(key, def));
        c.setOnCheckedChangeListener((v, on) -> {
            Prefs.get(this).edit().putBoolean(key, on).apply();
            Engine.applyOptions(this);
        });
        return c;
    }

    private void toast(String s) { Toast.makeText(this, s, Toast.LENGTH_LONG).show(); }
}
