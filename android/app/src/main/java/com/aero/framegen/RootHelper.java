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
