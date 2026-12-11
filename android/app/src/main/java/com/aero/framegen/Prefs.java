package com.aero.framegen;

import android.content.Context;
import android.content.SharedPreferences;

/** All user settings in one place. */
final class Prefs {
    static final String FILE = "aerofg";
    static final String QUALITY = "quality";        // 0 performance, 1 balanced, 2 quality
    static final String REFRESH = "refresh";        // target output Hz
    static final String ENABLED = "enabled";        // false = pass-through (A/B compare)
    static final String TINT = "tint";              // debug: tint generated frames
    static final String STATS = "stats";            // small stats overlay
    static final String ALL_APPS = "all_apps";      // run over any app, not only known games
    static final String EXTRA_PKGS = "extra_pkgs";  // comma-separated package names
    static final String TOUCH_SAFE = "touch_safe";  // window alpha 0.8 fallback for touch pass-through
    static final String DISABLED_PKGS = "disabled_pkgs";  // known games switched off by the user
    static final String ANTI_GHOST = "anti_ghost";  // 0 normal, 1 strong
    static final String FORCE_HZ = "force_hz";      // root: raise the system minimum refresh rate while running
    static final String SAVED_MIN_HZ = "saved_min_hz", SAVED_PEAK_HZ = "saved_peak_hz";  // values to restore
    static final String PASSES = "passes";          // frame generation passes: 0 fast, 1 balanced, 2 quality, 3 hyper, 4 ai
    static final String UPSCALER = "upscaler";      // 0 stretch, 1 Aero SR
    static final String LOOK = "look";              // 0 off, 1 natural, 2 vivid, 3 cinematic, 4 hyper-real
    static final String LOOK_STRENGTH = "look_strength";  // percent, 0..150
    static final String SHARPEN = "sharpen";        // -1 auto (preset), else percent 0..100
    static final String NEURAL = "neural";          // AI realism (Neural Look) strength, percent 0..100

    static final float[] CAPTURE_SCALE = {0.5f, 0.67f, 1.0f};
    static final String[] QUALITY_NAMES = {"Performance (50% capture)", "Balanced (67% capture)", "Quality (100% capture)"};
    static final int[] REFRESH_OPTIONS = {60, 90, 120, 144};

    private Prefs() {}

    static SharedPreferences get(Context c) {
        return c.getSharedPreferences(FILE, Context.MODE_PRIVATE);
    }

    static int quality(Context c) { return get(c).getInt(QUALITY, 1); }
    static int refresh(Context c) { return get(c).getInt(REFRESH, 120); }
    static boolean enabled(Context c) { return get(c).getBoolean(ENABLED, true); }
    static boolean tint(Context c) { return get(c).getBoolean(TINT, false); }
    static boolean stats(Context c) { return get(c).getBoolean(STATS, true); }
    static boolean allApps(Context c) { return get(c).getBoolean(ALL_APPS, false); }
    static String extraPkgs(Context c) { return get(c).getString(EXTRA_PKGS, ""); }
    static boolean touchSafe(Context c) { return get(c).getBoolean(TOUCH_SAFE, false); }
    static int antiGhost(Context c) { return get(c).getInt(ANTI_GHOST, 0); }
    static boolean forceHz(Context c) { return get(c).getBoolean(FORCE_HZ, true); }
    static int passes(Context c) { return get(c).getInt(PASSES, 1); }
    static int upscaler(Context c) { return get(c).getInt(UPSCALER, 0); }
    static int look(Context c) { return get(c).getInt(LOOK, 0); }
    static int lookStrength(Context c) { return get(c).getInt(LOOK_STRENGTH, 100); }
    static int sharpen(Context c) { return get(c).getInt(SHARPEN, -1); }
    static int neural(Context c) { return get(c).getInt(NEURAL, 0); }
    static float sharpenValue(Context c) { int s = sharpen(c); return s < 0 ? -1f : s / 100f; }
    /** Hyper Realistic = every quality pass + Aero SR + the Hyper-real look. */
    static boolean hyperRealistic(Context c) { return passes(c) == 4 && upscaler(c) == 1 && look(c) == 4 && neural(c) > 0; }
}
