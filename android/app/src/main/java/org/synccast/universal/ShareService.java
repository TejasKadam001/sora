package org.synccast.universal;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.media.AudioAttributes;
import android.media.AudioFormat;
import android.media.AudioPlaybackCaptureConfiguration;
import android.media.AudioRecord;
import android.media.projection.MediaProjection;
import android.media.projection.MediaProjectionManager;
import android.os.Build;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;

/**
 * Shares the sound this phone plays (Android 10+), using the system's own "audio playback capture".
 * The user approves it once per session in the standard Android screen-capture dialog; only audio is taken.
 */
public class ShareService extends Service {
    static { System.loadLibrary("usc"); }
    static native void nativePush(short[] pcm, int frames);

    static volatile boolean running = false;
    static volatile float peak = 0;
    static volatile String error = "";
    static final String STOP = "org.synccast.universal.STOP";

    private MediaProjection projection;
    private AudioRecord rec;
    private volatile boolean stop = false;
    private Thread thread;

    @Override public int onStartCommand(Intent intent, int flags, int startId) {
        if (intent != null && STOP.equals(intent.getAction())) { stopSelf(); return START_NOT_STICKY; }
        NotificationManager nm = getSystemService(NotificationManager.class);
        nm.createNotificationChannel(new NotificationChannel("usc-share", "Sharing this phone's sound", NotificationManager.IMPORTANCE_LOW));
        PendingIntent open = PendingIntent.getActivity(this, 0, new Intent(this, MainActivity.class), PendingIntent.FLAG_IMMUTABLE);
        PendingIntent stopPi = PendingIntent.getService(this, 1, new Intent(this, ShareService.class).setAction(STOP), PendingIntent.FLAG_IMMUTABLE);
        Notification n = new Notification.Builder(this, "usc-share")
                .setContentTitle("Sora is sharing")
                .setContentText("Your phone's sound is playing on every speaker")
                .setSubText("Audio capture on")
                .setSmallIcon(R.drawable.ic_stat)
                .setLargeIcon(android.graphics.Bitmap.createScaledBitmap(android.graphics.BitmapFactory.decodeResource(getResources(), R.drawable.logo), 128, 128, true))
                .setColor(0xFF2F5F95)
                .setCategory(Notification.CATEGORY_SERVICE)
                .setContentIntent(open).setOngoing(true)
                .addAction(new Notification.Action.Builder(null, "Stop sharing", stopPi).build())
                .build();
        startForeground(2, n, ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PROJECTION);   // must come before asking for the projection

        error = "";
        if (Build.VERSION.SDK_INT < 29) { error = "Sharing this phone's sound needs Android 10 or newer."; stopSelf(); return START_NOT_STICKY; }
        try {
            int code = intent.getIntExtra("code", 0);
            Intent data = intent.getParcelableExtra("data");
            int uid = intent.getIntExtra("uid", 0);
            MediaProjectionManager mpm = (MediaProjectionManager) getSystemService(Context.MEDIA_PROJECTION_SERVICE);
            projection = mpm.getMediaProjection(code, data);
            projection.registerCallback(new MediaProjection.Callback() {
                @Override public void onStop() { stopSelf(); }
            }, new Handler(Looper.getMainLooper()));
            AudioPlaybackCaptureConfiguration.Builder cb = new AudioPlaybackCaptureConfiguration.Builder(projection);
            if (uid > 0) cb.addMatchingUid(uid);
            else {
                cb.addMatchingUsage(AudioAttributes.USAGE_MEDIA);
                cb.addMatchingUsage(AudioAttributes.USAGE_GAME);
                cb.addMatchingUsage(AudioAttributes.USAGE_UNKNOWN);
            }
            AudioFormat fmt = new AudioFormat.Builder().setEncoding(AudioFormat.ENCODING_PCM_16BIT)
                    .setSampleRate(48000).setChannelMask(AudioFormat.CHANNEL_IN_STEREO).build();
            int min = AudioRecord.getMinBufferSize(48000, AudioFormat.CHANNEL_IN_STEREO, AudioFormat.ENCODING_PCM_16BIT);
            rec = new AudioRecord.Builder().setAudioPlaybackCaptureConfig(cb.build()).setAudioFormat(fmt)
                    .setBufferSizeInBytes(Math.max(min, 48000 / 10 * 4)).build();
            rec.startRecording();
        } catch (Exception e) {
            error = "Could not start sharing: " + e.getMessage();
            stopSelf();
            return START_NOT_STICKY;
        }
        stop = false; running = true;
        thread = new Thread(() -> {
            short[] buf = new short[480 * 2];   // 10 ms
            while (!stop) {
                int got = rec.read(buf, 0, buf.length);   // blocks until audio is available
                if (got <= 0) { if (got < 0) break; continue; }
                int frames = got / 2;
                float pk = 0;
                for (int i = 0; i < got; i += 8) pk = Math.max(pk, Math.abs(buf[i]) / 32768f);
                peak = pk;
                nativePush(buf, frames);
            }
        }, "usc-capture");
        thread.setPriority(Thread.MAX_PRIORITY);
        thread.start();
        return START_NOT_STICKY;
    }

    @Override public void onDestroy() {
        stop = true; running = false;
        try { if (thread != null) thread.join(500); } catch (InterruptedException ignored) {}
        if (rec != null) { try { rec.stop(); } catch (Exception ignored) {} rec.release(); }
        if (projection != null) projection.stop();
        super.onDestroy();
    }
    @Override public IBinder onBind(Intent i) { return null; }
}
