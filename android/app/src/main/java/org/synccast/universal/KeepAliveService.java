package org.synccast.universal;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.os.IBinder;

/** Only keeps the app alive with the screen off; the audio itself lives in the native code. */
public class KeepAliveService extends Service {
    @Override public int onStartCommand(Intent intent, int flags, int startId) {
        NotificationManager nm = getSystemService(NotificationManager.class);
        nm.createNotificationChannel(new NotificationChannel("usc", "Listening in sync", NotificationManager.IMPORTANCE_LOW));
        PendingIntent pi = PendingIntent.getActivity(this, 0, new Intent(this, MainActivity.class), PendingIntent.FLAG_IMMUTABLE);
        String host = intent != null && intent.getStringExtra("host") != null ? intent.getStringExtra("host") : "your host";
        PendingIntent leave = PendingIntent.getActivity(this, 2, new Intent(this, MainActivity.class).setAction("org.synccast.universal.LEAVE"), PendingIntent.FLAG_IMMUTABLE);
        android.graphics.Bitmap big = android.graphics.BitmapFactory.decodeResource(getResources(), R.drawable.logo);
        Notification n = new Notification.Builder(this, "usc")
                .setContentTitle("Sora is playing")
                .setContentText(intent != null && intent.getStringExtra("title") != null && !intent.getStringExtra("title").isEmpty() ? intent.getStringExtra("title") + " \u00b7 " + host : "In sync with " + host)
                .setSubText("Listening")
                .setSmallIcon(R.drawable.ic_stat)
                .setLargeIcon(android.graphics.Bitmap.createScaledBitmap(big, 128, 128, true))
                .setColor(0xFF2F5F95).setColorized(false)
                .setCategory(Notification.CATEGORY_SERVICE)
                .setContentIntent(pi).setOngoing(true)
                .addAction(new Notification.Action.Builder(null, "Leave", leave).build())
                .build();
        startForeground(1, n, ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PLAYBACK);
        return START_NOT_STICKY;
    }
    @Override public IBinder onBind(Intent i) { return null; }
}
