package org.synccast.universal;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.media.AudioAttributes;
import android.media.AudioFormat;
import android.media.AudioTrack;
import android.media.MediaCodec;
import android.media.MediaExtractor;
import android.media.MediaFormat;
import android.net.Uri;
import android.os.IBinder;

import java.nio.ByteBuffer;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.concurrent.LinkedBlockingQueue;

/**
 * Plays web links and files and sends them to every speaker in the zones that take songs. The phone plays them too,
 * a little later (the same delay the speakers have), so it stays in step with them.
 */
public class SongService extends Service {
    static volatile boolean running = false;
    static volatile String title = "";
    static volatile String error = "";
    static volatile float peak = 0;
    static volatile int current = -1;
    static volatile double bufferMs = 80;        // the host's delay, kept up to date by the activity
    static volatile boolean playOnPhone = true;
    static final List<String[]> queue = Collections.synchronizedList(new ArrayList<String[]>());   // {uri, title}
    static final String STOP = "org.synccast.universal.SONGS_STOP", NEXT = "org.synccast.universal.SONGS_NEXT";

    private volatile boolean stop = false, skip = false;
    private Thread thread, playThread;
    private final LinkedBlockingQueue<Object[]> delayQ = new LinkedBlockingQueue<>();   // {dueNs, short[]}

    @Override public int onStartCommand(Intent intent, int flags, int startId) {
        if (intent != null && STOP.equals(intent.getAction())) { stopSelf(); return START_NOT_STICKY; }
        if (intent != null && NEXT.equals(intent.getAction())) { skip = true; return START_NOT_STICKY; }
        if (running) return START_NOT_STICKY;
        NotificationManager nm = getSystemService(NotificationManager.class);
        nm.createNotificationChannel(new NotificationChannel("usc-songs", "Playing songs", NotificationManager.IMPORTANCE_LOW));
        PendingIntent open = PendingIntent.getActivity(this, 0, new Intent(this, MainActivity.class), PendingIntent.FLAG_IMMUTABLE);
        PendingIntent stopPi = PendingIntent.getService(this, 3, new Intent(this, SongService.class).setAction(STOP), PendingIntent.FLAG_IMMUTABLE);
        PendingIntent nextPi = PendingIntent.getService(this, 4, new Intent(this, SongService.class).setAction(NEXT), PendingIntent.FLAG_IMMUTABLE);
        Notification n = new Notification.Builder(this, "usc-songs")
                .setContentTitle("Sora is playing songs").setContentText("On every speaker, in sync")
                .setSmallIcon(R.drawable.ic_stat)
                .setLargeIcon(android.graphics.Bitmap.createScaledBitmap(android.graphics.BitmapFactory.decodeResource(getResources(), R.drawable.logo), 128, 128, true))
                .setColor(0xFF2F5F95).setCategory(Notification.CATEGORY_SERVICE).setContentIntent(open).setOngoing(true)
                .addAction(new Notification.Action.Builder(null, "Skip", nextPi).build())
                .addAction(new Notification.Action.Builder(null, "Stop", stopPi).build()).build();
        startForeground(3, n, ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PLAYBACK);
        final int start = intent != null ? intent.getIntExtra("index", 0) : 0;
        error = ""; stop = false; running = true; delayQ.clear();
        thread = new Thread(() -> runQueue(start), "usc-songs");
        thread.start();
        playThread = new Thread(this::playLoop, "usc-songs-out");
        playThread.setPriority(Thread.MAX_PRIORITY);
        playThread.start();
        return START_NOT_STICKY;
    }

    @Override public void onDestroy() {
        stop = true; running = false; title = ""; current = -1; peak = 0;
        if (thread != null) thread.interrupt();
        if (playThread != null) playThread.interrupt();
        super.onDestroy();
    }
    @Override public IBinder onBind(Intent i) { return null; }

    // ---------------------------------------------------------------- the phone's own copy, delayed like the speakers
    private void playLoop() {
        AudioTrack track = null;
        try {
            int min = AudioTrack.getMinBufferSize(48000, AudioFormat.CHANNEL_OUT_STEREO, AudioFormat.ENCODING_PCM_16BIT);
            track = new AudioTrack.Builder()
                    .setAudioAttributes(new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_MEDIA).setContentType(AudioAttributes.CONTENT_TYPE_MUSIC).build())
                    .setAudioFormat(new AudioFormat.Builder().setEncoding(AudioFormat.ENCODING_PCM_16BIT).setSampleRate(48000).setChannelMask(AudioFormat.CHANNEL_OUT_STEREO).build())
                    .setPerformanceMode(AudioTrack.PERFORMANCE_MODE_LOW_LATENCY)
                    .setBufferSizeInBytes(Math.max(min, 48000 / 10 * 4)).build();
            track.play();
            while (!stop) {
                Object[] it = delayQ.take();
                long due = (Long) it[0];
                short[] pcm = (short[]) it[1];
                long wait = due - System.nanoTime();
                if (wait > 1_000_000) Thread.sleep(wait / 1_000_000, (int) (wait % 1_000_000));
                if (playOnPhone) track.write(pcm, 0, pcm.length);
            }
        } catch (InterruptedException ignored) {
        } catch (Exception e) { error = "Can't play on this phone: " + e.getMessage();
        } finally { if (track != null) { try { track.stop(); } catch (Exception ignored) {} track.release(); } }
    }

    // ---------------------------------------------------------------- decode the queue
    private void runQueue(int start) {
        int i = Math.max(0, start);
        try {
            while (!stop) {
                String[] item;
                synchronized (queue) { if (i >= queue.size()) break; item = queue.get(i); }
                current = i; title = item[1]; skip = false;
                try { decodeAndSend(item[0]); } catch (InterruptedException ie) { throw ie; }
                catch (Exception e) { error = "Can't play " + item[1] + ": " + e.getMessage(); }
                i++;
            }
        } catch (InterruptedException ignored) {}
        if (running) stopSelf();
    }

    private long startNs = 0, framesOut = 0;   // real-time pacing across tracks

    private void decodeAndSend(String uri) throws Exception {
        MediaExtractor ex = new MediaExtractor();
        MediaCodec codec = null;
        try {
            if (uri.startsWith("http")) ex.setDataSource(uri);
            else ex.setDataSource(this, Uri.parse(uri), null);
            int track = -1; MediaFormat fmt = null;
            for (int t = 0; t < ex.getTrackCount(); t++) {
                MediaFormat f = ex.getTrackFormat(t);
                String mime = f.getString(MediaFormat.KEY_MIME);
                if (mime != null && mime.startsWith("audio/")) { track = t; fmt = f; break; }
            }
            if (track < 0) throw new Exception("no audio in it");
            ex.selectTrack(track);
            codec = MediaCodec.createDecoderByType(fmt.getString(MediaFormat.KEY_MIME));
            codec.configure(fmt, null, null, 0);
            codec.start();
            MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
            boolean inDone = false, outDone = false;
            int srcRate = fmt.getInteger(MediaFormat.KEY_SAMPLE_RATE), srcCh = fmt.getInteger(MediaFormat.KEY_CHANNEL_COUNT);
            Resampler rs = new Resampler();
            while (!outDone && !stop && !skip) {
                if (!inDone) {
                    int ib = codec.dequeueInputBuffer(10000);
                    if (ib >= 0) {
                        ByteBuffer in = codec.getInputBuffer(ib);
                        int n = ex.readSampleData(in, 0);
                        if (n < 0) { codec.queueInputBuffer(ib, 0, 0, 0, MediaCodec.BUFFER_FLAG_END_OF_STREAM); inDone = true; }
                        else { codec.queueInputBuffer(ib, 0, n, ex.getSampleTime(), 0); ex.advance(); }
                    }
                }
                int ob = codec.dequeueOutputBuffer(info, 10000);
                if (ob == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED) {
                    MediaFormat of = codec.getOutputFormat();
                    srcRate = of.getInteger(MediaFormat.KEY_SAMPLE_RATE); srcCh = of.getInteger(MediaFormat.KEY_CHANNEL_COUNT);
                } else if (ob >= 0) {
                    ByteBuffer out = codec.getOutputBuffer(ob);
                    short[] pcm = new short[info.size / 2];
                    out.position(info.offset); out.order(java.nio.ByteOrder.nativeOrder()).asShortBuffer().get(pcm);
                    codec.releaseOutputBuffer(ob, false);
                    rs.feed(pcm, srcCh, srcRate);
                    if ((info.flags & MediaCodec.BUFFER_FLAG_END_OF_STREAM) != 0) outDone = true;
                }
            }
        } finally {
            if (codec != null) { try { codec.stop(); } catch (Exception ignored) {} codec.release(); }
            ex.release();
        }
    }

    /** Converts any rate and channel count to 48 kHz stereo and hands out 10 ms chunks at real-time pace. */
    private final class Resampler {
        private double pos = 0;          // position in the source, in source frames, relative to `buf`
        private short[] buf = new short[0];   // stereo source frames waiting to be read
        private final short[] chunk = new short[480 * 2];
        private int chunkFill = 0;

        void feed(short[] pcm, int ch, int rate) throws InterruptedException {
            int frames = pcm.length / Math.max(1, ch);
            short[] st = new short[frames * 2];
            for (int f = 0; f < frames; f++) {
                short l = pcm[f * ch], r = ch > 1 ? pcm[f * ch + 1] : l;
                st[2 * f] = l; st[2 * f + 1] = r;
            }
            short[] all = new short[buf.length + st.length];
            System.arraycopy(buf, 0, all, 0, buf.length); System.arraycopy(st, 0, all, buf.length, st.length);
            buf = all;
            double step = rate / 48000.0;
            int have = buf.length / 2;
            while (pos + 1 < have) {
                int i0 = (int) pos; double fr = pos - i0;
                for (int c = 0; c < 2; c++) {
                    double v = buf[2 * i0 + c] * (1 - fr) + buf[2 * (i0 + 1) + c] * fr;
                    chunk[chunkFill + c] = (short) Math.round(v);
                }
                chunkFill += 2; pos += step;
                if (chunkFill == chunk.length) { deliver(chunk.clone()); chunkFill = 0; }
            }
            int drop = (int) pos;       // forget what has been read
            if (drop > 0) { short[] rest = new short[buf.length - drop * 2]; System.arraycopy(buf, drop * 2, rest, 0, rest.length); buf = rest; pos -= drop; }
        }
    }

    private void deliver(short[] pcm) throws InterruptedException {
        if (startNs == 0 || System.nanoTime() - startNs > framesOut * 1_000_000_000L / 48000 + 500_000_000L) { startNs = System.nanoTime(); framesOut = 0; }   // after a stall, restart the clock
        long due = startNs + framesOut * 1_000_000_000L / 48000;
        long wait = due - System.nanoTime();
        if (wait > 0) Thread.sleep(wait / 1_000_000, (int) (wait % 1_000_000));
        float pk = 0;
        for (int i = 0; i < pcm.length; i += 6) pk = Math.max(pk, Math.abs(pcm[i]) / 32768f);
        peak = pk;
        MainActivity.nativePush(pcm, pcm.length / 2, 0, 0);      // songs: "heard on the host speaker now"; speakers add the delay
        delayQ.offer(new Object[]{System.nanoTime() + (long) (bufferMs * 1e6) - 30_000_000L, pcm});   // this phone: same delay, minus ~30 ms its own speaker adds
        framesOut += pcm.length / 2;
    }
}
