package com.aero.framegen;

import android.content.Context;

/**
 * Apps the overlay switches on for automatically. Package names marked
 * "verify" come from public listings and were not checked on a device; add
 * the real one from the "Last app seen" row in the main screen if it differs.
 */
final class GameProfiles {
    static final String[][] KNOWN = {
        {"com.roblox.client", "Roblox"},
        {"com.supercell.brawlstars", "Brawl Stars"},
        {"com.supercell.clashroyale", "Clash Royale"},
        {"com.dts.freefireth", "Free Fire"},
        {"com.tencent.ig", "PUBG Mobile"},
        {"com.miHoYo.GenshinImpact", "Genshin Impact"},
        {"com.activision.callofduty.shooter", "Call of Duty: Mobile"},
        {"com.mojang.minecraftpe", "Minecraft (Bedrock)"},
        {"net.kdt.pojavlaunch", "PojavLauncher"},
        {"net.kdt.pojavlaunch.debug", "PojavLauncher (debug)"},
        {"com.movtery.zalithlauncher", "Zalith Launcher"},  // verify
        {"org.angelauncher", "Amethyst Launcher"},          // verify
        {"com.tungsten.fcl", "Fold Craft Launcher"},        // verify
    };

    private GameProfiles() {}

    static boolean isTarget(Context c, String pkg) {
        if (pkg == null || pkg.equals(c.getPackageName())) return false;
        if (isDisabled(c, pkg)) return false;
        if (Prefs.allApps(c)) return true;
        for (String[] k : KNOWN) if (k[0].equals(pkg)) return true;
        for (String p : Prefs.extraPkgs(c).split(",")) if (p.trim().equals(pkg)) return true;
        return false;
    }

    /** Games switched off on the main screen. */
    static boolean isDisabled(Context c, String pkg) {
        return ("," + Prefs.get(c).getString(Prefs.DISABLED_PKGS, "") + ",").contains("," + pkg + ",");
    }

    static void setDisabled(Context c, String pkg, boolean off) {
        java.util.LinkedHashSet<String> set = new java.util.LinkedHashSet<>();
        for (String s : Prefs.get(c).getString(Prefs.DISABLED_PKGS, "").split(","))
            if (!s.trim().isEmpty()) set.add(s.trim());
        if (off) set.add(pkg);
        else set.remove(pkg);
        Prefs.get(c).edit().putString(Prefs.DISABLED_PKGS, String.join(",", set)).apply();
    }

    static String label(String pkg) {
        for (String[] k : KNOWN) if (k[0].equals(pkg)) return k[1];
        return pkg;
    }
}
