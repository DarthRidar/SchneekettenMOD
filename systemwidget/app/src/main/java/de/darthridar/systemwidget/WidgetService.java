package de.darthridar.systemwidget;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.pm.ServiceInfo;
import android.os.Build;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.IBinder;
import android.os.PowerManager;

/** Foreground-Dienst: misst im Intervall, solange der Bildschirm an ist, und aktualisiert das Widget. */
public class WidgetService extends Service {

    private static final String CHANNEL = "sys";
    private HandlerThread thread;
    private Handler handler;
    private volatile boolean screenOn = true;

    private final Runnable tick = new Runnable() {
        @Override
        public void run() {
            handler.removeCallbacks(this);
            if (!screenOn) return;
            try {
                Sensors.Snapshot s = Sensors.collect(getApplicationContext());
                SysWidgetProvider.last = s;
                SysWidgetProvider.render(getApplicationContext(), s);
            } catch (Throwable ignored) {
                // Ein fehlgeschlagener Messzyklus darf den Dienst nicht beenden.
            }
            handler.postDelayed(this, interval());
        }
    };

    private final BroadcastReceiver screenReceiver = new BroadcastReceiver() {
        @Override
        public void onReceive(Context c, Intent i) {
            if (Intent.ACTION_SCREEN_OFF.equals(i.getAction())) {
                screenOn = false;
                handler.removeCallbacks(tick);
            } else {
                screenOn = true;
                handler.removeCallbacks(tick);
                handler.post(tick);
            }
        }
    };

    static void start(Context c) {
        try {
            c.startForegroundService(new Intent(c, WidgetService.class));
        } catch (Throwable ignored) {
            // Start aus dem Hintergrund verweigert -> nächster Start über App/Widget
        }
    }

    private long interval() {
        return Sensors.prefs(this).getInt("interval", 2000);
    }

    @Override
    public void onCreate() {
        super.onCreate();
        NotificationManager nm = getSystemService(NotificationManager.class);
        nm.createNotificationChannel(new NotificationChannel(
                CHANNEL, "System-Widget", NotificationManager.IMPORTANCE_MIN));
        Notification n = new Notification.Builder(this, CHANNEL)
                .setSmallIcon(R.drawable.ic_stat)
                .setContentTitle(getString(R.string.notif_title))
                .setContentText(getString(R.string.notif_text))
                .setOngoing(true)
                .setContentIntent(PendingIntent.getActivity(this, 0,
                        new Intent(this, MainActivity.class), PendingIntent.FLAG_IMMUTABLE))
                .build();
        if (Build.VERSION.SDK_INT >= 34) {
            startForeground(1, n, ServiceInfo.FOREGROUND_SERVICE_TYPE_SPECIAL_USE);
        } else {
            startForeground(1, n);
        }

        thread = new HandlerThread("sysmon");
        thread.start();
        handler = new Handler(thread.getLooper());

        PowerManager pm = getSystemService(PowerManager.class);
        screenOn = pm == null || pm.isInteractive();
        IntentFilter f = new IntentFilter();
        f.addAction(Intent.ACTION_SCREEN_ON);
        f.addAction(Intent.ACTION_SCREEN_OFF);
        f.addAction(Intent.ACTION_USER_PRESENT);
        registerReceiver(screenReceiver, f);
        handler.post(tick);
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        handler.removeCallbacks(tick);
        handler.post(tick); // sofort messen (z. B. nach geändertem Intervall)
        return START_STICKY;
    }

    @Override
    public void onDestroy() {
        try { unregisterReceiver(screenReceiver); } catch (Throwable ignored) { }
        if (handler != null) handler.removeCallbacksAndMessages(null);
        if (thread != null) thread.quitSafely();
        super.onDestroy();
    }

    @Override
    public IBinder onBind(Intent intent) {
        return null;
    }
}
