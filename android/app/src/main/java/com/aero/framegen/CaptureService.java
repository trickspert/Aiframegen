package com.aero.framegen;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.hardware.display.DisplayManager;
import android.hardware.display.VirtualDisplay;
import android.media.projection.MediaProjection;
import android.media.projection.MediaProjectionManager;
import android.os.Build;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.IBinder;
import android.util.DisplayMetrics;
import android.util.Log;
import android.view.Display;
import android.view.Surface;
import android.widget.Toast;

/**
 * Foreground service that owns the MediaProjection. The VirtualDisplay renders
 * the captured game straight into the native AImageReader (no Java copies).
 */
public class CaptureService extends Service {
    static final String EXTRA_CODE = "code";
    static final String EXTRA_DATA = "data";
    static final String ACTION_STOP = "com.aero.framegen.STOP";
    static final String ACTION_TOGGLE = "com.aero.framegen.TOGGLE";
    private static final String CHANNEL = "capture";
    private static final String TAG = "AeroFG";

    private MediaProjection projection;
    private VirtualDisplay display;
    private HandlerThread thread;

    private final MediaProjection.Callback projectionCallback = new MediaProjection.Callback() {
        @Override
        public void onStop() {
            Log.i(TAG, "projection stopped by system/user");
            stopSelf();
        }
    };

    @Override
    public IBinder onBind(Intent intent) {
        return null;
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        if (intent == null) {
            stopSelf();
            return START_NOT_STICKY;
        }
        if (ACTION_STOP.equals(intent.getAction())) {
            stopSelf();
            return START_NOT_STICKY;
        }
        if (ACTION_TOGGLE.equals(intent.getAction())) {
            if (projection == null) {  // not running: nothing to pause, don't leave a stale "paused" setting
                stopSelf();
                return START_NOT_STICKY;
            }
            boolean on = !Prefs.enabled(this);
            Prefs.get(this).edit().putBoolean(Prefs.ENABLED, on).apply();
            Engine.applyOptions(this);
            updateNotification();
            return START_NOT_STICKY;
        }
        if (projection != null) return START_NOT_STICKY;
        // Pause only lasts for one session: every Start begins with generation on.
        Prefs.get(this).edit().putBoolean(Prefs.ENABLED, true).apply();

        // Must be in the foreground with type mediaProjection before getMediaProjection().
        if (Build.VERSION.SDK_INT >= 29)
            startForeground(1, buildNotification(), ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PROJECTION);
        else
            startForeground(1, buildNotification());

        int code = intent.getIntExtra(EXTRA_CODE, 0);
        Intent data = Build.VERSION.SDK_INT >= 33 ? intent.getParcelableExtra(EXTRA_DATA, Intent.class)
                                                  : intent.getParcelableExtra(EXTRA_DATA);
        MediaProjectionManager mpm = (MediaProjectionManager) getSystemService(MEDIA_PROJECTION_SERVICE);
        projection = data != null ? mpm.getMediaProjection(code, data) : null;
        if (projection == null) {
            fail("Screen capture permission was not granted");
            return START_NOT_STICKY;
        }
        thread = new HandlerThread("aerofg-capture");
        thread.start();
        Handler handler = new Handler(thread.getLooper());
        projection.registerCallback(projectionCallback, handler);  // required before createVirtualDisplay (API 34)

        // Games run landscape: capture in landscape at the chosen scale.
        DisplayMetrics m = new DisplayMetrics();
        Display d = ((DisplayManager) getSystemService(DISPLAY_SERVICE)).getDisplay(Display.DEFAULT_DISPLAY);
        d.getRealMetrics(m);
        float scale = Prefs.CAPTURE_SCALE[Math.max(0, Math.min(2, Prefs.quality(this)))];
        int longSide = Math.max(m.widthPixels, m.heightPixels), shortSide = Math.min(m.widthPixels, m.heightPixels);
        int w = Math.round(longSide * scale) & ~1, h = Math.round(shortSide * scale) & ~1;

        if (!Engine.start(this, w, h)) {
            fail("Frame generator failed to start: " + Engine.lastError());
            return START_NOT_STICKY;
        }
        Surface input = Engine.inputSurface();
        display = projection.createVirtualDisplay("AeroFrameGen", w, h, m.densityDpi,
                DisplayManager.VIRTUAL_DISPLAY_FLAG_AUTO_MIRROR, input, null, handler);
        Log.i(TAG, "capturing " + w + "x" + h);
        if (Prefs.forceHz(this)) {
            final int hz = Prefs.refresh(this);
            new Thread(() -> Log.i(TAG, "force " + hz + " Hz with root: " + RootHelper.forceRefresh(this, hz))).start();
        }
        return START_NOT_STICKY;
    }

    private void fail(String msg) {
        Log.e(TAG, msg);
        new Handler(getMainLooper()).post(() -> Toast.makeText(getApplicationContext(), msg, Toast.LENGTH_LONG).show());
        stopSelf();
    }

    @Override
    public void onDestroy() {
        new Thread(() -> RootHelper.restoreRefresh(getApplicationContext())).start();
        if (display != null) display.release();
        display = null;
        Engine.stop();
        if (projection != null) {
            projection.unregisterCallback(projectionCallback);
            projection.stop();
        }
        projection = null;
        if (thread != null) thread.quitSafely();
        super.onDestroy();
    }

    private void updateNotification() {
        NotificationManager nm = getSystemService(NotificationManager.class);
        nm.notify(1, buildNotification());
    }

    private Notification buildNotification() {
        NotificationManager nm = getSystemService(NotificationManager.class);
        if (nm.getNotificationChannel(CHANNEL) == null)
            nm.createNotificationChannel(new NotificationChannel(CHANNEL, "Frame generation", NotificationManager.IMPORTANCE_LOW));
        int piFlags = PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT;
        PendingIntent stop = PendingIntent.getService(this, 1, new Intent(this, CaptureService.class).setAction(ACTION_STOP), piFlags);
        PendingIntent toggle = PendingIntent.getService(this, 2, new Intent(this, CaptureService.class).setAction(ACTION_TOGGLE), piFlags);
        PendingIntent open = PendingIntent.getActivity(this, 3, new Intent(this, MainActivity.class), piFlags);
        boolean on = Prefs.enabled(this);
        return new Notification.Builder(this, CHANNEL)
                .setSmallIcon(R.drawable.ic_stat)
                .setContentTitle(on ? "Frame generation ON" : "Frame generation paused")
                .setContentText("Open a supported game. Tap to configure.")
                .setContentIntent(open)
                .setOngoing(true)
                .addAction(new Notification.Action.Builder(null, on ? "Pause" : "Resume", toggle).build())
                .addAction(new Notification.Action.Builder(null, "Stop", stop).build())
                .build();
    }

    static void stop(Context c) {
        c.startService(new Intent(c, CaptureService.class).setAction(ACTION_STOP));
    }
}
