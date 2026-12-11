package com.aero.framegen;

import android.content.Context;
import android.view.Surface;
import java.util.concurrent.CopyOnWriteArrayList;

/** Process-wide owner of the native frame generator, shared by both services. */
final class Engine {
    interface Listener {
        void onEngineStateChanged();
    }

    private static long handle;
    private static Surface output;
    private static final CopyOnWriteArrayList<Listener> listeners = new CopyOnWriteArrayList<>();

    private Engine() {}

    static synchronized boolean start(Context c, int width, int height) {
        if (handle != 0) stop();
        handle = NativeBridge.nativeCreate(width, height);
        if (handle == 0) return false;
        applyOptions(c);
        notifyListeners();
        return true;
    }

    static synchronized Surface inputSurface() {
        return handle != 0 ? NativeBridge.nativeInputSurface(handle) : null;
    }

    static synchronized void stop() {
        if (handle != 0) {
            NativeBridge.nativeDestroy(handle);
            handle = 0;
            output = null;
        }
        notifyListeners();
    }

    static synchronized boolean running() {
        return handle != 0;
    }

    static synchronized boolean attachOutput(Surface s) {
        if (handle == 0) return false;
        output = s;
        return NativeBridge.nativeSetOutput(handle, s);
    }

    static synchronized void detachOutput() {
        if (handle != 0 && output != null) NativeBridge.nativeSetOutput(handle, null);
        output = null;
    }

    static synchronized void applyOptions(Context c) {
        if (handle != 0)
            NativeBridge.nativeSetOptions(handle, Prefs.enabled(c), Prefs.tint(c), Prefs.refresh(c), Prefs.antiGhost(c),
                    Prefs.passes(c), Prefs.upscaler(c), Prefs.look(c), Prefs.lookStrength(c) / 100f, Prefs.sharpenValue(c),
                    Prefs.neural(c) / 100f);
    }

    /** Live numbers for the app screen, or null when not running. */
    static synchronized float[] metrics() {
        return handle != 0 ? NativeBridge.nativeMetrics(handle) : null;
    }

    static synchronized String stats() {
        return handle != 0 ? NativeBridge.nativeStats(handle) : "stopped";
    }

    static String lastError() {
        return NativeBridge.nativeLastError();
    }

    static void addListener(Listener l) { listeners.add(l); }
    static void removeListener(Listener l) { listeners.remove(l); }

    private static void notifyListeners() {
        for (Listener l : listeners) l.onEngineStateChanged();
    }
}
