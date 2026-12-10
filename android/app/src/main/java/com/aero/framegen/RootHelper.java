package com.aero.framegen;

import android.content.Context;
import java.io.BufferedReader;
import java.io.InputStreamReader;
import java.util.concurrent.TimeUnit;

/**
 * Optional root (KernelSU/Magisk "su") helpers. Root is used only to configure
 * this app's own permissions; nothing here touches other apps or games.
 */
final class RootHelper {
    private RootHelper() {}

    /** Runs a shell command as root. Returns stdout+stderr, or null if su failed. */
    static String run(String cmd) {
        try {
            Process p = new ProcessBuilder("su", "-c", cmd).redirectErrorStream(true).start();
            StringBuilder sb = new StringBuilder();
            try (BufferedReader r = new BufferedReader(new InputStreamReader(p.getInputStream()))) {
                String line;
                while ((line = r.readLine()) != null) sb.append(line).append('\n');
            }
            if (!p.waitFor(10, TimeUnit.SECONDS)) {
                p.destroy();
                return null;
            }
            return p.exitValue() == 0 ? sb.toString() : null;
        } catch (Exception e) {
            return null;
        }
    }

    static boolean available() {
        String out = run("id");
        return out != null && out.contains("uid=0");
    }

    static String component(Context c) {
        return c.getPackageName() + "/" + OverlayService.class.getName();
    }

    /**
     * Raises the system refresh-rate floor and ceiling (AOSP settings
     * min_refresh_rate / peak_refresh_rate) so a game's or the system's 60 Hz
     * request cannot pull the panel down while frame generation runs. The old
     * values are saved and put back by {@link #restoreRefresh}. Whether One UI
     * honours these keys is not verified: the stats line shows the real rate.
     */
    static boolean forceRefresh(Context c, int hz) {
        String min = run("settings get system min_refresh_rate");
        String peak = run("settings get system peak_refresh_rate");
        if (min == null || peak == null) return false;
        android.content.SharedPreferences p = Prefs.get(c);
        if (!p.contains(Prefs.SAVED_MIN_HZ))  // keep the user's original across restarts
            p.edit().putString(Prefs.SAVED_MIN_HZ, min.trim()).putString(Prefs.SAVED_PEAK_HZ, peak.trim()).apply();
        String v = hz + ".0";
        return run("settings put system peak_refresh_rate " + v + " && settings put system min_refresh_rate " + v) != null;
    }

    static void restoreRefresh(Context c) {
        android.content.SharedPreferences p = Prefs.get(c);
        if (!p.contains(Prefs.SAVED_MIN_HZ)) return;
        String min = p.getString(Prefs.SAVED_MIN_HZ, "null"), peak = p.getString(Prefs.SAVED_PEAK_HZ, "null");
        String cmd = (min.equals("null") || min.isEmpty() ? "settings delete system min_refresh_rate" : "settings put system min_refresh_rate " + min)
                + " ; " + (peak.equals("null") || peak.isEmpty() ? "settings delete system peak_refresh_rate" : "settings put system peak_refresh_rate " + peak);
        if (run(cmd) != null) p.edit().remove(Prefs.SAVED_MIN_HZ).remove(Prefs.SAVED_PEAK_HZ).apply();
    }

    /** Adds our accessibility service to the enabled list without removing others. */
    static boolean enableOverlayService(Context c) {
        String comp = component(c);
        String cur = run("settings get secure enabled_accessibility_services");
        if (cur == null) return false;
        cur = cur.trim();
        String next;
        if (cur.isEmpty() || cur.equals("null")) next = comp;
        else if (cur.contains(comp)) next = cur;
        else next = cur + ":" + comp;
        return run("settings put secure enabled_accessibility_services '" + next + "'") != null
                && run("settings put secure accessibility_enabled 1") != null;
    }
}
