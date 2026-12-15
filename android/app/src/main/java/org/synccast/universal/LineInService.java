package org.synccast.universal;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.media.AudioFormat;
import android.media.AudioRecord;
import android.media.MediaRecorder;
import android.os.IBinder;

/** Sends what comes into this phone's audio input (a cable into a USB audio adapter, or the microphone) to the speakers. */
public class LineInService extends Service {
    static volatile boolean running = false;
    static volatile float peak = 0;
    static volatile String error = "";
    static final String STOP = "org.synccast.universal.LINEIN_STOP";
    private AudioRecord rec;
    private volatile boolean stop = false;
    private Thread thread;

    @Override public int onStartCommand(Intent intent, int flags, int startId) {
        if (intent != null && STOP.equals(intent.getAction())) { stopSelf(); return START_NOT_STICKY; }
        NotificationManager nm = getSystemService(NotificationManager.class);
        nm.createNotificationChannel(new NotificationChannel("usc-linein", "Line-in", NotificationManager.IMPORTANCE_LOW));
        PendingIntent open = PendingIntent.getActivity(this, 0, new Intent(this, MainActivity.class), PendingIntent.FLAG_IMMUTABLE);
        PendingIntent stopPi = PendingIntent.getService(this, 5, new Intent(this, LineInService.class).setAction(STOP), PendingIntent.FLAG_IMMUTABLE);
        Notification n = new Notification.Builder(this, "usc-linein")
                .setContentTitle("Sora is sending line-in").setContentText("The audio input is playing on every speaker")
                .setSubText("Audio input on").setSmallIcon(R.drawable.ic_stat)
                .setLargeIcon(android.graphics.Bitmap.createScaledBitmap(android.graphics.BitmapFactory.decodeResource(getResources(), R.drawable.logo), 128, 128, true))
                .setColor(0xFF2F5F95).setCategory(Notification.CATEGORY_SERVICE).setContentIntent(open).setOngoing(true)
                .addAction(new Notification.Action.Builder(null, "Stop", stopPi).build()).build();
        startForeground(4, n, ServiceInfo.FOREGROUND_SERVICE_TYPE_MICROPHONE);
        error = "";
        try {
            int min = AudioRecord.getMinBufferSize(48000, AudioFormat.CHANNEL_IN_STEREO, AudioFormat.ENCODING_PCM_16BIT);
            AudioFormat fmt = new AudioFormat.Builder().setEncoding(AudioFormat.ENCODING_PCM_16BIT).setSampleRate(48000).setChannelMask(AudioFormat.CHANNEL_IN_STEREO).build();
            rec = new AudioRecord.Builder().setAudioSource(MediaRecorder.AudioSource.UNPROCESSED).setAudioFormat(fmt).setBufferSizeInBytes(Math.max(min, 48000 / 10 * 4)).build();
            if (rec.getState() != AudioRecord.STATE_INITIALIZED) {
                rec.release();
                rec = new AudioRecord.Builder().setAudioSource(MediaRecorder.AudioSource.MIC).setAudioFormat(fmt).setBufferSizeInBytes(Math.max(min, 48000 / 10 * 4)).build();
            }
            rec.startRecording();
        } catch (Exception e) { error = "Could not open the audio input: " + e.getMessage(); stopSelf(); return START_NOT_STICKY; }
        stop = false; running = true;
        thread = new Thread(() -> {
            short[] buf = new short[480 * 2];
            while (!stop) {
                int got = rec.read(buf, 0, buf.length);
                if (got <= 0) { if (got < 0) break; continue; }
                int frames = got / 2;
                float pk = 0;
                for (int i = 0; i < got; i += 8) pk = Math.max(pk, Math.abs(buf[i]) / 32768f);
                peak = pk;
                MainActivity.nativePush(buf, frames, 1, -(long) frames * 1_000_000_000L / 48000 + 20_000_000L);
            }
        }, "usc-linein");
        thread.setPriority(Thread.MAX_PRIORITY);
        thread.start();
        return START_NOT_STICKY;
    }
    @Override public void onDestroy() {
        stop = true; running = false;
        try { if (thread != null) thread.join(500); } catch (InterruptedException ignored) {}
        if (rec != null) { try { rec.stop(); } catch (Exception ignored) {} rec.release(); }
        super.onDestroy();
    }
    @Override public IBinder onBind(Intent i) { return null; }
}
