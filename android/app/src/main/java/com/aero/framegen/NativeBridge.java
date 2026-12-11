package com.aero.framegen;

import android.view.Surface;

/** JNI entry points, implemented in app/src/main/cpp/jni_bridge.cpp. */
final class NativeBridge {
    static {
        System.loadLibrary("aerofg");
    }

    private NativeBridge() {}

    /** Creates the Vulkan engine for a capture of width x height. Returns 0 on failure. */
    static native long nativeCreate(int width, int height);
    /** Surface to hand to MediaProjection.createVirtualDisplay. */
    static native Surface nativeInputSurface(long handle);
    /** Attach the overlay surface (null detaches). */
    static native boolean nativeSetOutput(long handle, Surface surface);
    /** See jni_bridge.cpp nMetrics for the layout. */
    static native float[] nativeMetrics(long handle);
    static native void nativeSetOptions(long handle, boolean enabled, boolean debugTint, float refreshHz, int antiGhost,
            int passes, int upscaler, int look, float lookStrength, float sharpen, float neural);

    /** CPU reference of the look/upscale passes on an ARGB image (for the in-app before/after preview). */
    static native int[] nativePostPreview(int[] argb, int w, int h, int look, int upscaler, float strength, float sharpen,
            float neural);
    static native String nativeStats(long handle);
    static native void nativeDestroy(long handle);
    static native String nativeLastError();
}
