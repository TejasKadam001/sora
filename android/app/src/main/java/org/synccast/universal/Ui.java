package org.synccast.universal;

import android.animation.ValueAnimator;
import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.BitmapShader;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.LinearGradient;
import android.graphics.Outline;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RadialGradient;
import android.graphics.Shader;
import android.view.View;
import android.view.ViewOutlineProvider;
import android.view.animation.LinearInterpolator;

import java.util.Random;

/** Small custom views for the Sora look: film grain, soft blurred "photo" art, glow, star, tab icons. */
final class Ui {
    private Ui() {}

    /** A QR code picture (black on white) for a link. */
    static Bitmap qr(String text, int px) {
        try {
            java.util.Map<com.google.zxing.EncodeHintType, Object> hints = new java.util.HashMap<>();
            hints.put(com.google.zxing.EncodeHintType.MARGIN, 0);
            hints.put(com.google.zxing.EncodeHintType.ERROR_CORRECTION, com.google.zxing.qrcode.decoder.ErrorCorrectionLevel.M);
            com.google.zxing.common.BitMatrix bm = new com.google.zxing.qrcode.QRCodeWriter().encode(text, com.google.zxing.BarcodeFormat.QR_CODE, px, px, hints);
            int w = bm.getWidth(), h = bm.getHeight();
            int[] px2 = new int[w * h];
            for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) px2[y * w + x] = bm.get(x, y) ? Color.BLACK : Color.WHITE;
            return Bitmap.createBitmap(px2, w, h, Bitmap.Config.ARGB_8888);
        } catch (Exception e) { return Bitmap.createBitmap(1, 1, Bitmap.Config.ARGB_8888); }
    }

    // ---------------------------------------------------------------- film grain
    static final class GrainView extends View {
        private static Bitmap tile;
        private final Paint p = new Paint();
        GrainView(Context c, float alpha01) {
            super(c);
            if (tile == null) {
                int n = 128;
                int[] px = new int[n * n];
                Random r = new Random(7);
                for (int i = 0; i < px.length; i++) px[i] = Color.argb(r.nextInt(256), 255, 255, 255);
                tile = Bitmap.createBitmap(px, n, n, Bitmap.Config.ARGB_8888);
            }
            p.setShader(new BitmapShader(tile, Shader.TileMode.REPEAT, Shader.TileMode.REPEAT));
            p.setAlpha((int) (alpha01 * 255));
            setClickable(false);
        }
        @Override protected void onDraw(Canvas c) { c.drawRect(0, 0, getWidth(), getHeight(), p); }
    }

    // ---------------------------------------------------------------- soft glow
    static final class GlowView extends View {
        private final Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final int color; private final float cx, cy, rad;   // centre and radius as fractions of the view
        GlowView(Context c, int color, float cx, float cy, float rad) { super(c); this.color = color; this.cx = cx; this.cy = cy; this.rad = rad; }
        @Override protected void onDraw(Canvas c) {
            float w = getWidth(), h = getHeight(), r = Math.max(w, h) * rad;
            p.setShader(new RadialGradient(w * cx, h * cy, r, color, color & 0x00FFFFFF, Shader.TileMode.CLAMP));
            c.drawRect(0, 0, w, h, p);
        }
    }

    // ---------------------------------------------------------------- generated blurred picture
    static final class ArtView extends View {
        private final int seed; private final float radius;
        private final Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
        // Status banner mode: the soft cloud without the bright dot, fine rings instead, and a blue wash once connected.
        private boolean status; private float conn, connTarget, tm;
        private ValueAnimator drive;
        void setStatus(boolean on) { status = on; }
        void setConnected(boolean c) { connTarget = c ? 1f : 0f; }
        @Override protected void onAttachedToWindow() {
            super.onAttachedToWindow();
            if (!status) return;
            drive = ValueAnimator.ofFloat(0f, 1f); drive.setDuration(1000); drive.setRepeatCount(ValueAnimator.INFINITE);
            drive.addUpdateListener(a -> {
                tm += 0.042f;
                conn += (connTarget - conn) * 0.05f;      // about 1.6 s to cross-fade
                invalidate();
            });
            drive.start();
        }
        @Override protected void onDetachedFromWindow() { if (drive != null) drive.cancel(); super.onDetachedFromWindow(); }
        ArtView(Context c, int seed, final float radiusPx) {
            super(c); this.seed = seed; this.radius = radiusPx;
            setOutlineProvider(new ViewOutlineProvider() {
                @Override public void getOutline(View v, Outline o) { o.setRoundRect(0, 0, v.getWidth(), v.getHeight(), radiusPx); }
            });
            setClipToOutline(true);
        }
        @Override protected void onDraw(Canvas c) {
            float w = getWidth(), h = getHeight();
            int kind = seed % 3;
            int[] base = kind == 0 ? new int[]{0xFF9CC6DE, 0xFF3F6E9B, 0xFF0E2238}
                       : kind == 1 ? new int[]{0xFFDCE7EE, 0xFFA6BFCF, 0xFF5C7D94}
                       : new int[]{0xFF2E5576, 0xFF10263A, 0xFF02070C};
            int[] pal = kind == 0 ? new int[]{0xFF050C14, 0xFFFFFFFF, 0xFF1D4670, 0xFFBFE0F2}
                      : kind == 1 ? new int[]{0xFFFFFFFF, 0xFF30495E, 0xFFEAF2F6, 0xFF7F9DB3}
                      : new int[]{0xFF4FB4E6, 0xFF1C5DA8, 0xFF000000, 0xFFA6DDF5};
            p.setShader(new LinearGradient(0, 0, 0, h, base, new float[]{0f, 0.5f, 1f}, Shader.TileMode.CLAMP));
            c.drawRect(0, 0, w, h, p);
            Random r = new Random(seed * 7919L + 11);
            for (int i = 0; i < 7; i++) {
                float bw = (0.3f + r.nextFloat() * 0.6f) * w, bh = (0.3f + r.nextFloat() * 0.6f) * h;
                float cx = w / 2 + (r.nextFloat() - 0.5f) * w * 0.9f, cy = h / 2 + (r.nextFloat() - 0.5f) * h * 0.9f;
                float rot = r.nextFloat() * 180f;
                int col = pal[i % pal.length];
                blob(c, cx, cy, bw, bh, rot, col, 0.62f);
            }
            float figX = w / 2 + w * (r.nextFloat() * 0.3f - 0.15f);
            blob(c, figX, h * 0.68f, w * 0.34f, h * 0.9f, 0, 0xFF000000, kind == 1 ? 0.42f : 0.7f);
            if (!status) { blob(c, w * 0.54f, h * 0.28f, w * 0.2f, w * 0.2f, 0, pal[(seed + 1) % pal.length], 0.75f); return; }
            if (conn > 0.01f) {   // connected: a cool blue wash and a little more light
                p.setShader(new LinearGradient(w, 0, 0, h, new int[]{0xFF4FB4E6, 0xFF1C5DA8}, null, Shader.TileMode.CLAMP));
                p.setAlpha((int) (conn * 0.6f * 255)); c.drawRect(0, 0, w, h, p);
                p.setShader(null); p.setColor(0xFF9FD4F2); p.setAlpha((int) (conn * 0.12f * 255)); c.drawRect(0, 0, w, h, p);
            }
            p.setShader(null); p.setStyle(Paint.Style.STROKE);
            float cx = w * 0.54f, cy = h * 0.30f, d = getResources().getDisplayMetrics().density;
            for (int i = 0; i < 9; i++) {
                float r2 = (26 + i * 22 + (float) Math.sin(tm * 12f * 0.5f / 12f * 12f * 0.083f + i * 0.35f) * 3) * d * 0.9f;
                float a = 0.34f * (float) Math.pow(1 - i / 9f, 1.4);
                p.setColor(Color.WHITE); p.setAlpha((int) (a * 255)); p.setStrokeWidth((i == 0 ? 1.4f : 0.8f) * d);
                c.drawCircle(cx, cy, r2, p);
            }
            p.setStyle(Paint.Style.FILL); p.setColor(Color.WHITE); p.setAlpha(128); c.drawCircle(cx, cy, 3 * d, p);
            p.setAlpha(255);
        }
        private void blob(Canvas c, float cx, float cy, float bw, float bh, float rot, int color, float a) {
            int ca = (color & 0x00FFFFFF) | ((int) (a * 255) << 24);
            p.setShader(new RadialGradient(0, 0, 1f, new int[]{ca, (ca & 0x00FFFFFF) | ((int) (a * 120) << 24), color & 0x00FFFFFF}, new float[]{0f, 0.45f, 1f}, Shader.TileMode.CLAMP));
            c.save(); c.translate(cx, cy); c.rotate(rot); c.scale(bw / 2f, bh / 2f);
            c.drawCircle(0, 0, 1f, p);
            c.restore();
        }
    }

    // ---------------------------------------------------------------- four-point star that turns, pulses and twinkles
    static final class SparkleView extends View {
        private final Paint star = new Paint(Paint.ANTI_ALIAS_FLAG), halo = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Path path = new Path();
        private float t;
        private ValueAnimator anim;
        SparkleView(Context c) { super(c); star.setColor(Color.WHITE); }
        @Override protected void onAttachedToWindow() {
            super.onAttachedToWindow();
            anim = ValueAnimator.ofFloat(0f, 1f); anim.setDuration(2400); anim.setRepeatMode(ValueAnimator.REVERSE); anim.setRepeatCount(ValueAnimator.INFINITE);
            anim.setInterpolator(new android.view.animation.AccelerateDecelerateInterpolator());
            anim.addUpdateListener(a -> { t = (float) a.getAnimatedValue(); invalidate(); });
            anim.start();
        }
        @Override protected void onDetachedFromWindow() { if (anim != null) anim.cancel(); super.onDetachedFromWindow(); }
        @Override protected void onDraw(Canvas c) {
            float w = getWidth(), h = getHeight(), cx = w / 2, cy = h / 2, half = Math.min(w, h) / 2f, base = half * 0.32f;
            float haloR = half * (0.62f + 0.38f * t);   // never wider than the view, so no box
            halo.setShader(new RadialGradient(cx, cy, haloR, new int[]{Color.argb((int) (80 + 60 * t), 255, 255, 255), Color.argb((int) (30 + 20 * t), 255, 255, 255), 0x00FFFFFF}, new float[]{0f, 0.45f, 1f}, Shader.TileMode.CLAMP));
            c.drawCircle(cx, cy, haloR, halo);
            float s = base * (0.82f + 0.38f * t);
            star.setAlpha((int) (180 + 75 * t));
            path.reset();
            path.moveTo(0, -s); path.quadTo(s * 0.12f, -s * 0.12f, s, 0); path.quadTo(s * 0.12f, s * 0.12f, 0, s);
            path.quadTo(-s * 0.12f, s * 0.12f, -s, 0); path.quadTo(-s * 0.12f, -s * 0.12f, 0, -s); path.close();
            c.save(); c.translate(cx, cy); c.rotate(90f * t); c.drawPath(path, star); c.restore();
        }
    }

    // ---------------------------------------------------------------- tab icons, drawn with strokes
    static final class TabIcon extends View {
        static final int PLAY = 0, SPEAKERS = 1, LISTEN = 2, SETTINGS = 3, WAVE = 4, STOP = 5;
        private final int type; private final Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
        private int color = Color.WHITE;
        TabIcon(Context c, int type) { super(c); this.type = type; p.setStyle(Paint.Style.STROKE); p.setStrokeCap(Paint.Cap.ROUND); p.setStrokeJoin(Paint.Join.ROUND); }
        void setColor(int c) { color = c; invalidate(); }
        @Override protected void onDraw(Canvas c) {
            float w = getWidth(), h = getHeight(), s = Math.min(w, h), cx = w / 2, cy = h / 2, u = s / 24f;
            p.setColor(color); p.setStrokeWidth(Math.max(1.6f * u, 2f));
            switch (type) {
                case PLAY: {
                    p.setStyle(Paint.Style.STROKE); c.drawCircle(cx, cy, 10f * u, p);
                    Path t = new Path(); t.moveTo(cx - 3 * u, cy - 4.5f * u); t.lineTo(cx + 4.5f * u, cy); t.lineTo(cx - 3 * u, cy + 4.5f * u); t.close();
                    p.setStyle(Paint.Style.FILL); c.drawPath(t, p); p.setStyle(Paint.Style.STROKE); break;
                }
                case SPEAKERS: {
                    c.drawRoundRect(cx - 6 * u, cy - 10 * u, cx + 6 * u, cy + 10 * u, 2.5f * u, 2.5f * u, p);
                    c.drawCircle(cx, cy + 4 * u, 3 * u, p); c.drawCircle(cx, cy - 5 * u, 1.2f * u, p); break;
                }
                case LISTEN: {
                    c.drawCircle(cx, cy, 1.6f * u, p);
                    c.drawArc(cx - 6 * u, cy - 6 * u, cx + 6 * u, cy + 6 * u, -45, 90, false, p); c.drawArc(cx - 6 * u, cy - 6 * u, cx + 6 * u, cy + 6 * u, 135, 90, false, p);
                    c.drawArc(cx - 10 * u, cy - 10 * u, cx + 10 * u, cy + 10 * u, -45, 90, false, p); c.drawArc(cx - 10 * u, cy - 10 * u, cx + 10 * u, cy + 10 * u, 135, 90, false, p); break;
                }
                case SETTINGS: {
                    c.drawLine(cx - 9 * u, cy - 5 * u, cx + 9 * u, cy - 5 * u, p); c.drawLine(cx - 9 * u, cy + 5 * u, cx + 9 * u, cy + 5 * u, p);
                    p.setStyle(Paint.Style.FILL); c.drawCircle(cx - 3 * u, cy - 5 * u, 2.6f * u, p); c.drawCircle(cx + 3 * u, cy + 5 * u, 2.6f * u, p); p.setStyle(Paint.Style.STROKE); break;
                }
                case WAVE: {
                    float[] hs = {4, 9, 14, 8, 11, 5};
                    for (int i = 0; i < hs.length; i++) { float x = cx + (i - 2.5f) * 3.6f * u; c.drawLine(x, cy - hs[i] * u / 2, x, cy + hs[i] * u / 2, p); }
                    break;
                }
                default: {
                    p.setStyle(Paint.Style.FILL); c.drawRoundRect(cx - 5 * u, cy - 5 * u, cx + 5 * u, cy + 5 * u, 1.5f * u, 1.5f * u, p); p.setStyle(Paint.Style.STROKE);
                }
            }
        }
    }

    /** A thin bar that follows the sound. */
    static final class MeterView extends View {
        private final Paint track = new Paint(Paint.ANTI_ALIAS_FLAG), fill = new Paint(Paint.ANTI_ALIAS_FLAG);
        private float level, shown;
        MeterView(Context c) { super(c); track.setColor(0x2EFFFFFF); fill.setColor(Color.WHITE); }
        void setLevel(float v) {   // square root so quiet sound still shows; fast rise, slower fall
            float t = (float) Math.sqrt(Math.max(0f, Math.min(1f, v)));
            shown = t > shown ? t : shown * 0.82f + t * 0.18f;
            invalidate();
        }
        @Override protected void onDraw(Canvas c) {
            float w = getWidth(), h = getHeight(), r = h / 2;
            c.drawRoundRect(0, 0, w, h, r, r, track);
            c.drawRoundRect(0, 0, Math.max(h, w * shown), h, r, r, fill);
        }
    }

    /** A soft ring that expands and fades while sharing is on. Attach to a view's background layer. */
    static final class PulseRing extends View {
        private final Paint p = new Paint(Paint.ANTI_ALIAS_FLAG); private final boolean circle;
        private ValueAnimator anim; private float t;
        PulseRing(Context c, boolean circle) { super(c); this.circle = circle; p.setStyle(Paint.Style.STROKE); p.setStrokeWidth(3f); p.setColor(Color.WHITE); }
        @Override protected void onAttachedToWindow() {
            super.onAttachedToWindow();
            anim = ValueAnimator.ofFloat(0f, 1f); anim.setDuration(1500); anim.setRepeatCount(ValueAnimator.INFINITE); anim.setInterpolator(new LinearInterpolator());
            anim.addUpdateListener(a -> { t = (float) a.getAnimatedValue(); invalidate(); });
            anim.start();
        }
        @Override protected void onDetachedFromWindow() { if (anim != null) anim.cancel(); super.onDetachedFromWindow(); }
        @Override protected void onDraw(Canvas c) {
            float w = getWidth(), h = getHeight(), grow = 14f * t;
            p.setAlpha((int) (230 * (1 - t)));
            if (circle) c.drawCircle(w / 2, h / 2, Math.min(w, h) / 2 + grow, p);
            else c.drawRoundRect(-grow, -grow, w + grow, h + grow, h / 2 + grow, h / 2 + grow, p);
        }
    }
}
