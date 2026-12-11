package com.aero.framegen;

import android.Manifest;
import android.app.Activity;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.graphics.Color;
import android.graphics.drawable.Drawable;
import android.media.projection.MediaProjectionManager;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.provider.Settings;
import android.text.Editable;
import android.text.TextWatcher;
import android.view.Gravity;
import android.view.HapticFeedbackConstants;
import android.view.View;
import android.view.WindowInsets;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.SeekBar;
import android.widget.Switch;
import android.widget.TextView;
import android.widget.Toast;
import java.util.ArrayList;
import java.util.List;

/**
 * Main screen, built in code (no layout XML, no AndroidX): status, the big
 * start button, live gauges, an interactive before/after demo, settings,
 * game picker and setup checklist.
 */
public class MainActivity extends Activity {
    private static final int REQ_CAPTURE = 1;
    private final Handler main = new Handler(Looper.getMainLooper());
    private SharedPreferences p;
    private LinearLayout col;
    private PowerButton power;
    private TextView statusPill, heroHint, pauseChip, lagTile, gpuTile, modeTile, lastAppLabel;
    private GaugeView gauge;
    private SpaceBackground space;
    private DemoView demo;
    private LinearLayout setupCard, setupList;
    private final List<Runnable> gameTileRefreshers = new ArrayList<>();
    private String lastSeenPkg;

    private final Runnable tick = new Runnable() {
        @Override
        public void run() {
            refresh();
            main.postDelayed(this, 500);
        }
    };

    @Override
    protected void onCreate(Bundle b) {
        super.onCreate(b);
        p = Prefs.get(this);
        getWindow().getDecorView().setBackgroundColor(Ui.BG);

        FrameLayout root = new FrameLayout(this);
        space = new SpaceBackground(this);
        root.addView(space, new FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT,
                FrameLayout.LayoutParams.MATCH_PARENT));
        ScrollView sv = new ScrollView(this);
        sv.setFillViewport(true);
        sv.setVerticalScrollBarEnabled(false);
        root.addView(sv, new FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT,
                FrameLayout.LayoutParams.MATCH_PARENT));
        col = new LinearLayout(this);
        col.setOrientation(LinearLayout.VERTICAL);
        int pad = Ui.dp(this, 16);
        col.setPadding(pad, pad, pad, pad * 2);
        sv.addView(col);
        setContentView(root);
        // Edge-to-edge (targetSdk 35+): keep content clear of the status and navigation bars.
        sv.setOnApplyWindowInsetsListener((v, ins) -> {
            int top, bottom;
            if (Build.VERSION.SDK_INT >= 30) {
                android.graphics.Insets i = ins.getInsets(WindowInsets.Type.systemBars());
                top = i.top;
                bottom = i.bottom;
            } else {
                top = ins.getSystemWindowInsetTop();
                bottom = ins.getSystemWindowInsetBottom();
            }
            v.setPadding(0, top, 0, bottom);
            return ins;
        });

        buildHeader();
        buildHero();
        buildLive();
        buildSetup();
        buildDemo();
        buildHyper();
        buildSettings();
        buildGames();
        buildAdvanced();
        TextView foot = Ui.text(this, "Nothing is injected into games: Aero captures the screen and draws "
                + "the in-between frames on top. Works with Roblox, Minecraft, Brawl Stars and any other app.", 12, Ui.DIM, null);
        foot.setPadding(Ui.dp(this, 6), Ui.dp(this, 18), Ui.dp(this, 6), 0);
        col.addView(foot);
    }

    // ------------------------------------------------------------------ header
    private void buildHeader() {
        LinearLayout r = Ui.row(this);
        r.setPadding(0, Ui.dp(this, 10), 0, 0);
        TextView logo = Ui.text(this, "AERO", 26, Ui.TEXT, Ui.LIGHT);
        logo.setLetterSpacing(0.42f);
        logo.getPaint().setShader(new android.graphics.LinearGradient(0, 0, Ui.dp(this, 120), 0, Ui.CYAN, Ui.VIOLET,
                android.graphics.Shader.TileMode.CLAMP));
        r.addView(logo, Ui.weight(1));
        statusPill = Ui.text(this, "", 12, Ui.TEXT, Ui.MEDIUM);
        int h = Ui.dp(this, 6), w = Ui.dp(this, 12);
        statusPill.setPadding(w, h, w, h);
        r.addView(statusPill);
        col.addView(r);
        TextView tag = Ui.text(this, "FRAME GENERATION · AI REALISM", 11, Ui.SUB, Ui.MEDIUM);
        tag.setLetterSpacing(0.18f);
        tag.setPadding(0, Ui.dp(this, 2), 0, Ui.dp(this, 6));
        col.addView(tag);
    }

    // -------------------------------------------------------------------- hero
    private void buildHero() {
        LinearLayout card = new LinearLayout(this);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setGravity(Gravity.CENTER_HORIZONTAL);
        card.setPadding(0, Ui.dp(this, 8), 0, Ui.dp(this, 8));
        power = new PowerButton(this);
        power.setOnClickListener(v -> {
            if (Engine.running()) CaptureService.stop(this);
            else start();
        });
        card.addView(power);
        heroHint = Ui.text(this, "", 13, Ui.SUB, null);
        heroHint.setGravity(Gravity.CENTER);
        heroHint.setPadding(0, Ui.dp(this, 4), 0, Ui.dp(this, 10));
        card.addView(heroHint);
        pauseChip = Ui.pill(this, "Pause", false, v -> {
            v.performHapticFeedback(HapticFeedbackConstants.CONTEXT_CLICK);
            startService(new Intent(this, CaptureService.class).setAction(CaptureService.ACTION_TOGGLE));
            main.postDelayed(this::refresh, 150);
        });
        card.addView(pauseChip);
        col.addView(card, Ui.cardLp(this));
    }

    // -------------------------------------------------------------------- live
    private void buildLive() {
        Section sec = new Section(this, "Live", "What the game renders vs. what you see", "sec_live", true);
        LinearLayout card = sec.body();
        gauge = new GaugeView(this);
        card.addView(gauge);
        LinearLayout tiles = Ui.row(this);
        tiles.setPadding(0, Ui.dp(this, 12), 0, 0);
        lagTile = tile(tiles, "added lag");
        gpuTile = tile(tiles, "GPU / frame");
        modeTile = tile(tiles, "mode");
        card.addView(tiles);
        col.addView(sec, Ui.cardLp(this));
    }

    private TextView tile(LinearLayout parent, String caption) {
        LinearLayout t = new LinearLayout(this);
        t.setOrientation(LinearLayout.VERTICAL);
        t.setGravity(Gravity.CENTER);
        t.setBackground(Ui.rounded(0xFF10131B, Ui.dp(this, 14), 0, 0));
        int pd = Ui.dp(this, 10);
        t.setPadding(pd, pd, pd, pd);
        TextView v = Ui.text(this, "--", 18, Ui.TEXT, Ui.BOLD);
        v.setGravity(Gravity.CENTER);
        t.addView(v);
        TextView c = Ui.text(this, caption, 11, Ui.SUB, null);
        c.setGravity(Gravity.CENTER);
        t.addView(c);
        LinearLayout.LayoutParams lp = Ui.weight(1);
        lp.setMarginStart(parent.getChildCount() == 0 ? 0 : Ui.dp(this, 8));
        parent.addView(t, lp);
        return v;
    }

    // ------------------------------------------------------------------- setup
    private void buildSetup() {
        setupCard = Ui.card(this, "Setup", "One-time steps");
        setupList = new LinearLayout(this);
        setupList.setOrientation(LinearLayout.VERTICAL);
        setupCard.addView(setupList);
        LinearLayout btns = Ui.row(this);
        btns.setPadding(0, Ui.dp(this, 10), 0, 0);
        btns.addView(Ui.pill(this, "Open Accessibility", true,
                v -> startActivity(new Intent(Settings.ACTION_ACCESSIBILITY_SETTINGS))));
        View gap = new View(this);
        btns.addView(gap, new LinearLayout.LayoutParams(Ui.dp(this, 8), 1));
        btns.addView(Ui.pill(this, "Enable with root", false, v -> new Thread(() -> {
            boolean ok = RootHelper.available() && RootHelper.enableOverlayService(this);
            main.post(() -> {
                toast(ok ? "Overlay enabled with root" : "Root not available or refused");
                refresh();
            });
        }).start()));
        setupCard.addView(btns);
        col.addView(setupCard, Ui.cardLp(this));
    }

    private void setupItem(boolean ok, String title, String hint) {
        LinearLayout r = Ui.row(this);
        r.setPadding(0, Ui.dp(this, 4), 0, Ui.dp(this, 4));
        TextView mark = Ui.text(this, ok ? "✓" : "!", 15, ok ? Ui.GREEN : Ui.AMBER, Ui.BOLD);
        mark.setGravity(Gravity.CENTER);
        mark.setBackground(Ui.rounded(ok ? 0x2234D399 : 0x22FBBF24, Ui.dp(this, 12), 0, 0));
        r.addView(mark, new LinearLayout.LayoutParams(Ui.dp(this, 26), Ui.dp(this, 26)));
        LinearLayout t = new LinearLayout(this);
        t.setOrientation(LinearLayout.VERTICAL);
        t.setPadding(Ui.dp(this, 12), 0, 0, 0);
        t.addView(Ui.text(this, title, 14, Ui.TEXT, Ui.MEDIUM));
        if (hint != null) t.addView(Ui.text(this, hint, 12, Ui.SUB, null));
        r.addView(t, Ui.weight(1));
        setupList.addView(r);
    }

    // -------------------------------------------------------------------- demo
    private void buildDemo() {
        Section sec = new Section(this, "Feel the difference", "Tap for slow motion · drag sideways to change speed",
                "sec_demo", false);
        LinearLayout card = sec.body();
        demo = new DemoView(this);
        demo.setScreenHz(Prefs.refresh(this));
        card.addView(demo);
        LinearLayout r = Ui.row(this);
        r.setPadding(0, Ui.dp(this, 10), 0, 0);
        TextView lbl = Ui.text(this, "Game fps: 30", 13, Ui.TEXT, Ui.MEDIUM);
        r.addView(lbl, new LinearLayout.LayoutParams(Ui.dp(this, 104), LinearLayout.LayoutParams.WRAP_CONTENT));
        SeekBar sb = new SeekBar(this);
        sb.setMax(55);
        sb.setProgress(25);
        sb.setProgressTintList(android.content.res.ColorStateList.valueOf(Ui.CYAN));
        sb.setThumbTintList(android.content.res.ColorStateList.valueOf(Ui.VIOLET));
        sb.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            public void onProgressChanged(SeekBar s, int v, boolean user) {
                demo.setGameFps(5 + v);
                lbl.setText("Game fps: " + (5 + v));
            }
            public void onStartTrackingTouch(SeekBar s) {}
            public void onStopTrackingTouch(SeekBar s) {}
        });
        r.addView(sb, Ui.weight(1));
        card.addView(r);
        col.addView(sec, Ui.cardLp(this));
    }

    // ---------------------------------------------------------------- settings
    // ------------------------------------------------------- hyper realistic
    private Segmented passesSeg, upscalerSeg, lookSeg;
    private Switch hyperSwitch;
    private SeekBar neuralSlider;
    private LookPreview preview;
    private TextView costLine;
    private boolean syncing;

    private void buildHyper() {
        LinearLayout card = Ui.card(this, null, null);
        card.setBackground(Ui.glass(this, 26, 0x66A78BFA));
        LinearLayout head = Ui.row(this);
        LinearLayout titles = new LinearLayout(this);
        titles.setOrientation(LinearLayout.VERTICAL);
        TextView t = Ui.text(this, "HYPER REALISTIC", 16, Ui.CYAN, Ui.MEDIUM);
        t.setLetterSpacing(0.2f);
        titles.addView(t);
        titles.addView(Ui.text(this, "AI frame generation + Aero SR + Photoreal lighting + AI realism", 12, Ui.SUB, null));
        head.addView(titles, Ui.weight(1));
        hyperSwitch = new Switch(this);
        styleSwitch(hyperSwitch);
        hyperSwitch.setChecked(Prefs.hyperRealistic(this));
        hyperSwitch.setOnCheckedChangeListener((v, on) -> {
            if (syncing) return;
            p.edit().putInt(Prefs.PASSES, on ? 4 : 1).putInt(Prefs.UPSCALER, on ? 1 : 0).putInt(Prefs.LOOK, on ? 4 : 0)
                    .putInt(Prefs.NEURAL, on ? 80 : 0).apply();
            if (neuralSlider != null) neuralSlider.setProgress(on ? 80 : 0);
            syncHyper();
            Engine.applyOptions(this);
        });
        head.addView(hyperSwitch);
        card.addView(head);

        preview = new LookPreview(this);
        LinearLayout.LayoutParams plp = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT,
                LinearLayout.LayoutParams.WRAP_CONTENT);
        plp.topMargin = Ui.dp(this, 14);
        card.addView(preview, plp);
        TextView drag = Ui.text(this, "Drag the line to compare", 11, Ui.DIM, null);
        drag.setPadding(0, Ui.dp(this, 4), 0, 0);
        card.addView(drag);

        label(card, "Frame generation passes");
        passesSeg = new Segmented(this, new String[] {"Fast", "Balanced", "Quality", "Hyper", "AI"}, Prefs.passes(this), i -> {
            p.edit().putInt(Prefs.PASSES, i).apply();
            syncHyper();
            Engine.applyOptions(this);
        });
        card.addView(passesSeg);
        label(card, "Upscaling");
        upscalerSeg = new Segmented(this, new String[] {"Stretch", "Aero SR"}, Prefs.upscaler(this), i -> {
            p.edit().putInt(Prefs.UPSCALER, i).apply();
            syncHyper();
            Engine.applyOptions(this);
        });
        card.addView(upscalerSeg);
        label(card, "Look");
        lookSeg = new Segmented(this, new String[] {"Off", "Natural", "Vivid", "Cinema", "Photo"}, Prefs.look(this), i -> {
            p.edit().putInt(Prefs.LOOK, i).apply();
            syncHyper();
            Engine.applyOptions(this);
        });
        card.addView(lookSeg);
        LinearLayout ns = slider("AI realism (neural network)", Prefs.NEURAL, 0, 100, Prefs.neural(this), v -> v == 0 ? "Off" : v + "%");
        neuralSlider = (SeekBar) ns.getChildAt(1);
        card.addView(ns);
        card.addView(slider("Look strength", Prefs.LOOK_STRENGTH, 0, 150, Prefs.lookStrength(this), v -> v + "%"));
        card.addView(slider("Sharpness", Prefs.SHARPEN, -1, 100, Prefs.sharpen(this), v -> v < 0 ? "Auto" : v + "%"));
        costLine = Ui.text(this, "", 12, Ui.SUB, null);
        costLine.setPadding(0, Ui.dp(this, 10), 0, 0);
        card.addView(costLine);
        col.addView(card, Ui.cardLp(this));
        syncHyper();
    }

    interface Fmt {
        String f(int v);
    }

    /** Labelled SeekBar bound to an int preference in [min, max]. */
    private LinearLayout slider(String title, String key, int min, int max, int value, Fmt fmt) {
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(0, Ui.dp(this, 12), 0, 0);
        LinearLayout r = Ui.row(this);
        r.addView(Ui.text(this, title, 13, Ui.SUB, Ui.MEDIUM), Ui.weight(1));
        TextView val = Ui.text(this, fmt.f(value), 13, Ui.CYAN, Ui.MEDIUM);
        r.addView(val);
        box.addView(r);
        SeekBar sb = new SeekBar(this);
        sb.setMax(max - min);
        sb.setProgress(value - min);
        sb.setProgressTintList(android.content.res.ColorStateList.valueOf(Ui.CYAN));
        sb.setThumbTintList(android.content.res.ColorStateList.valueOf(Color.WHITE));
        sb.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            public void onProgressChanged(SeekBar s, int v, boolean user) {
                val.setText(fmt.f(v + min));
                if (!user) return;
                p.edit().putInt(key, v + min).apply();
                syncHyper();
            }
            public void onStartTrackingTouch(SeekBar s) {}
            public void onStopTrackingTouch(SeekBar s) { Engine.applyOptions(MainActivity.this); }
        });
        box.addView(sb);
        return box;
    }

    /** Keep the master switch, the segments, the preview and the cost hint in step with the prefs. */
    private void syncHyper() {
        if (hyperSwitch == null) return;
        syncing = true;
        hyperSwitch.setChecked(Prefs.hyperRealistic(this));
        passesSeg.select(Prefs.passes(this));
        upscalerSeg.select(Prefs.upscaler(this));
        lookSeg.select(Prefs.look(this));
        syncing = false;
        preview.update(Prefs.look(this), Prefs.lookStrength(this) / 100f, Prefs.sharpenValue(this), Prefs.neural(this) / 100f);
        String[] passCost = {"lightest", "standard", "about 2x synth cost", "about 2x synth + temporal motion",
                "Hyper + learned blend at uncertain pixels"};
        String[] lookInfo = {"", " · Natural: gentle local contrast", " · Vivid: punchy colour", " · Cinema: film grade, warm, bloom",
                " · Photoreal: local tone mapping, contact-shadow depth, highlight shine, steady over time"};
        String s = "Passes: " + passCost[Prefs.passes(this)] + lookInfo[Prefs.look(this)];
        if (Prefs.upscaler(this) == 1) s += " · Aero SR renders at screen resolution";
        if (Prefs.neural(this) > 0) s += " · AI realism: a 187k-weight network re-lights each frame toward real photos";
        if (Prefs.look(this) != 0 || Prefs.upscaler(this) == 1)
            s += " · post passes also apply when the game already matches your refresh rate";
        costLine.setText(s);
    }

    private void styleSwitch(Switch s) {
        s.setThumbTintList(android.content.res.ColorStateList.valueOf(Color.WHITE));
        s.setTrackTintList(new android.content.res.ColorStateList(
                new int[][] {new int[] {android.R.attr.state_checked}, new int[] {}}, new int[] {Ui.CYAN, Ui.DIM}));
    }

    // ---------------------------------------------------------------- settings
    private void buildSettings() {
        Section sec = new Section(this, "Settings", "Capture, refresh rate, anti-ghosting", "sec_settings", false);
        LinearLayout card = sec.body();
        label(card, "Capture resolution");
        card.addView(new Segmented(this, new String[] {"50%", "67%", "100%"}, Prefs.quality(this),
                i -> p.edit().putInt(Prefs.QUALITY, i).apply()));
        label(card, "Output refresh");
        int[] hz = Prefs.REFRESH_OPTIONS;
        String[] hzNames = new String[hz.length];
        int cur = 0;
        for (int i = 0; i < hz.length; ++i) {
            hzNames[i] = hz[i] + " Hz";
            if (hz[i] == Prefs.refresh(this)) cur = i;
        }
        card.addView(new Segmented(this, hzNames, cur, i -> {
            p.edit().putInt(Prefs.REFRESH, hz[i]).apply();
            demo.setScreenHz(hz[i]);
            Engine.applyOptions(this);
        }));
        label(card, "Anti-ghosting");
        card.addView(new Segmented(this, new String[] {"Normal", "Strong"}, Prefs.antiGhost(this), i -> {
            p.edit().putInt(Prefs.ANTI_GHOST, i).apply();
            Engine.applyOptions(this);
        }));
        TextView hint = Ui.text(this, "Strong shows one clean frame where fast objects overlap instead of blending "
                + "two (less haze). Lower capture resolution + Aero SR = less GPU work, still sharp. Best smoothness: "
                + "cap the game at half the refresh (60 fps → 120 Hz).", 12, Ui.SUB, null);
        hint.setPadding(0, Ui.dp(this, 10), 0, 0);
        card.addView(hint);
        col.addView(sec, Ui.cardLp(this));
    }

    private void label(LinearLayout card, String s) {
        TextView t = Ui.text(this, s, 13, Ui.SUB, Ui.MEDIUM);
        t.setPadding(0, Ui.dp(this, card.getChildCount() > 2 ? 14 : 2), 0, Ui.dp(this, 6));
        card.addView(t);
    }

    // ------------------------------------------------------------------- games
    private void buildGames() {
        Section sec = new Section(this, "Games", "Tap to turn the overlay on or off per game", "sec_games", false);
        LinearLayout card = sec.body();
        PackageManager pm = getPackageManager();
        LinearLayout r = null;
        int n = 0;
        for (String[] k : GameProfiles.KNOWN) {
            if (k[0].endsWith(".debug")) continue;
            if (n % 3 == 0) {
                r = Ui.row(this);
                r.setPadding(0, n == 0 ? 0 : Ui.dp(this, 8), 0, 0);
                card.addView(r);
            }
            gameTile(r, pm, k[0], k[1], n % 3 != 0);
            ++n;
        }
        while (n % 3 != 0) {  // keep the last row aligned
            r.addView(new View(this), Ui.weight(1));
            ++n;
        }
        LinearLayout last = Ui.row(this);
        last.setPadding(0, Ui.dp(this, 14), 0, 0);
        lastAppLabel = Ui.text(this, "", 13, Ui.SUB, null);
        last.addView(lastAppLabel, Ui.weight(1));
        last.addView(Ui.pill(this, "Add it", false, v -> {
            String pkg = lastSeenPkg;
            if (pkg == null) return;
            String curList = Prefs.extraPkgs(this).trim();
            if (!("," + curList + ",").contains("," + pkg + ",")) {
                p.edit().putString(Prefs.EXTRA_PKGS, curList.isEmpty() ? pkg : curList + "," + pkg).apply();
                toast(GameProfiles.label(pkg) + " added");
            }
        }));
        card.addView(last);
        card.addView(switchRow("Run over every app", "Not only the games above", Prefs.ALL_APPS, false));
        col.addView(sec, Ui.cardLp(this));
    }

    private void gameTile(LinearLayout row, PackageManager pm, String pkg, String name, boolean gapBefore) {
        LinearLayout t = new LinearLayout(this);
        t.setOrientation(LinearLayout.VERTICAL);
        t.setGravity(Gravity.CENTER_HORIZONTAL);
        int pd = Ui.dp(this, 10);
        t.setPadding(pd, pd, pd, pd);
        Drawable icon = null;
        boolean installed;
        try {
            icon = pm.getApplicationIcon(pkg);
            installed = true;
        } catch (PackageManager.NameNotFoundException e) {
            installed = false;
        }
        FrameLayout iconBox = new FrameLayout(this);
        ImageView iv = new ImageView(this);
        if (icon != null) iv.setImageDrawable(icon);
        else iv.setImageResource(R.drawable.ic_launcher);
        iconBox.addView(iv, new FrameLayout.LayoutParams(Ui.dp(this, 44), Ui.dp(this, 44)));
        t.addView(iconBox);
        TextView nm = Ui.text(this, name.replace(" (Bedrock)", ""), 12, Ui.TEXT, Ui.MEDIUM);
        nm.setGravity(Gravity.CENTER);
        nm.setMaxLines(2);
        nm.setPadding(0, Ui.dp(this, 6), 0, 0);
        t.addView(nm);
        TextView state = Ui.text(this, "", 11, Ui.SUB, null);
        state.setGravity(Gravity.CENTER);
        t.addView(state);
        final boolean inst = installed;
        Runnable paint = () -> {
            boolean on = !GameProfiles.isDisabled(this, pkg);
            t.setBackground(Ui.ripple(Ui.rounded(on ? 0xFF161C2B : 0xFF10131B, Ui.dp(this, 16),
                    on ? Ui.blend(Ui.CYAN, Ui.CARD, 0.55f) : Ui.CARD_STROKE, Ui.dp(this, 1))));
            t.setAlpha(inst ? 1f : 0.45f);
            iv.setAlpha(on ? 1f : 0.35f);
            state.setText(!inst ? "not installed" : on ? "on" : "off");
            state.setTextColor(on && inst ? Ui.CYAN : Ui.SUB);
        };
        paint.run();
        gameTileRefreshers.add(paint);
        t.setOnClickListener(v -> {
            v.performHapticFeedback(HapticFeedbackConstants.CLOCK_TICK);
            GameProfiles.setDisabled(this, pkg, !GameProfiles.isDisabled(this, pkg));
            paint.run();
        });
        LinearLayout.LayoutParams lp = Ui.weight(1);
        if (gapBefore) lp.setMarginStart(Ui.dp(this, 8));
        row.addView(t, lp);
    }

    // ---------------------------------------------------------------- advanced
    private void buildAdvanced() {
        Section sec = new Section(this, "Advanced", "Overlay HUD, root, debugging", "sec_adv", false);
        LinearLayout card = sec.body();
        card.addView(switchRow("In-game HUD", "Floating panel over the game: tap to expand, drag to move, long-press to hide",
                Prefs.STATS, true));
        card.addView(switchRow("Force high refresh (root)", "Raises the system refresh floor while running; restored on stop",
                Prefs.FORCE_HZ, true));
        card.addView(switchRow("Tint generated frames", "Magenta flicker = generation is working", Prefs.TINT, false));
        card.addView(switchRow("Touch-safe overlay", "80% opacity, only if touches don't reach the game", Prefs.TOUCH_SAFE, false));
        TextView l = Ui.text(this, "Extra package names (comma separated)", 13, Ui.SUB, Ui.MEDIUM);
        l.setPadding(0, Ui.dp(this, 12), 0, Ui.dp(this, 6));
        card.addView(l);
        EditText extra = new EditText(this);
        extra.setText(Prefs.extraPkgs(this));
        extra.setSingleLine(true);
        extra.setTextColor(Ui.TEXT);
        extra.setHintTextColor(Ui.DIM);
        extra.setHint("com.example.game");
        extra.setTextSize(13);
        int pd = Ui.dp(this, 12);
        extra.setPadding(pd, pd, pd, pd);
        extra.setBackground(Ui.rounded(0xFF0F121A, Ui.dp(this, 12), Ui.CARD_STROKE, Ui.dp(this, 1)));
        extra.addTextChangedListener(new TextWatcher() {
            public void beforeTextChanged(CharSequence s, int a, int b, int c) {}
            public void onTextChanged(CharSequence s, int a, int b, int c) {}
            public void afterTextChanged(Editable s) { p.edit().putString(Prefs.EXTRA_PKGS, s.toString()).apply(); }
        });
        card.addView(extra);
        col.addView(sec, Ui.cardLp(this));
    }

    private LinearLayout switchRow(String title, String sub, String key, boolean def) {
        LinearLayout r = Ui.row(this);
        r.setPadding(0, Ui.dp(this, 8), 0, Ui.dp(this, 8));
        LinearLayout t = new LinearLayout(this);
        t.setOrientation(LinearLayout.VERTICAL);
        t.addView(Ui.text(this, title, 14, Ui.TEXT, Ui.MEDIUM));
        if (sub != null) t.addView(Ui.text(this, sub, 12, Ui.SUB, null));
        r.addView(t, Ui.weight(1));
        Switch s = new Switch(this);
        s.setChecked(p.getBoolean(key, def));
        styleSwitch(s);
        s.setOnCheckedChangeListener((v, on) -> {
            p.edit().putBoolean(key, on).apply();
            Engine.applyOptions(this);
        });
        r.addView(s);
        r.setOnClickListener(v -> s.toggle());
        return r;
    }

    // ----------------------------------------------------------------- refresh
    @Override
    protected void onResume() {
        super.onResume();
        if (space != null) space.setRunning(true);
        main.post(tick);
    }

    @Override
    protected void onPause() {
        super.onPause();
        if (space != null) space.setRunning(false);
        main.removeCallbacks(tick);
    }

    private void refresh() {
        boolean overlay = overlayEnabled();
        boolean running = Engine.running();
        boolean paused = running && !Prefs.enabled(this);

        int pillColor;
        String pill;
        if (!overlay) { pill = "● Setup needed"; pillColor = Ui.AMBER; }
        else if (paused) { pill = "● Paused"; pillColor = Ui.AMBER; }
        else if (running) { pill = "● Running"; pillColor = Ui.GREEN; }
        else { pill = "● Ready"; pillColor = Ui.CYAN; }
        statusPill.setText(pill);
        statusPill.setTextColor(pillColor);
        statusPill.setBackground(Ui.rounded(Ui.blend(pillColor, Ui.BG, 0.85f), Ui.dp(this, 14), 0, 0));

        power.setState(paused ? PowerButton.State.PAUSED : running ? PowerButton.State.RUNNING : PowerButton.State.IDLE,
                running ? "tap to stop" : "tap to start");
        heroHint.setText(running ? "Open your game — the overlay turns on by itself"
                                 : "Then choose “A single app” → your game");
        pauseChip.setVisibility(running ? View.VISIBLE : View.GONE);
        pauseChip.setText(paused ? "Resume" : "Pause");

        float[] m = Engine.metrics();
        if (m != null && m.length > 12 && m[12] > 0.5f) {
            heroHint.setText("Capture loop detected: Aero was recording its own overlay. Stop, start again and choose "
                    + "“A single app” → your game (not the entire screen).");
            heroHint.setTextColor(Ui.RED);
        } else {
            heroHint.setTextColor(Ui.SUB);
        }
        gauge.update(m, Prefs.refresh(this));
        boolean live = m != null && m[11] > 0.5f;
        lagTile.setText(live ? Math.round(m[8]) + " ms" : "--");
        gpuTile.setText(live ? String.format(java.util.Locale.US, "%.1f ms", m[7]) : "--");
        modeTile.setText(!live ? "--" : m[5] > 50 ? "pass" : m[9] >= 2 ? "x" + Math.round(m[9]) : "free");

        setupList.removeAllViews();
        setupItem(overlay, "Overlay service", overlay ? "Enabled" : "Accessibility → Installed apps → Aero FrameGen");
        boolean notif = Build.VERSION.SDK_INT < 33
                || checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) == PackageManager.PERMISSION_GRANTED;
        setupItem(notif, "Notifications", notif ? "Allowed (pause / stop controls)" : "Asked when you press Start");
        setupCard.setVisibility(overlay && notif ? View.GONE : View.VISIBLE);

        lastSeenPkg = OverlayService.lastForegroundPkg;
        lastAppLabel.setText("Last app seen: " + (lastSeenPkg == null ? "—" : GameProfiles.label(lastSeenPkg)));
    }

    private boolean overlayEnabled() {
        String enabled = Settings.Secure.getString(getContentResolver(), Settings.Secure.ENABLED_ACCESSIBILITY_SERVICES);
        return enabled != null && enabled.contains(RootHelper.component(this));
    }

    // ------------------------------------------------------------------- start
    private void start() {
        if (Build.VERSION.SDK_INT >= 33
                && checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED)
            requestPermissions(new String[] {Manifest.permission.POST_NOTIFICATIONS}, 2);
        if (!OverlayService.connected) toast("Enable the overlay service first (Setup)");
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
        main.postDelayed(this::refresh, 300);
    }

    private void toast(String s) { Toast.makeText(this, s, Toast.LENGTH_SHORT).show(); }
}
