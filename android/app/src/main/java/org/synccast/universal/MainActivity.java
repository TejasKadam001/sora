package org.synccast.universal;

import android.speech.tts.TextToSpeech;
import android.net.Uri;
import android.provider.OpenableColumns;
import android.database.Cursor;
import java.net.NetworkInterface;
import java.net.InetAddress;
import java.util.Enumeration;
import java.util.Locale;
import android.Manifest;
import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.content.pm.ResolveInfo;
import android.content.res.ColorStateList;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.media.projection.MediaProjectionManager;
import android.net.wifi.WifiManager;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.PowerManager;
import android.text.InputType;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.View;
import android.view.WindowManager;
import android.transition.AutoTransition;
import android.transition.TransitionManager;
import android.graphics.Shader;
import android.graphics.LinearGradient;
import android.graphics.Matrix;
import android.animation.ValueAnimator;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.EditText;
import android.widget.HorizontalScrollView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.SeekBar;
import android.widget.Switch;
import android.widget.TextView;
import android.widget.Toast;

import java.util.ArrayList;
import java.util.Collections;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.Random;

/**
 * Sora for Android. Listen (join a host and play in sync) or Share (send this phone's sound to other
 * speakers). Same look as the Mac app: black grainy page, blue mist cards, serif headlines, pill buttons.
 */
public class MainActivity extends Activity {
    static { System.loadLibrary("usc"); }
    static native String[] nativeDiscover();
    static native String nativeParseLink(String text);
    static native String nativeJoin(String addrs, String name, String pin, String id);   // "" = ok, else the problem
    static native void nativeLeave();
    static native double nativeAddTrim(double ms);
    static native String nativeStats();
    static native String nativeHostStart(String name, String pin, String settings, int margin);
    static native String nativeHostStop();
    static native void nativeHostSetPin(String pin);
    static native void nativeHostSetMaster(int vol, boolean mute);
    static native void nativeHostSetNet(int margin);
    static native void nativeHostEdit(String id, int field, double value);
    static native String nativeHostPeers();
    static native String nativeHostInfo();
    static native void nativeConceal(boolean on);
    static native boolean nativeActive24();
    static native int nativeBits();
    static native float nativeLevel();
    static native void nativeQuality(boolean bit24, boolean repair, boolean adaptive);
    static native void nativeHostZone(int zone, int source);
    static native void nativeHostSongs(boolean on);
    static native void nativeHostNow(String text);
    static native void nativePush(short[] pcm, int frames, int source, long adjustNs);


    // ---- look: black, grainy, blue mist, light serif headlines, outlined chips, pill buttons
    static final int INK = 0xFFFFFFFF, DARK = 0xFF0A0A0A, CARD = 0xFF0E1217, LINE = 0x1FFFFFFF, MUTED = 0xFF98A6B5;
    static final int BLUE = 0xFF4A7FB5, CORAL = 0xFFE0624D, AMBER = 0xFFE3A13B, MINT = 0xFF49C79A, VIOLET = 0xFF7F9FE0;
    static final int PAPER = 0x00000000;
    static final int REQ_PROJECTION = 7, REQ_AUDIO = 8, REQ_FILES = 9, REQ_MIC = 10;
    static final Typeface SERIF = Typeface.create("serif", Typeface.NORMAL);

    private final Handler ui = new Handler(Looper.getMainLooper());
    private SharedPreferences prefs;
    private LinearLayout page, content, navHost;
    private View header, scrim, headerSpace;
    private FrameLayout root;
    private int tab = 0, builtTab = -1;   // 0 Play, 1 Speakers, 2 Listen, 3 Settings

    // nav
    private LinearLayout navBar;
    private final LinearLayout[] seg = new LinearLayout[4];
    private final Ui.TabIcon[] segIcon = new Ui.TabIcon[4];
    private final TextView[] segText = new TextView[4];
    private FrameLayout shareBtn;
    private Ui.PulseRing pulse;
    private Ui.TabIcon shareIcon;
    private View shareDisc;

    // host state
    private boolean hostOn = false;
    private String pin, deviceId, devices = "";
    private boolean requirePin = true, muteAll = false;
    private int master = 100, margin = 25, appUid = 0;
    private String appName = "";
    private String peersSig = "";
    private String hostInfo = "";
    private boolean qConceal, qRepair, q24, qAdaptive, speakTitles, songsOnPhone, lineIn = false;
    private final int[] zoneSrc = {0, 0, 0};            // per zone: 0 auto, 1 songs, 2 live
    private String listenTitle = "", spoken = "", notifTitle = "";
    private TextToSpeech tts;
    private Ui.MeterView meter;
    private Ui.ArtView heroArt;
    private TextView heroBits;
    private int lastBits = 0;
    // listener state
    private final List<String[]> found = new ArrayList<>();   // {name, needsPin, addrs}
    private boolean joined = false, scanning = false;
    private String joinName = "", joinAddrs = "", error = "";
    private long lastGood = 0;
    private boolean joinDenied = false, joinPersisted = true;
    private String pendingName = "", pendingPin = "";
    private int tickCount = 0;
    private PowerManager.WakeLock wake;
    private WifiManager.WifiLock wifi;
    private boolean lastSharing = false;
    // live widgets that update every tick
    private TextView heroBig, heroWord, heroSub, info, shareInfo;
    private final Map<String, TextView> peerInfo = new HashMap<>();
    private EditText codeField, addrField, nameField;

    /** Shows which sample size is playing as a small tag, and pops up a note when it starts or changes. */
    private void showBits(int bits) {
        if (heroBits != null) { heroBits.setVisibility(bits > 0 ? View.VISIBLE : View.GONE); if (bits > 0) heroBits.setText(bits + "-bit"); }
        if (bits != lastBits) {
            lastBits = bits;
            if (bits > 0) Toast.makeText(this, "Playing in " + bits + "-bit", Toast.LENGTH_SHORT).show();
        }
    }
    private boolean liveOn() { return ShareService.running || LineInService.running; }
    private float livePeak() { return ShareService.running ? ShareService.peak : LineInService.running ? LineInService.peak : SongService.running ? SongService.peak : 0f; }
    private final Runnable meterLoop = new Runnable() {
        @Override public void run() {
            if (meter != null) meter.setLevel(tab == 2 && joined ? nativeLevel() : livePeak());
            ui.postDelayed(this, 60);
        }
    };
    private boolean anyOn() { return liveOn() || SongService.running; }
    private void applyQuality() { nativeQuality(q24, qRepair, qAdaptive); }
    private void applyZones() { for (int i = 0; i < 3; i++) nativeHostZone(i, zoneSrc[i]); }
    private String hostTitle() {
        if (SongService.running) return SongService.title;
        if (LineInService.running) return "Line-in";
        if (ShareService.running) return appUid != 0 ? appName : "This phone's sound";
        return "";
    }
    private String myIp() {
        try {
            String best = null;
            for (Enumeration<NetworkInterface> e = NetworkInterface.getNetworkInterfaces(); e.hasMoreElements(); ) {
                NetworkInterface ni = e.nextElement();
                if (!ni.isUp() || ni.isLoopback()) continue;
                for (Enumeration<InetAddress> a = ni.getInetAddresses(); a.hasMoreElements(); ) {
                    InetAddress ia = a.nextElement();
                    if (ia instanceof java.net.Inet4Address && ia.isSiteLocalAddress()) { if (ni.getName().startsWith("wlan") || best == null) best = ia.getHostAddress(); }
                }
            }
            return best == null ? "0.0.0.0" : best;
        } catch (Exception e) { return "0.0.0.0"; }
    }
    private String shareLink() { return "usc://" + myIp() + ":5810?" + (requirePin ? "pin=" + pin + "&" : "") + "name=" + Uri.encode(myName()); }
    private void speak(String t) {
        if (tts == null) tts = new TextToSpeech(this, st -> { if (st == TextToSpeech.SUCCESS) tts.setLanguage(Locale.getDefault()); });
        tts.speak("Now playing " + t, TextToSpeech.QUEUE_FLUSH, null, "np");
    }
    private String titleFromLink(String u) {
        String s = Uri.decode(u); int q = s.indexOf('?'); if (q > 0) s = s.substring(0, q);
        s = s.substring(s.lastIndexOf('/') + 1); int d = s.lastIndexOf('.'); if (d > 0) s = s.substring(0, d);
        return s.isEmpty() ? u : s;
    }

    private int dp(int v) { return (int) TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, v, getResources().getDisplayMetrics()); }
    private String myName() { String n = prefs.getString("profileName", "").trim(); return n.isEmpty() ? Build.MODEL : n; }

    // ------------------------------------------------------------------ lifecycle
    @Override protected void onCreate(Bundle b) {
        super.onCreate(b);
        prefs = getPreferences(MODE_PRIVATE);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        getWindow().setStatusBarColor(Color.BLACK);
        getWindow().setNavigationBarColor(Color.BLACK);

        pin = prefs.getString("pin", null);
        if (pin == null) { pin = String.format("%04d", new Random().nextInt(10000)); prefs.edit().putString("pin", pin).apply(); }
        deviceId = prefs.getString("deviceId", null);
        if (deviceId == null) { deviceId = Long.toHexString(new Random().nextLong() & 0xFFFFFFFFL); prefs.edit().putString("deviceId", deviceId).apply(); }
        requirePin = prefs.getBoolean("requirePin", true);
        margin = prefs.getInt("margin", 25);
        devices = prefs.getString("devices", "");
        qConceal = prefs.getBoolean("qConceal", true); qRepair = prefs.getBoolean("qRepair", true); q24 = prefs.getBoolean("q24", false);
        qAdaptive = prefs.getBoolean("qAdaptive", true); speakTitles = prefs.getBoolean("speakTitles", false); songsOnPhone = prefs.getBoolean("songsOnPhone", true);
        for (int i = 0; i < 3; i++) zoneSrc[i] = prefs.getInt("zoneSrc" + i, 0);
        SongService.playOnPhone = songsOnPhone;
        nativeConceal(qConceal);

        root = new FrameLayout(this);
        root.setBackgroundColor(Color.BLACK);
        root.addView(new Ui.GlowView(this, 0x8C1B3550, 0.5f, -0.05f, 0.95f), new FrameLayout.LayoutParams(-1, -1));
        root.addView(new Ui.GlowView(this, 0x5916324F, 0.9f, 1.05f, 0.85f), new FrameLayout.LayoutParams(-1, -1));

        ScrollView sv = new ScrollView(this);
        sv.setVerticalScrollBarEnabled(false);
        content = new LinearLayout(this);
        content.setOrientation(LinearLayout.VERTICAL);
        headerSpace = new View(this);
        content.addView(headerSpace, new LinearLayout.LayoutParams(-1, dp(110)));
        page = new LinearLayout(this);
        page.setOrientation(LinearLayout.VERTICAL);
        page.setPadding(dp(16), 0, dp(16), dp(120));
        content.addView(page, new LinearLayout.LayoutParams(-1, -2));
        sv.addView(content);
        root.addView(sv, new FrameLayout.LayoutParams(-1, -1));
        root.addView(new Ui.GrainView(this, 0.06f), new FrameLayout.LayoutParams(-1, -1));
        // header floats over the page: no background of its own, content fades out softly underneath it
        scrim = new View(this);
        scrim.setBackground(new GradientDrawable(GradientDrawable.Orientation.TOP_BOTTOM, new int[]{0xF2000000, 0xCC000000, 0x00000000}));
        root.addView(scrim, new FrameLayout.LayoutParams(-1, dp(150), Gravity.TOP));
        header = lockup(38, 28, false);
        FrameLayout.LayoutParams hp0 = new FrameLayout.LayoutParams(-2, -2, Gravity.TOP | Gravity.START);
        hp0.leftMargin = dp(24); hp0.topMargin = dp(52);
        root.addView(header, hp0);
        buildNavBar();
        root.setOnApplyWindowInsetsListener((v, ins) -> {     // phones draw behind the status and navigation bars
            int top = ins.getSystemWindowInsetTop(), bottom = ins.getSystemWindowInsetBottom();
            ((FrameLayout.LayoutParams) header.getLayoutParams()).topMargin = top + dp(14);
            header.requestLayout();
            ((FrameLayout.LayoutParams) scrim.getLayoutParams()).height = top + dp(110);
            scrim.requestLayout();
            headerSpace.getLayoutParams().height = top + dp(84);
            headerSpace.requestLayout();
            navHost.setPadding(dp(14), 0, dp(14), dp(14) + bottom);
            return ins;
        });
        setContentView(root);

        if (Build.VERSION.SDK_INT >= 33) requestPermissions(new String[]{Manifest.permission.POST_NOTIFICATIONS}, 1);

        boolean resumeListen = prefs.getBoolean("autoJoin", true) && "join".equals(prefs.getString("mode", "host")) && prefs.getBoolean("joinAuto", false);
        tab = resumeListen ? 2 : 0;
        if (tab != 2) startHost();
        build();
        updateNav(false);
        scan();
        handleIntent(getIntent());
        tick();
        meterLoop.run();
        if (!prefs.getBoolean("onboarded", false)) showOnboarding();
    }

    @Override protected void onNewIntent(Intent i) { super.onNewIntent(i); handleIntent(i); }

    /** A usc:// link (from the host's picture, scanned with any camera app) joins straight away. */
    private void handleIntent(Intent i) {
        if (i != null && "org.synccast.universal.LEAVE".equals(i.getAction())) { if (joined) { leave(true); build(); } return; }
        if (i == null || i.getData() == null) return;
        String r = nativeParseLink(i.getData().toString());
        if (r.isEmpty()) return;
        String[] p = r.split("\\|", -1);
        setTab(2);
        joinNow(p[0], p.length > 2 && !p[2].isEmpty() ? p[2] : p[0], p.length > 1 ? p[1] : "");
    }

    @Override protected void onDestroy() {
        if (isFinishing()) { if (joined) leave(false); stopShare(); stopHost(); }
        super.onDestroy();
    }

    @Override public boolean onKeyDown(int code, KeyEvent e) {   // volume keys set the volume of every speaker while sharing
        if (hostOn && tab != 2 && (code == KeyEvent.KEYCODE_VOLUME_UP || code == KeyEvent.KEYCODE_VOLUME_DOWN)) {
            master = Math.max(0, Math.min(100, master + (code == KeyEvent.KEYCODE_VOLUME_UP ? 5 : -5)));
            nativeHostSetMaster(master, muteAll);
            if (tab == 1) build();
            return true;
        }
        return super.onKeyDown(code, e);
    }

    // ------------------------------------------------------------------ small UI kit
    private TextView label(String s, int sp, boolean bold, int color) {
        TextView t = new TextView(this);
        t.setText(s); t.setTextSize(sp); t.setTextColor(color);
        t.setTypeface(Typeface.create("sans-serif", bold ? Typeface.BOLD : Typeface.NORMAL));
        return t;
    }
    private TextView serif(String s, int sp, int color) { TextView t = label(s, sp, false, color); t.setTypeface(SERIF); return t; }
    private GradientDrawable shape(int fill, int radiusDp, int stroke) {
        GradientDrawable g = new GradientDrawable();
        g.setColor(fill); g.setCornerRadius(dp(radiusDp));
        if (stroke != 0) g.setStroke(dp(1), stroke);
        return g;
    }
    private GradientDrawable blueGrad(int radiusDp) {
        GradientDrawable g = new GradientDrawable(GradientDrawable.Orientation.LEFT_RIGHT, new int[]{0xFF8DB3D3, 0xFF3C6FA8});
        g.setCornerRadius(dp(radiusDp)); return g;
    }
    private LinearLayout.LayoutParams lp(int w, int h, int l, int t, int r, int b) {
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(w, h); p.setMargins(dp(l), dp(t), dp(r), dp(b)); return p;
    }
    /** Button. filled + INK = white pill, filled + colour = that colour, not filled = outlined ghost. */
    private TextView pill(String text, boolean filled, boolean small, int tint, View.OnClickListener l) {
        boolean white = tint == INK;
        TextView t = label(text, small ? 12 : 14, true, filled ? (white ? DARK : Color.WHITE) : (white ? Color.WHITE : tint));
        t.setGravity(Gravity.CENTER);
        t.setPadding(dp(small ? 14 : 22), dp(small ? 7 : 12), dp(small ? 14 : 22), dp(small ? 7 : 12));
        t.setBackground(filled ? shape(tint, 999, 0) : shape(0x00000000, 999, 0x59FFFFFF));
        press(t);
        t.setOnClickListener(l);
        return t;
    }
    /** The big blue pill. */
    private TextView bluePill(String text, View.OnClickListener l) {
        TextView t = label(text, 15, true, Color.WHITE);
        t.setGravity(Gravity.CENTER);
        t.setPadding(dp(22), dp(15), dp(22), dp(15));
        t.setBackground(blueGrad(999));
        press(t); t.setOnClickListener(l);
        return t;
    }
    private TextView chip(String text, boolean sel, int tint, View.OnClickListener l) {
        boolean white = tint == INK || tint == BLUE;
        TextView t = label(text, 12, true, sel ? (tint == INK ? DARK : Color.WHITE) : Color.WHITE);
        t.setPadding(dp(14), dp(7), dp(14), dp(7));
        t.setBackground(sel ? shape(tint, 999, 0) : shape(0x00000000, 999, 0x59FFFFFF));
        press(t);
        t.setOnClickListener(l);
        return t;
    }
    private TextView tag(String text) {
        TextView t = label(text.toUpperCase(), 10, true, Color.WHITE);
        t.setLetterSpacing(0.08f);
        t.setPadding(dp(10), dp(4), dp(10), dp(4));
        t.setBackground(shape(0x00000000, 999, 0x8CFFFFFF));
        return t;
    }
    /** A small squeeze when pressed. */
    private void press(final View v) {
        v.setOnTouchListener((x, e) -> {
            if (e.getAction() == android.view.MotionEvent.ACTION_DOWN) x.animate().scaleX(0.95f).scaleY(0.95f).setDuration(90).start();
            else if (e.getAction() == android.view.MotionEvent.ACTION_UP || e.getAction() == android.view.MotionEvent.ACTION_CANCEL) x.animate().scaleX(1f).scaleY(1f).setDuration(160).start();
            return false;
        });
    }
    private LinearLayout card() {
        LinearLayout c = new LinearLayout(this);
        c.setOrientation(LinearLayout.VERTICAL);
        c.setPadding(dp(18), dp(18), dp(18), dp(18));
        c.setBackground(shape(CARD, 24, LINE));
        page.addView(c, lp(-1, -2, 0, 0, 0, 14));
        return c;
    }
    private LinearLayout row(LinearLayout parent) {
        LinearLayout r = new LinearLayout(this);
        r.setGravity(Gravity.CENTER_VERTICAL);
        parent.addView(r, lp(-1, -2, 0, 4, 0, 4));
        return r;
    }
    private void add(LinearLayout row, View v) { row.addView(v, lp(-2, -2, 0, 0, 8, 0)); }
    private TextView heading(LinearLayout c, String s) { TextView t = serif(s, 22, Color.WHITE); c.addView(t, lp(-2, -2, 0, 0, 0, 8)); return t; }
    private TextView caption(LinearLayout c, String s, int color) { TextView t = label(s, 12, false, color); t.setLineSpacing(0, 1.15f); c.addView(t, lp(-1, -2, 0, 2, 0, 4)); return t; }
    private SeekBar slider(int value, int tint, final java.util.function.IntConsumer onChange) {
        SeekBar s = new SeekBar(this);
        s.setMax(100); s.setProgress(value);
        s.setProgressTintList(ColorStateList.valueOf(Color.WHITE)); s.setThumbTintList(ColorStateList.valueOf(Color.WHITE));
        s.setProgressBackgroundTintList(ColorStateList.valueOf(0x40FFFFFF));
        s.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override public void onProgressChanged(SeekBar b, int v, boolean user) { if (user) onChange.accept(v); }
            @Override public void onStartTrackingTouch(SeekBar b) {}
            @Override public void onStopTrackingTouch(SeekBar b) {}
        });
        return s;
    }
    private Switch toggle(boolean on, final java.util.function.Consumer<Boolean> l) {
        Switch s = new Switch(this);
        s.setChecked(on);
        s.setThumbTintList(ColorStateList.valueOf(Color.WHITE));
        s.setTrackTintList(new ColorStateList(new int[][]{{android.R.attr.state_checked}, {}}, new int[]{BLUE, 0xFF3A424C}));
        s.setOnCheckedChangeListener((b, v) -> l.accept(v));
        return s;
    }
    private EditText field(String hint, String text, int type) {
        EditText e = new EditText(this);
        e.setHint(hint); e.setText(text); e.setSingleLine(true); e.setInputType(type);
        e.setTextSize(15); e.setTextColor(Color.WHITE); e.setHintTextColor(0x66FFFFFF);
        e.setPadding(dp(20), dp(13), dp(20), dp(13));
        e.setBackground(shape(0x12FFFFFF, 999, 0x59FFFFFF));
        return e;
    }
    private int healthColor(int h) { return h >= 90 ? MINT : h >= 70 ? AMBER : CORAL; }
    private String healthWord(int h) { return h < 0 ? "Waiting" : h >= 90 ? "Tight" : h >= 70 ? "Good" : "Rough"; }

    /** The blurred picture card with a tag, a big word and the score. */
    private void hero(String lab, String big, String word, String sub, int seed) {
        FrameLayout f = new FrameLayout(this);
        heroArt = new Ui.ArtView(this, 0, dp(26)); heroArt.setStatus(true);
        f.addView(heroArt, new FrameLayout.LayoutParams(-1, -1));
        LinearLayout inner = new LinearLayout(this);
        inner.setOrientation(LinearLayout.VERTICAL);
        inner.setPadding(dp(20), dp(18), dp(20), dp(18));
        LinearLayout top = new LinearLayout(this); top.setGravity(Gravity.CENTER_VERTICAL);
        top.addView(tag(lab));
        top.addView(new View(this), new LinearLayout.LayoutParams(0, 1, 1));
        heroBits = label("", 11, true, Color.WHITE); heroBits.setPadding(dp(9), dp(3), dp(9), dp(3));
        heroBits.setBackground(shape(0x30FFFFFF, 999, 0x59FFFFFF)); heroBits.setVisibility(View.GONE);
        top.addView(heroBits);
        inner.addView(top, lp(-1, -2, 0, 0, 0, 0));
        View sp = new View(this);
        inner.addView(sp, new LinearLayout.LayoutParams(-1, 0, 1));
        LinearLayout r = new LinearLayout(this);
        r.setGravity(Gravity.BOTTOM);
        LinearLayout left = new LinearLayout(this);
        left.setOrientation(LinearLayout.VERTICAL);
        heroWord = serif(word, 34, Color.WHITE);
        heroSub = label(sub, 12, false, 0xCCFFFFFF);
        left.addView(heroWord); left.addView(heroSub);
        heroBig = serif(big, 26, Color.WHITE);
        TextView unit = label(" / 100", 12, false, 0xCCFFFFFF);
        r.addView(left, new LinearLayout.LayoutParams(0, -2, 1));
        r.addView(heroBig); r.addView(unit, lp(-2, -2, 0, 0, 0, 5));
        inner.addView(r, new LinearLayout.LayoutParams(-1, -2));
        meter = new Ui.MeterView(this);
        inner.addView(meter, lp(-1, 4, 0, 14, 0, 0));
        f.addView(inner, new FrameLayout.LayoutParams(-1, -1));
        page.addView(f, lp(-1, 210, 0, 0, 0, 14));
        f.getLayoutParams().height = dp(226);
    }

    // ------------------------------------------------------------------ logo, name, nav
    /** Logo + "Sora": the mark spins in, the name spreads out as it fades in, then a light sweeps across it. */
    private View lockup(int logoDp, int textSp, boolean vertical) {
        LinearLayout l = new LinearLayout(this);
        l.setOrientation(vertical ? LinearLayout.VERTICAL : LinearLayout.HORIZONTAL);
        l.setGravity(Gravity.CENTER);
        ImageView mark = new ImageView(this);
        mark.setImageResource(R.drawable.logo);
        mark.setAlpha(0f); mark.setScaleX(0.4f); mark.setScaleY(0.4f); mark.setRotation(-140);
        l.addView(mark, new LinearLayout.LayoutParams(dp(logoDp), dp(logoDp)));
        final TextView name = serif("Sora", textSp, Color.WHITE);
        name.setLetterSpacing(0.5f); name.setAlpha(0f); name.setTranslationY(dp(10));
        LinearLayout.LayoutParams np = vertical ? lp(-2, -2, 0, logoDp / 4, 0, 0) : lp(-2, -2, logoDp * 28 / 100, 0, 0, 0);
        l.addView(name, np);

        mark.animate().alpha(1).scaleX(1).scaleY(1).rotation(0).setDuration(1000).setInterpolator(new android.view.animation.OvershootInterpolator(1.1f)).start();
        ValueAnimator sp = ValueAnimator.ofFloat(0.5f, 0.06f); sp.setDuration(1100); sp.setStartDelay(300);
        sp.addUpdateListener(a -> name.setLetterSpacing((float) a.getAnimatedValue())); sp.start();
        name.animate().alpha(1).translationY(0).setStartDelay(300).setDuration(1000).start();
        // gentle breathing of the mark afterwards
        ui.postDelayed(() -> {
            ValueAnimator br = ValueAnimator.ofFloat(0.97f, 1.05f); br.setDuration(3200); br.setRepeatMode(ValueAnimator.REVERSE); br.setRepeatCount(ValueAnimator.INFINITE);
            br.addUpdateListener(a -> { float v = (float) a.getAnimatedValue(); mark.setScaleX(v); mark.setScaleY(v); mark.setRotation((v - 1.01f) * 60f); });
            br.start();
        }, 1300);
        // shimmer over the name
        ui.postDelayed(() -> {
            final float w = Math.max(name.getWidth(), 1);
            final LinearGradient g = new LinearGradient(0, 0, w * 0.5f, 0, new int[]{0xA6FFFFFF, 0xFFFFFFFF, 0xA6FFFFFF}, new float[]{0f, 0.5f, 1f}, Shader.TileMode.CLAMP);
            name.getPaint().setShader(g);
            final Matrix m = new Matrix();
            ValueAnimator sh = ValueAnimator.ofFloat(-0.5f * w, 1.1f * w); sh.setDuration(3400); sh.setRepeatCount(ValueAnimator.INFINITE);
            sh.addUpdateListener(a -> { m.setTranslate((float) a.getAnimatedValue(), 0); g.setLocalMatrix(m); name.invalidate(); });
            sh.start();
        }, 1600);
        return l;
    }

    private void buildNavBar() {
        String[] names = {"Play", "Speakers", "Listen", "Settings"};
        int[] icons = {Ui.TabIcon.PLAY, Ui.TabIcon.SPEAKERS, Ui.TabIcon.LISTEN, Ui.TabIcon.SETTINGS};
        LinearLayout host = new LinearLayout(this);
        navHost = host;
        host.setGravity(Gravity.CENTER_VERTICAL);
        host.setPadding(dp(14), 0, dp(14), dp(16));

        navBar = new LinearLayout(this);
        navBar.setPadding(dp(5), dp(5), dp(5), dp(5));
        navBar.setBackground(shape(0xF2101820, 999, 0x26FFFFFF));
        navBar.setElevation(dp(8));
        for (int i = 0; i < 4; i++) {
            final int k = i;
            LinearLayout s = new LinearLayout(this);
            s.setGravity(Gravity.CENTER);
            Ui.TabIcon ic = new Ui.TabIcon(this, icons[i]);
            TextView tx = label(names[i], 13, true, DARK);
            tx.setSingleLine(true);
            s.addView(ic, new LinearLayout.LayoutParams(dp(22), dp(22)));
            s.addView(tx, lp(-2, -2, 8, 0, 0, 0));
            s.setOnClickListener(v -> setTab(k));    // the whole segment is the button, not just the icon
            seg[i] = s; segIcon[i] = ic; segText[i] = tx;
            navBar.addView(s, new LinearLayout.LayoutParams(0, dp(48), 1f));
        }
        host.addView(navBar, new LinearLayout.LayoutParams(0, -2, 1f));

        shareBtn = new FrameLayout(this);
        pulse = new Ui.PulseRing(this, true);
        pulse.setVisibility(View.GONE);
        shareDisc = new View(this);
        shareDisc.setBackground(shape(Color.WHITE, 999, 0));
        shareIcon = new Ui.TabIcon(this, Ui.TabIcon.WAVE);
        shareIcon.setColor(DARK);
        shareBtn.addView(pulse, new FrameLayout.LayoutParams(dp(56), dp(56)));
        shareBtn.addView(shareDisc, new FrameLayout.LayoutParams(dp(56), dp(56)));
        FrameLayout.LayoutParams ip = new FrameLayout.LayoutParams(dp(26), dp(26)); ip.gravity = Gravity.CENTER;
        shareBtn.addView(shareIcon, ip);
        shareBtn.setOnClickListener(v -> { if (anyOn()) stopShare(); else { if (tab != 0) setTab(0); startShare(); } });
        press(shareBtn);
        LinearLayout.LayoutParams sp = new LinearLayout.LayoutParams(dp(56), dp(56)); sp.leftMargin = dp(10);
        host.addView(shareBtn, sp);

        FrameLayout.LayoutParams hp = new FrameLayout.LayoutParams(-1, -2); hp.gravity = Gravity.BOTTOM;
        root.addView(host, hp);
    }

    /** The selected tab grows into a white pill with its name; the others shrink to icons. */
    private void updateNav(boolean animate) {
        if (animate) { AutoTransition at = new AutoTransition(); at.setDuration(280); TransitionManager.beginDelayedTransition(navBar, at); }
        for (int i = 0; i < 4; i++) {
            boolean on = i == tab;
            seg[i].setBackground(on ? shape(Color.WHITE, 999, 0) : null);
            segText[i].setVisibility(on ? View.VISIBLE : View.GONE);
            segIcon[i].setColor(on ? DARK : 0xCCFFFFFF);
            ((LinearLayout.LayoutParams) seg[i].getLayoutParams()).weight = on ? 2.6f : 1f;
            seg[i].requestLayout();
        }
        updateShareButton();
    }
    private void updateShareButton() {
        boolean on = anyOn();
        pulse.setVisibility(on ? View.VISIBLE : View.GONE);
        shareDisc.setBackground(on ? shape(CORAL, 999, 0) : shape(Color.WHITE, 999, 0));
        shareIcon.setColor(on ? Color.WHITE : DARK);
    }

    // ------------------------------------------------------------------ first run: welcome, then a name
    private void showOnboarding() {
        final FrameLayout ob = new FrameLayout(this);
        GradientDrawable bg = new GradientDrawable(GradientDrawable.Orientation.TOP_BOTTOM, new int[]{0xFF040B14, 0xFF0D2640, 0xFF2A5580});
        ob.setBackground(bg);
        ob.setClickable(true);
        ob.addView(new Ui.GlowView(this, 0xD9D6E8F5, 0.5f, 1.08f, 0.62f), new FrameLayout.LayoutParams(-1, -1));
        ob.addView(new Ui.GrainView(this, 0.10f), new FrameLayout.LayoutParams(-1, -1));
        final FrameLayout stage = new FrameLayout(this);
        ob.addView(stage, new FrameLayout.LayoutParams(-1, -1));
        root.addView(ob, new FrameLayout.LayoutParams(-1, -1));
        stage.addView(welcomeStep(ob, stage), new FrameLayout.LayoutParams(-1, -1));
    }

    private View welcomeStep(final FrameLayout ob, final FrameLayout stage) {
        LinearLayout v = new LinearLayout(this);
        v.setOrientation(LinearLayout.VERTICAL);
        v.setGravity(Gravity.CENTER_HORIZONTAL);
        v.setPadding(dp(28), dp(80), dp(28), dp(36));
        LinearLayout top = new LinearLayout(this);
        top.setOrientation(LinearLayout.VERTICAL);
        TextView h = serif("Your music, in perfect sync, everywhere", 32, Color.WHITE); h.setGravity(Gravity.CENTER);
        TextView s = label("One song, every speaker, all at the same moment.", 14, false, 0xC0FFFFFF); s.setGravity(Gravity.CENTER);
        top.addView(h); top.addView(s, lp(-2, -2, 0, 14, 0, 0));
        v.addView(top, new LinearLayout.LayoutParams(-1, -2));
        View sp1 = new View(this); v.addView(sp1, new LinearLayout.LayoutParams(-1, 0, 1));
        v.addView(lockup(88, 38, true));
        View sp2 = new View(this); v.addView(sp2, new LinearLayout.LayoutParams(-1, 0, 1));
        TextView go = label("Get started", 16, true, Color.WHITE);
        go.setGravity(Gravity.CENTER); go.setPadding(0, dp(19), 0, dp(19));
        go.setBackground(shape(Color.BLACK, 999, 0));
        press(go);
        go.setOnClickListener(x -> {
            stage.animate().alpha(0).translationX(-dp(60)).setDuration(260).withEndAction(() -> {
                stage.removeAllViews(); stage.setTranslationX(dp(60));
                stage.addView(nameStep(ob, stage), new FrameLayout.LayoutParams(-1, -1));
                stage.animate().alpha(1).translationX(0).setDuration(320).start();
            }).start();
        });
        v.addView(go, new LinearLayout.LayoutParams(-1, -2));
        TextView cap = label("Sound is more than a speaker", 13, false, 0xFF16324F); cap.setGravity(Gravity.CENTER);
        v.addView(cap, lp(-1, -2, 0, 18, 0, 0));
        // everything except the lockup drifts in
        int[] delays = {300, 1200, 1400};
        View[] ins = {top, go, cap};
        for (int i = 0; i < ins.length; i++) { ins[i].setAlpha(0); ins[i].setTranslationY(dp(16)); ins[i].animate().alpha(1).translationY(0).setStartDelay(delays[i]).setDuration(800).start(); }
        return v;
    }

    private View nameStep(final FrameLayout ob, final FrameLayout stage) {
        LinearLayout v = new LinearLayout(this);
        v.setOrientation(LinearLayout.VERTICAL);
        v.setGravity(Gravity.CENTER_HORIZONTAL);
        v.setPadding(dp(28), dp(48), dp(28), dp(36));
        TextView back = label("<  Back", 14, false, 0xD9FFFFFF);
        back.setPadding(0, dp(8), dp(16), dp(8));
        back.setOnClickListener(x -> stage.animate().alpha(0).translationX(dp(60)).setDuration(220).withEndAction(() -> {
            stage.removeAllViews(); stage.setTranslationX(-dp(60));
            stage.addView(welcomeStep(ob, stage), new FrameLayout.LayoutParams(-1, -1));
            stage.animate().alpha(1).translationX(0).setDuration(300).start();
        }).start());
        v.addView(back, new LinearLayout.LayoutParams(-2, -2));
        View sp1 = new View(this); v.addView(sp1, new LinearLayout.LayoutParams(-1, 0, 1));
        LinearLayout mid = new LinearLayout(this);
        mid.setOrientation(LinearLayout.VERTICAL); mid.setGravity(Gravity.CENTER_HORIZONTAL);
        ImageView mark = new ImageView(this); mark.setImageResource(R.drawable.logo);
        mid.addView(mark, new LinearLayout.LayoutParams(dp(56), dp(56)));
        TextView h = serif("What should we call you?", 32, Color.WHITE); h.setGravity(Gravity.CENTER);
        mid.addView(h, lp(-1, -2, 0, 16, 0, 0));
        TextView s = label("This name is shown to everyone you connect with.", 14, false, 0xC0FFFFFF); s.setGravity(Gravity.CENTER);
        mid.addView(s, lp(-1, -2, 0, 12, 0, 0));
        final EditText f = field(Build.MODEL, prefs.getString("profileName", ""), InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_CAP_WORDS);
        f.setGravity(Gravity.CENTER); f.setBackground(shape(0x14FFFFFF, 999, 0x73FFFFFF));
        mid.addView(f, lp(-1, -2, 0, 32, 0, 0));
        v.addView(mid, new LinearLayout.LayoutParams(-1, -2));
        View sp2 = new View(this); v.addView(sp2, new LinearLayout.LayoutParams(-1, 0, 1));
        final TextView go = label("Continue", 16, true, Color.WHITE);
        go.setGravity(Gravity.CENTER); go.setPadding(0, dp(19), 0, dp(19));
        go.setBackground(shape(Color.BLACK, 999, 0)); go.setAlpha(0.4f);
        press(go);
        final Runnable finish = () -> {
            String n = f.getText().toString().trim();
            if (n.isEmpty()) return;
            if (n.length() > 24) n = n.substring(0, 24);
            prefs.edit().putString("profileName", n).putBoolean("onboarded", true).apply();
            android.view.inputmethod.InputMethodManager im = (android.view.inputmethod.InputMethodManager) getSystemService(Context.INPUT_METHOD_SERVICE);
            im.hideSoftInputFromWindow(f.getWindowToken(), 0);
            if (hostOn) { stopHost(); startHost(); }     // so everyone sees the new name
            ob.animate().alpha(0).setDuration(550).withEndAction(() -> root.removeView(ob)).start();
        };
        go.setOnClickListener(x -> finish.run());
        f.setImeOptions(android.view.inputmethod.EditorInfo.IME_ACTION_DONE);
        f.setOnEditorActionListener((tv, a, e) -> { finish.run(); return true; });
        f.addTextChangedListener(new android.text.TextWatcher() {
            @Override public void beforeTextChanged(CharSequence a, int b, int c, int d) {}
            @Override public void onTextChanged(CharSequence a, int b, int c, int d) { go.setAlpha(a.toString().trim().isEmpty() ? 0.4f : 1f); }
            @Override public void afterTextChanged(android.text.Editable e) {}
        });
        v.addView(go, new LinearLayout.LayoutParams(-1, -2));
        TextView cap = label("You can change it any time in Settings.", 13, false, 0xFF16324F); cap.setGravity(Gravity.CENTER);
        v.addView(cap, lp(-1, -2, 0, 18, 0, 0));
        View[] ins = {mid, go, cap};
        for (int i = 0; i < ins.length; i++) { ins[i].setAlpha(0); ins[i].setTranslationY(dp(16)); ins[i].animate().alpha(go == ins[i] || cap == ins[i] ? (ins[i] == go ? 0.4f : 1f) : 1f).translationY(0).setStartDelay(100 + i * 150).setDuration(700).start(); }
        return v;
    }

    // ------------------------------------------------------------------ pages
    private void setTab(int t) {
        if (t == tab) return;
        tab = t;
        if (!joined) {     // while listening, pages are only pages: the sound keeps playing
            if (t == 2) { stopShare(); stopHost(); prefs.edit().putString("mode", "join").apply(); scan(); }
            else { prefs.edit().putString("mode", "host").apply(); startHost(); }
        }
        updateNav(true);
        build();
    }

    private void build() {
        page.removeAllViews();
        peerInfo.clear(); heroBig = heroWord = heroSub = info = shareInfo = null; meter = null; heroArt = null; heroBits = null; codeField = null; addrField = null; nameField = null;
        switch (tab) {
            case 0: pageShare(); break;
            case 1: pageSpeakers(); break;
            case 2: pageListen(); break;
            default: pageSettings();
        }
        if (builtTab != tab) {   // cards drift up one after another when the page changes
            builtTab = tab;
            for (int i = 0; i < page.getChildCount(); i++) {
                View c = page.getChildAt(i);
                c.setAlpha(0); c.setTranslationY(dp(22));
                c.animate().alpha(1).translationY(0).setStartDelay(60L * i).setDuration(450).start();
            }
        }
    }

    private void pageShare() {
        hero("Sync health", "--", "Waiting", "0 speakers", 0);
        LinearLayout c = card();
        LinearLayout star = new LinearLayout(this); star.setGravity(Gravity.CENTER);
        star.addView(new Ui.SparkleView(this), new LinearLayout.LayoutParams(dp(96), dp(96)));
        c.addView(star, lp(-1, -2, 0, 0, 0, 0));
        TextView a = label("Your sound, everywhere", 12, false, MUTED); a.setGravity(Gravity.CENTER); c.addView(a, lp(-1, -2, 0, 0, 0, 8));
        String head = lineIn ? "Send what comes into this phone's audio input." : appUid != 0 ? "Send one app, and keep the rest of this phone to yourself." : "Send everything this phone plays to every speaker at once.";
        TextView hh = serif(head, 20, Color.WHITE); hh.setGravity(Gravity.CENTER); c.addView(hh, lp(-1, -2, 0, 0, 0, 14));
        LinearLayout r = new LinearLayout(this); r.setGravity(Gravity.CENTER);
        r.addView(chip("Everything", !lineIn && appUid == 0, INK, v -> { if (!anyOn()) { appUid = 0; lineIn = false; build(); } }), lp(-2, -2, 0, 0, 8, 0));
        r.addView(chip(appUid != 0 && !lineIn ? appName : "One app", appUid != 0 && !lineIn, INK, v -> { if (!anyOn()) { lineIn = false; chooseApp(); } }), lp(-2, -2, 0, 0, 8, 0));
        r.addView(chip("Line-in", lineIn, INK, v -> { if (!anyOn()) { lineIn = true; appUid = 0; build(); } }));
        c.addView(r, lp(-1, -2, 0, 0, 0, 14));
        boolean sharing = liveOn();
        TextView btn = sharing ? pill("Stop sharing", true, false, CORAL, v -> stopShare()) : bluePill("Start sharing", v -> startShare());
        c.addView(btn, lp(-1, -2, 0, 0, 0, 10));
        shareInfo = caption(c, "", MUTED); shareInfo.setGravity(Gravity.CENTER);
        caption(c, lineIn ? "Plug a cable into a USB audio adapter, or it uses the microphone. Android asks once for permission to use the audio input."
                : "Android asks once for permission to capture sound. Only audio is captured, never the screen. Apps that block capture (some music and video apps) stay silent.", MUTED);
        caption(c, "This phone's own speaker plays instantly and the other speakers a few tens of milliseconds later. Plug in headphones or turn this phone's volume down.", MUTED);
        if (!error.isEmpty()) caption(c, error, CORAL);
        songsCard();
        updateLive();
    }

    // ---- songs: web links and files, played here and on the speakers
    private void songsCard() {
        LinearLayout s = card();
        heading(s, "Songs");
        final List<String[]> q;
        synchronized (SongService.queue) { q = new ArrayList<>(SongService.queue); }
        if (q.isEmpty()) caption(s, "Nothing queued. Add a link to a song, or pick files from this phone.", MUTED);
        for (int i = 0; i < q.size(); i++) {
            boolean now = SongService.running && SongService.current == i;
            TextView t = label((now ? "Playing: " : (i + 1) + ".  ") + q.get(i)[1], 13, now, now ? Color.WHITE : 0xCCFFFFFF);
            t.setSingleLine(true); t.setEllipsize(android.text.TextUtils.TruncateAt.END);
            s.addView(t, lp(-1, -2, 0, 3, 0, 3));
        }
        LinearLayout r = row(s);
        add(r, pill("Add link", false, true, INK, v -> askLink()));
        add(r, pill("Add files", false, true, INK, v -> pickFiles()));
        if (!q.isEmpty() && !SongService.running) add(r, pill("Clear", false, true, INK, v -> { SongService.queue.clear(); build(); }));
        LinearLayout r2 = row(s);
        add(r2, pill(SongService.running ? "Stop songs" : "Play songs", !q.isEmpty() || SongService.running, false, SongService.running ? CORAL : INK, v -> toggleSongs()));
        if (SongService.running) add(r2, pill("Skip", false, false, INK, v -> startService(new Intent(this, SongService.class).setAction(SongService.NEXT))));
        caption(s, "This phone plays the songs too, a moment later, so it stays in step with the speakers. You can turn that off in Settings.", MUTED);
        if (!SongService.error.isEmpty()) caption(s, SongService.error, CORAL);
    }
    private void askLink() {
        final EditText e = field("https://example.com/song.mp3", "", InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_URI);
        FrameLayout box = new FrameLayout(this); box.setPadding(dp(20), dp(8), dp(20), 0); box.addView(e);
        new AlertDialog.Builder(this).setTitle("Add a link to a song").setView(box).setPositiveButton("Add", (d, w) -> {
            String u = e.getText().toString().trim();
            if (u.startsWith("http")) { SongService.queue.add(new String[]{u, titleFromLink(u)}); build(); }
        }).setNegativeButton("Cancel", null).show();
    }
    private void pickFiles() {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("audio/*").putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true);
        startActivityForResult(i, REQ_FILES);
    }
    private void addFile(Uri u) {
        try { getContentResolver().takePersistableUriPermission(u, Intent.FLAG_GRANT_READ_URI_PERMISSION); } catch (Exception ignored) {}
        String name = u.getLastPathSegment();
        try (Cursor c = getContentResolver().query(u, null, null, null, null)) {
            if (c != null && c.moveToFirst()) { int k = c.getColumnIndex(OpenableColumns.DISPLAY_NAME); if (k >= 0) name = c.getString(k); }
        } catch (Exception ignored) {}
        if (name != null) { int d = name.lastIndexOf('.'); if (d > 0) name = name.substring(0, d); }
        SongService.queue.add(new String[]{u.toString(), name == null ? "Song" : name});
    }
    private void toggleSongs() {
        if (SongService.running) { stopService(new Intent(this, SongService.class)); ui.postDelayed(this::build, 300); return; }
        error = "";
        if (joined) { error = "This phone is listening to " + joinName + ". Leave it on the Listen page first."; build(); return; }
        if (liveOn()) { error = "Stop sharing first. Songs and live sound use the same speakers."; build(); return; }
        if (SongService.queue.isEmpty()) { error = "Add a song first."; build(); return; }
        if (!hostOn) { startHost(); if (!hostOn) { build(); return; } }
        startForegroundService(new Intent(this, SongService.class).putExtra("index", 0));
        ui.postDelayed(this::build, 400);
    }

    private void pageSpeakers() {
        LinearLayout c = card();
        c.addView(tag("Join code"), lp(-2, -2, 0, 0, 0, 10));
        TextView code = serif(requirePin ? pin : "Open", requirePin ? 48 : 36, Color.WHITE);
        if (requirePin) code.setLetterSpacing(0.25f);
        c.addView(code);
        caption(c, requirePin ? "Type this on the other device." : "Anyone on this network can join. Turn the code on to prevent that.", MUTED);
        LinearLayout r = row(c);
        add(r, pill(requirePin ? "Turn code off" : "Turn code on", false, true, INK, v -> { requirePin = !requirePin; prefs.edit().putBoolean("requirePin", requirePin).apply(); nativeHostSetPin(requirePin ? pin : ""); build(); }));
        if (requirePin) add(r, pill("New code", false, true, INK, v -> { pin = String.format("%04d", new Random().nextInt(10000)); prefs.edit().putString("pin", pin).apply(); nativeHostSetPin(pin); build(); }));
        // the picture: scan it with a camera and the other device joins straight away
        final String link = shareLink();
        LinearLayout qrRow = new LinearLayout(this); qrRow.setGravity(Gravity.CENTER);
        ImageView qr = new ImageView(this);
        qr.setImageBitmap(Ui.qr(link, dp(220)));
        qr.setBackground(shape(Color.WHITE, 18, 0)); qr.setPadding(dp(10), dp(10), dp(10), dp(10));
        qrRow.addView(qr, new LinearLayout.LayoutParams(dp(180), dp(180)));
        c.addView(qrRow, lp(-1, -2, 0, 14, 0, 6));
        caption(c, "Or scan this picture with the other device's camera.", MUTED);
        LinearLayout lr = row(c);
        add(lr, pill("Share link", false, true, INK, v -> startActivity(Intent.createChooser(new Intent(Intent.ACTION_SEND).setType("text/plain").putExtra(Intent.EXTRA_TEXT, link), "Share link"))));

        LinearLayout zc = card();
        heading(zc, "Zones");
        caption(zc, "Group speakers into rooms. Each zone can play songs, live sound, or whichever is on.", MUTED);
        String[] zn = {"Main", "Second", "Third"}, zs = {"Auto", "Songs", "Live"};
        for (int zi = 0; zi < 3; zi++) {
            final int zk = zi;
            LinearLayout zr = row(zc);
            zr.addView(label(zn[zi], 14, true, Color.WHITE), new LinearLayout.LayoutParams(0, -2, 1));
            for (int si = 0; si < 3; si++) { final int sk = si; add(zr, chip(zs[si], zoneSrc[zi] == si, INK, v -> { zoneSrc[zk] = sk; prefs.edit().putInt("zoneSrc" + zk, sk).apply(); nativeHostZone(zk, sk); build(); })); }
        }

        LinearLayout m = card();
        LinearLayout hr = row(m);
        TextView h = heading(m, "All speakers"); m.removeView(h); hr.addView(h, new LinearLayout.LayoutParams(0, -2, 1));
        add(hr, pill(muteAll ? "Muted" : "Mute all", muteAll, true, CORAL, v -> { muteAll = !muteAll; nativeHostSetMaster(master, muteAll); build(); }));
        m.addView(slider(master, INK, v -> { master = v; nativeHostSetMaster(master, muteAll); }));
        caption(m, "While sharing, the phone's volume keys change this.", MUTED);

        List<String[]> peers = peers();
        peersSig = sig(peers);
        for (String[] p : peers) deviceCard(p);
        if (peers.isEmpty()) caption(card(), "No speakers yet. Open Sora on another device and join with the code above.", MUTED);
    }

    private void deviceCard(final String[] p) {
        final String id = p[0];
        LinearLayout c = card();
        LinearLayout top = row(c);
        int health = Integer.parseInt(p[3]);
        FrameLayout tile = new FrameLayout(this);
        GradientDrawable tg = new GradientDrawable(GradientDrawable.Orientation.TL_BR, new int[]{0xFF6F9CC0, 0xFF1B3552}); tg.setCornerRadius(dp(18));
        tile.setBackground(tg);
        ImageView lg = new ImageView(this); lg.setImageResource(R.drawable.logo);
        tile.addView(lg, new FrameLayout.LayoutParams(dp(30), dp(30), Gravity.CENTER));
        top.addView(tile, lp(dp(52), dp(52), 0, 0, 14, 0));
        LinearLayout nm = new LinearLayout(this); nm.setOrientation(LinearLayout.VERTICAL);
        nm.addView(label(p[1], 16, true, Color.WHITE));
        LinearLayout tg2 = new LinearLayout(this); tg2.setGravity(Gravity.CENTER_VERTICAL);
        View dot = new View(this); dot.setBackground(shape(health < 0 ? MINT : healthColor(health), 99, 0));
        tg2.addView(dot, lp(dp(8), dp(8), 0, 0, 6, 0));
        tg2.addView(label(health < 0 ? "Connecting" : "Health " + health, 12, false, MUTED));
        if (!p[2].isEmpty()) { TextView l = tag(p[2]); l.setTextSize(9); tg2.addView(l, lp(-2, -2, 8, 0, 0, 0)); }
        nm.addView(tg2, lp(-2, -2, 0, 3, 0, 0));
        top.addView(nm);

        LinearLayout v = row(c);
        SeekBar sb = slider(Integer.parseInt(p[4]), INK, val -> nativeHostEdit(id, 0, val));
        v.addView(sb, new LinearLayout.LayoutParams(0, -2, 1));
        final boolean[] muted = {p[5].equals("1")};
        final TextView mute = pill(muted[0] ? "Muted" : "Mute", muted[0], true, CORAL, null);
        mute.setOnClickListener(x -> { nativeHostEdit(id, 1, 0); muted[0] = !muted[0]; mute.setText(muted[0] ? "Muted" : "Mute");
            mute.setTextColor(muted[0] ? Color.WHITE : CORAL); mute.setBackground(muted[0] ? shape(CORAL, 999, 0) : shape(0x00000000, 999, 0x59FFFFFF)); });
        v.addView(mute, lp(-2, -2, 10, 0, 0, 0));

        LinearLayout ch = row(c);
        ch.addView(label("Channel", 12, false, MUTED), lp(dp(72), -2, 0, 0, 0, 0));
        final String[] chn = {"Stereo", "Left", "Right", "Mono"};
        final List<TextView> chips = new ArrayList<>();
        int cur = Integer.parseInt(p[6]);
        for (int i = 0; i < 4; i++) {
            final int k = i;
            TextView t = chip(chn[i], cur == i, INK, null);
            t.setOnClickListener(x -> { nativeHostEdit(id, 2, k);
                for (int j = 0; j < chips.size(); j++) { boolean s = j == k; chips.get(j).setTextColor(s ? DARK : Color.WHITE); chips.get(j).setBackground(s ? shape(Color.WHITE, 999, 0) : shape(0x00000000, 999, 0x59FFFFFF)); } });
            chips.add(t); add(ch, t);
        }
        LinearLayout zr2 = row(c);
        zr2.addView(label("Zone", 12, false, MUTED), lp(dp(72), -2, 0, 0, 0, 0));
        final String[] znm = {"Main", "Second", "Third"};
        final List<TextView> zchips = new ArrayList<>();
        int zcur = p.length > 13 ? Integer.parseInt(p[13]) : 0;
        for (int i = 0; i < 3; i++) {
            final int k = i;
            TextView t = chip(znm[i], zcur == i, INK, null);
            t.setOnClickListener(x -> { nativeHostEdit(id, 5, k);
                for (int j = 0; j < zchips.size(); j++) { boolean s = j == k; zchips.get(j).setTextColor(s ? DARK : Color.WHITE); zchips.get(j).setBackground(s ? shape(Color.WHITE, 999, 0) : shape(0x00000000, 999, 0x59FFFFFF)); } });
            zchips.add(t); add(zr2, t);
        }
        stepRow(c, "Offset", Integer.parseInt(p[7]), "Earlier", "Later", " ms", -2, 2, id, 3, "Remembered for this speaker");
        stepRow(c, "Bluetooth", Integer.parseInt(p[8]), "-10", "+10", " ms", -10, 10, id, 4, "Delay of a Bluetooth speaker, entered once");
        TextView in = caption(c, "", MUTED);
        peerInfo.put(id, in);
        in.setText(String.format("Health %s. Network %s ms, speaker %s ms, lost %s, late %s", p[3], p[9], p[10], p[11], p[12]));
    }

    private void stepRow(LinearLayout c, String name, int start, String minus, String plus, String unit, final int dm, final int dpl, final String id, final int field, String note) {
        LinearLayout r = row(c);
        r.addView(label(name, 12, false, MUTED), lp(dp(72), -2, 0, 0, 0, 0));
        final int[] val = {start};
        final TextView num = label(String.format("%+d%s", val[0], unit), 13, true, Color.WHITE);
        if (field == 4) num.setText(val[0] + unit);
        num.setGravity(Gravity.CENTER);
        add(r, pill(minus, false, true, INK, x -> { nativeHostEdit(id, field, dm); val[0] += dm; if (field == 4) val[0] = Math.max(0, val[0]); num.setText(field == 4 ? val[0] + unit : String.format("%+d%s", val[0], unit)); }));
        r.addView(num, lp(dp(64), -2, 0, 0, 8, 0));
        add(r, pill(plus, false, true, INK, x -> { nativeHostEdit(id, field, dpl); val[0] += dpl; num.setText(field == 4 ? val[0] + unit : String.format("%+d%s", val[0], unit)); }));
    }

    private void pageListen() {
        if (joined) {
            hero("Listening to " + joinName, "--", "Waiting", "", 2);
            LinearLayout c = card();
            info = caption(c, "", MUTED);
            LinearLayout r = row(c);
            r.addView(label("Offset", 12, false, MUTED), lp(-2, -2, 0, 0, 12, 0));
            final TextView trim = label("+0 ms", 13, true, Color.WHITE);
            add(r, pill("Earlier", false, true, INK, v -> trim.setText(String.format("%+.0f ms", nativeAddTrim(-2)))));
            r.addView(trim, lp(dp(64), -2, 0, 0, 8, 0));
            add(r, pill("Later", false, true, INK, v -> trim.setText(String.format("%+.0f ms", nativeAddTrim(2)))));
            c.addView(pill("Leave", false, false, CORAL, v -> { leave(true); build(); }), lp(-2, -2, 0, 10, 0, 0));
            updateLive();
            return;
        }
        LinearLayout c = card();
        heading(c, "Hosts nearby");
        if (found.isEmpty()) caption(c, "Looking. The other device needs Sora open.", MUTED);
        for (final String[] f : found) {
            LinearLayout r = new LinearLayout(this);
            r.setGravity(Gravity.CENTER_VERTICAL);
            r.setPadding(dp(18), dp(6), dp(8), dp(6));
            r.setBackground(shape(0x12FFFFFF, 999, 0));
            TextView n = label(f[0] + (f[1].equals("1") ? "  (code)" : ""), 14, true, Color.WHITE);
            r.addView(n, new LinearLayout.LayoutParams(0, -2, 1));
            r.addView(pill("Join", true, true, INK, v -> joinNow(f[2], f[0], codeField.getText().toString())));
            c.addView(r, lp(-1, -2, 0, 4, 0, 4));
        }
        LinearLayout k = card();
        heading(k, "Code");
        codeField = field("4 digits, if the host asks", prefs.getString("joinPin", ""), InputType.TYPE_CLASS_NUMBER);
        k.addView(codeField);
        heading(k, "Or type an address or link").setPadding(0, dp(14), 0, 0);
        addrField = field("192.168.0.10 or usc://...", prefs.getString("addr", ""), InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_URI);
        k.addView(addrField);
        k.addView(bluePill("Join", v -> joinTyped()), lp(-1, -2, 0, 14, 0, 6));
        caption(k, "If Wi-Fi and a cable both connect the devices, the faster one is used, and it switches by itself if one drops. You can also scan the host's picture with your camera.", MUTED);
        if (!error.isEmpty()) caption(k, error, CORAL);
    }

    private void pageSettings() {
        LinearLayout n = card();
        heading(n, "Your name");
        nameField = field(Build.MODEL, prefs.getString("profileName", ""), InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_CAP_WORDS);
        n.addView(nameField);
        n.addView(pill("Save", true, false, INK, v -> {
            String nm = nameField.getText().toString().trim();
            if (nm.length() > 24) nm = nm.substring(0, 24);
            prefs.edit().putString("profileName", nm).apply();
            if (hostOn) { stopHost(); startHost(); }
        }), lp(-2, -2, 0, 12, 0, 4));
        caption(n, "Shown to everyone you connect with.", MUTED);

        LinearLayout qc = card();
        heading(qc, "Audio quality");
        toggleRow(qc, "Smooth over lost packets", "If a packet is lost, fade through the gap instead of cutting to silence. Plays on this phone.", qConceal, on -> { qConceal = on; prefs.edit().putBoolean("qConceal", on).apply(); nativeConceal(on); });
        toggleRow(qc, "Repair lost packets", "Sends a small repair packet after every four, so one lost packet can be rebuilt. About 25% more network traffic.", qRepair, on -> { qRepair = on; prefs.edit().putBoolean("qRepair", on).apply(); applyQuality(); });
        toggleRow(qc, "24-bit audio", q24 && hostOn && !nativeActive24() ? "On, but a connected speaker cannot play 24-bit yet, so everyone is getting 16-bit. It switches back by itself when that speaker leaves." : "Cleaner quiet sound. About 50% more network traffic. A speaker that cannot play it makes everyone fall back to 16-bit.", q24, on -> { q24 = on; prefs.edit().putBoolean("q24", on).apply(); applyQuality(); });
        toggleRow(qc, "Automatic delay", "Adds a little delay when speakers report late or lost audio, and removes it again after a calm half minute.", qAdaptive, on -> { qAdaptive = on; prefs.edit().putBoolean("qAdaptive", on).apply(); applyQuality(); });
        toggleRow(qc, "Say song names aloud", "When listening, speak the title each time the host changes song.", speakTitles, on -> { speakTitles = on; prefs.edit().putBoolean("speakTitles", on).apply(); });
        toggleRow(qc, "Play songs on this phone too", "When this phone is the host, it plays songs a moment after sending them, in step with the speakers.", songsOnPhone, on -> { songsOnPhone = on; SongService.playOnPhone = on; prefs.edit().putBoolean("songsOnPhone", on).apply(); });

        LinearLayout c = card();
        heading(c, "Delay (when sharing)");
        LinearLayout r = row(c);
        final int[] mg = {12, 25, 80};
        String[] nm = {"Lowest", "Safe", "Extra safe"};
        for (int i = 0; i < 3; i++) { final int k = i; add(r, chip(nm[i], margin == mg[i], INK, v -> { margin = mg[k]; prefs.edit().putInt("margin", margin).apply(); nativeHostSetNet(margin); build(); })); }
        caption(c, "Measured from timestamps on every device. Lowest is the least delay. Safe and Extra safe add margin when Wi-Fi is busy.", MUTED);

        LinearLayout s = card();
        heading(s, "Startup");
        LinearLayout a = row(s);
        a.addView(label("Rejoin the last host automatically", 14, false, Color.WHITE), new LinearLayout.LayoutParams(0, -2, 1));
        a.addView(toggle(prefs.getBoolean("autoJoin", true), on -> prefs.edit().putBoolean("autoJoin", on).apply()));
        caption(s, "Android does not let apps start themselves at boot; open Sora once and it reconnects.", MUTED);

        LinearLayout p = card();
        heading(p, "Keeping it fast");
        caption(p, "While listening, Sora holds a low-latency Wi-Fi lock and a foreground notification, so the screen can be off. For the least delay use headphones or the phone speaker. Bluetooth speakers add delay you can enter on the host.", MUTED);
    }

    private void toggleRow(LinearLayout parent, String title, String note, boolean on, final java.util.function.Consumer<Boolean> l) {
        LinearLayout r = row(parent);
        r.addView(label(title, 14, false, Color.WHITE), new LinearLayout.LayoutParams(0, -2, 1));
        r.addView(toggle(on, l));
        caption(parent, note, MUTED);
    }

    // ------------------------------------------------------------------ host
    private void startHost() {
        if (hostOn) return;
        String err = nativeHostStart(myName(), requirePin ? pin : "", devices, margin);
        if (!err.isEmpty()) { error = err; return; }
        hostOn = true;
        nativeHostSetMaster(master, muteAll);
        applyQuality(); applyZones();
    }
    private void stopHost() {
        if (!hostOn) return;
        devices = nativeHostStop();
        prefs.edit().putString("devices", devices).apply();
        hostOn = false;
    }
    private List<String[]> peers() {
        List<String[]> out = new ArrayList<>();
        if (!hostOn) return out;
        for (String line : nativeHostPeers().split("\n")) {
            if (line.isEmpty()) continue;
            String[] f = line.split("\t", -1);
            if (f.length >= 13) out.add(f);
        }
        return out;
    }
    private String sig(List<String[]> peers) { StringBuilder b = new StringBuilder(); for (String[] p : peers) b.append(p[0]).append(','); return b.toString(); }

    private void chooseApp() {
        PackageManager pm = getPackageManager();
        Intent main = new Intent(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_LAUNCHER);
        final List<String> names = new ArrayList<>();
        final List<Integer> uids = new ArrayList<>();
        List<ResolveInfo> apps = pm.queryIntentActivities(main, 0);
        Collections.sort(apps, (x, y) -> x.loadLabel(pm).toString().compareToIgnoreCase(y.loadLabel(pm).toString()));
        for (ResolveInfo ri : apps) {
            if (ri.activityInfo.packageName.equals(getPackageName())) continue;
            names.add(ri.loadLabel(pm).toString()); uids.add(ri.activityInfo.applicationInfo.uid);
        }
        new AlertDialog.Builder(this).setTitle("Share which app?").setItems(names.toArray(new String[0]), (d, i) -> {
            appUid = uids.get(i); appName = names.get(i); build();
        }).show();
    }

    private void startShare() {
        error = "";
        if (joined) { error = "This phone is listening to " + joinName + ". Leave it on the Listen page to share this phone's sound."; build(); return; }
        if (!hostOn) { startHost(); if (!hostOn) { build(); return; } }
        if (SongService.running) { error = "Stop the songs first. Songs and live sound use the same speakers."; build(); return; }
        if (joined) { error = "This phone is listening to " + joinName + ". Leave it on the Listen page first."; build(); return; }
        if (lineIn) {
            if (checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED) { requestPermissions(new String[]{Manifest.permission.RECORD_AUDIO}, REQ_MIC); return; }
            PowerManager pm0 = (PowerManager) getSystemService(Context.POWER_SERVICE);
            if (wake == null) wake = pm0.newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "usc:share");
            if (!wake.isHeld()) wake.acquire();
            lockWifi();
            startForegroundService(new Intent(this, LineInService.class));
            ui.postDelayed(this::build, 600);
            return;
        }
        if (Build.VERSION.SDK_INT < 29) { error = "Sharing this phone's sound needs Android 10 or newer."; build(); return; }
        if (checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED) {
            requestPermissions(new String[]{Manifest.permission.RECORD_AUDIO}, REQ_AUDIO);
            return;
        }
        MediaProjectionManager mpm = (MediaProjectionManager) getSystemService(Context.MEDIA_PROJECTION_SERVICE);
        startActivityForResult(mpm.createScreenCaptureIntent(), REQ_PROJECTION);
    }
    @Override public void onRequestPermissionsResult(int code, String[] perms, int[] res) {
        if (code == REQ_MIC) {
            if (res.length > 0 && res[0] == PackageManager.PERMISSION_GRANTED) startShare();
            else { error = "Allow the audio input so Sora can send line-in."; build(); }
            return;
        }
        if (code == REQ_AUDIO) {
            if (res.length > 0 && res[0] == PackageManager.PERMISSION_GRANTED) startShare();
            else { error = "Allow audio capture so Sora can share this phone's sound."; build(); }
        }
    }
    @Override protected void onActivityResult(int req, int result, Intent data) {
        if (req == REQ_FILES) {
            if (result == RESULT_OK && data != null) {
                if (data.getClipData() != null) for (int i = 0; i < data.getClipData().getItemCount(); i++) addFile(data.getClipData().getItemAt(i).getUri());
                else if (data.getData() != null) addFile(data.getData());
                build();
            }
            return;
        }
        if (req != REQ_PROJECTION) return;
        if (result != RESULT_OK || data == null) { error = "Sharing was not allowed."; build(); return; }
        Intent svc = new Intent(this, ShareService.class).putExtra("code", result).putExtra("data", data).putExtra("uid", appUid);
        startForegroundService(svc);
        PowerManager pm = (PowerManager) getSystemService(Context.POWER_SERVICE);
        if (wake == null) wake = pm.newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "usc:share");
        if (!wake.isHeld()) wake.acquire();
        lockWifi();
        ui.postDelayed(this::build, 600);
    }
    private void stopShare() {
        stopService(new Intent(this, ShareService.class));
        stopService(new Intent(this, LineInService.class));
        stopService(new Intent(this, SongService.class));
        if (!joined) { release(); }
    }

    // ------------------------------------------------------------------ listening
    private void scan() {
        if (scanning) return;
        scanning = true;
        new Thread(() -> {
            final String[] list = nativeDiscover();
            ui.post(() -> {
                scanning = false;
                found.clear();
                for (String s : list) found.add(s.split("\\|", 3));
                if (tab == 2 && !joined && codeField == null) build();
                else if (tab == 2 && !joined) rebuildListSoon();
                afterScan();
            });
        }).start();
    }
    private int lastFoundCount = -1, lastSongIdx = -2;
    private void rebuildListSoon() { if (found.size() != lastFoundCount && !(codeField != null && codeField.hasFocus()) && !(addrField != null && addrField.hasFocus())) build(); lastFoundCount = found.size(); }

    private void afterScan() {   // remembered host: join it at start-up, or find it again at a new address after a drop
        String name = joined ? joinName : prefs.getString("joinName", "");
        if (name.isEmpty() || (tab != 2 && !joined)) return;
        if (joined && joinDenied) return;      // a host that asked for a code is never retried by itself
        boolean lost = joined && System.currentTimeMillis() - lastGood > 10000;
        if (joined && !lost) return;
        if (!joined && !(prefs.getBoolean("autoJoin", true) && prefs.getBoolean("joinAuto", false))) return;
        for (String[] f : found) if (f[0].equals(name)) { joinNow(f[2], f[0], prefs.getString("pin." + name, "")); return; }
        String addr = prefs.getString("addr", "");
        if (!joined && !addr.isEmpty()) joinNow(addr, name, prefs.getString("pin." + name, ""));
    }

    private void joinTyped() {
        String typed = addrField.getText().toString().trim(), code = codeField.getText().toString().trim(), label = typed;
        String r = nativeParseLink(typed);
        if (!r.isEmpty()) { String[] p = r.split("\\|", -1); typed = p[0]; if (!p[1].isEmpty()) code = p[1]; label = p[2].isEmpty() ? p[0] : p[2]; }
        if (typed.isEmpty()) { error = "Pick a host from the list, or type its address."; build(); return; }
        prefs.edit().putString("addr", typed).apply();
        joinNow(typed, label, code);
    }

    private void joinNow(String addrs, String name, String code) {
        error = "";
        if (code == null) code = "";
        if (code.isEmpty()) code = prefs.getString("pin." + name, "");
        String err = nativeJoin(addrs, myName(), code, deviceId);
        if (!err.isEmpty()) { error = err; build(); return; }
        joined = true; joinName = name; joinAddrs = addrs; lastGood = System.currentTimeMillis();
        joinDenied = false; joinPersisted = false; pendingName = name; pendingPin = code;   // remembered only after the host has really answered
        PowerManager pm = (PowerManager) getSystemService(Context.POWER_SERVICE);
        if (wake == null) wake = pm.newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "usc:play");
        if (!wake.isHeld()) wake.acquire();
        lockWifi();
        startForegroundService(new Intent(this, KeepAliveService.class).putExtra("host", name));
        build();
    }
    private void lockWifi() {
        if (wifi != null && wifi.isHeld()) return;
        WifiManager wm = (WifiManager) getApplicationContext().getSystemService(Context.WIFI_SERVICE);
        // Keeps the Wi-Fi radio awake and fast. Without it phones batch packets and add 50-200 ms of jitter.
        wifi = wm.createWifiLock(Build.VERSION.SDK_INT >= 29 ? WifiManager.WIFI_MODE_FULL_LOW_LATENCY : WifiManager.WIFI_MODE_FULL_HIGH_PERF, "usc:wifi");
        wifi.acquire();
    }
    private void release() {
        if (wake != null && wake.isHeld()) wake.release();
        if (wifi != null && wifi.isHeld()) wifi.release();
    }
    private void leave(boolean user) {
        nativeLeave();
        joined = false;
        if (user) prefs.edit().putBoolean("joinAuto", false).apply();
        stopService(new Intent(this, KeepAliveService.class));
        if (!anyOn()) release();
    }

    // ------------------------------------------------------------------ periodic update
    private void tick() {
        tickCount++;
        if (tab == 2 && !joined && tickCount % 12 == 0) scan();
        if (joined && !joinDenied && tickCount % 20 == 0 && System.currentTimeMillis() - lastGood > 10000) scan();
        if (joined) {
            String[] st = nativeStats().split("\\|", 19);
            if (st.length > 0 && st[0].equals("2")) {
                lastGood = System.currentTimeMillis();
                if (!joinPersisted) { joinPersisted = true; prefs.edit().putString("joinName", pendingName).putString("pin." + pendingName, pendingPin).putString("joinPin", pendingPin).putBoolean("joinAuto", true).apply(); }
            }
            if (st.length > 15) joinDenied = st[15].equals("1");
            if (st.length >= 19) {
                listenTitle = st[17];
                if (!listenTitle.equals(spoken)) { spoken = listenTitle; if (speakTitles && !listenTitle.isEmpty()) speak(listenTitle); }
                if (!listenTitle.equals(notifTitle)) { notifTitle = listenTitle; startForegroundService(new Intent(this, KeepAliveService.class).putExtra("host", joinName).putExtra("title", listenTitle)); }
            }
        } else if (!listenTitle.isEmpty()) { listenTitle = ""; spoken = ""; notifTitle = ""; }
        if (hostOn) {
            nativeHostSongs(SongService.running);
            if (tickCount % 4 == 0) { nativeHostNow(hostTitle()); String[] hb = hostInfo.split("\\|", 3); if (hb.length > 0 && !hb[0].isEmpty()) try { SongService.bufferMs = Double.parseDouble(hb[0]); } catch (NumberFormatException ignored) {} }
        }
        if (hostOn && tickCount % 4 == 0) {
            hostInfo = nativeHostInfo();
            String[] p = hostInfo.split("\\|", 3);
            if (p.length == 3 && !p[2].isEmpty()) { devices = p[2]; prefs.edit().putString("devices", devices).apply(); }
            if (tab == 1 && !sig(peers()).equals(peersSig)) build();
        }
        if (anyOn() != lastSharing) { lastSharing = anyOn(); updateShareButton(); if (tab == 0) build(); }
        if (SongService.running && tab == 0 && SongService.current != lastSongIdx) { lastSongIdx = SongService.current; build(); }
        if (!ShareService.error.isEmpty() && tab == 0 && error.isEmpty()) { error = ShareService.error; build(); }
        updateLive();
        ui.postDelayed(this::tick, 250);
    }

    private void updateLive() {
        if (tab == 0 && heroBig != null) {
            List<String[]> peers = peers();
            int h = 101;
            for (String[] p : peers) { int v = Integer.parseInt(p[3]); if (v >= 0) h = Math.min(h, v); }
            String[] hi = hostInfo.split("\\|", 3);
            heroBig.setText(h == 101 ? "--" : String.valueOf(h));
            heroWord.setText(healthWord(h == 101 ? -1 : h));
            if (heroArt != null) heroArt.setConnected(!peers.isEmpty());
            showBits(anyOn() ? (q24 && nativeActive24() ? 24 : 16) : 0);
            String ht = hostTitle();
            heroSub.setText(peers.size() + " speaker" + (peers.size() == 1 ? "" : "s") + "\nDelay " + (hi.length > 0 && !hi[0].isEmpty() ? hi[0] : "0") + " ms" + (ht.isEmpty() ? "" : "\nNow playing: " + ht));
            if (shareInfo != null) {
                boolean on = anyOn(), hearing = livePeak() > 0.0005f;
                shareInfo.setText(on ? (hearing ? "Sending now. Speakers play it a moment after this phone does." : "Nothing is playing yet. Start something on this phone.")
                        : appUid != 0 ? "Sends only " + appName + "." : "Sends everything this phone plays.");
                shareInfo.setTextColor(on ? (hearing ? MINT : AMBER) : MUTED);
            }
        }
        if (tab == 1) for (String[] p : peers()) { TextView t = peerInfo.get(p[0]); if (t != null) t.setText(String.format("Health %s. Network %s ms, speaker %s ms, lost %s, late %s", p[3], p[9], p[10], p[11], p[12])); }
        if (tab == 2 && joined && heroBig != null) {
            String[] p = nativeStats().split("\\|", 19);
            if (p.length < 19) return;
            boolean conn = p[0].equals("2"), reach = !p[0].equals("0"), denied = p[15].equals("1");
            if (conn) lastGood = System.currentTimeMillis();
            int h = Integer.parseInt(p[9]);
            heroBig.setText(conn ? String.valueOf(h) : "--");
            heroWord.setText(conn ? healthWord(h) : denied ? "Wrong code" : "Waiting");
            if (heroArt != null) heroArt.setConnected(conn);
            showBits(conn ? nativeBits() : 0);
            heroSub.setText((reach ? (p[1].isEmpty() ? "Connecting" : "via " + p[1]) : "No reply yet") + (p[17].isEmpty() ? "" : "\nNow playing: " + p[17]));
            String[] chn = {"stereo", "left", "right", "mono"};
            StringBuilder b = new StringBuilder();
            if (reach) {
                b.append("Network ").append(p[2]).append(" ms, speaker ").append(p[3]).append(" ms, lost ").append(p[4]).append(", late ").append(p[5]);
                b.append("\nSet by the host: volume ").append(p[12].equals("1") ? "muted" : p[11]).append(", channel ").append(chn[Math.min(3, Integer.parseInt(p[13]))]);
                if (Integer.parseInt(p[14]) > 0) b.append(", Bluetooth delay ").append(p[14]).append(" ms");
                if (Integer.parseInt(p[10]) > 0) b.append("\nMoved between Wi-Fi and cable ").append(p[10]).append(" time(s) automatically.");
            } else b.append("No reply yet. Make sure the host is open and both devices are on the same network.");
            if (denied) b.append("\nThe host asked for a code. Leave, type the code shown on the host, and join again.");
            if (Integer.parseInt(p[16]) > 0) b.append("\nRepaired ").append(p[16]).append(" lost packets.");
            b.append("\n").append(p[18]);
            info.setText(b.toString());
        }
    }
}
