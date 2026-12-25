package app.ebac.ebachat.blood;

import android.app.Activity;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.view.WindowInsetsController;
import java.util.Locale;

/** The app's one screen. The program itself is Blood's, on a thread of its own (../../jni.c), and lives as long as the process does. */
public final class Main extends Activity {
    static { System.loadLibrary("ebachat"); }
    private static native void start(android.content.res.AssetManager assets, String home, String cache, String language, int w, int h, float scale);
    static final Handler ui = new Handler(Looper.getMainLooper());
    private static boolean started;
    Screen screen;
    private boolean ready;
    private final Runnable enough = () -> ready = true;
    private final BroadcastReceiver clock = new BroadcastReceiver() {
        @Override public void onReceive(Context c, Intent i) { Host.event(Host.CLOCK, 0, 0, 0, 0, null); }
    };

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        Host.app = getApplicationContext();
        Host.main = this;
        if (started) Host.event(Host.PHONE, Host.FRESH, 0, 0, 0, null); // the screen before this one was swiped away
        screen = new Screen(this);
        setContentView(screen);
        screen.requestFocus(); // for a keyboard with keys
        // Until there is a first picture the system keeps its splash screen, or its snapshot of the app, up.
        ui.postDelayed(enough, 3000);
        screen.getViewTreeObserver().addOnPreDrawListener(() -> ready);
        IntentFilter f = new IntentFilter(Intent.ACTION_TIME_CHANGED);
        f.addAction(Intent.ACTION_TIMEZONE_CHANGED);
        registerReceiver(clock, f);
        if (state == null) post(getIntent());
    }
    @Override protected void onNewIntent(Intent i) { super.onNewIntent(i); setIntent(i); post(i); }
    /** With the first screen, or without one, for the messages alone (Online). */
    static void begin() {
        if (started) return;
        started = true;
        android.util.DisplayMetrics d = Host.app.getResources().getDisplayMetrics();
        start(Host.app.getAssets(), Host.app.getFilesDir().getPath(), Host.app.getCacheDir().getPath(), Locale.getDefault().toLanguageTag().replace('-', '_'), d.widthPixels, d.heightPixels, d.density);
        Host.groups();
        // The network is back, or is another one now: the connection is made or looked at again at once.
        Host.app.getSystemService(android.net.ConnectivityManager.class).registerDefaultNetworkCallback(new android.net.ConnectivityManager.NetworkCallback() {
            @Override public void onAvailable(android.net.Network n) { Host.event(Host.CLOCK, 0, 1, 0, 0, null); }
        });
    }
    /** A tap on a notification: the post it is about. */
    private static void post(Intent i) {
        String id = i == null ? null : i.getStringExtra(Host.POST);
        if (id != null) Host.event(Host.TOAST, 0, 1, 0, 0, Host.bytes(id));
    }
    /** The first frame on a new surface is there. */
    void drawn() { ui.removeCallbacks(enough); ready = true; screen.invalidate(); screen.drawn(); }

    @Override public void onWindowFocusChanged(boolean on) { super.onWindowFocusChanged(on); Host.front(on); }
    /** Not covered as a whole: it may be so without the focus, under a dialog or beside another app. */
    static volatile boolean seen;
    @Override protected void onStart() { super.onStart(); seen = true; }
    @Override protected void onStop() { super.onStop(); seen = false; Host.front(false); }
    @SuppressWarnings("deprecation") // the new way needs the whole app to promise it
    @Override public void onBackPressed() { if (!screen.closeEdit()) Host.event(Host.PHONE, Host.BACK, 0, 0, 0, null); }
    @Override protected void onActivityResult(int request, int result, Intent data) { super.onActivityResult(request, result, data); Host.picked(request, result == RESULT_OK ? data : null); }
    @Override protected void onDestroy() {
        super.onDestroy();
        unregisterReceiver(clock);
        if (Host.main == this) Host.main = null;
        // Swiped away from the list of apps it goes on for the messages (Online); over is over, and signed out there is nothing to wait for.
        if (isFinishing() && (Host.over || Host.online() == null)) { stopService(new Intent(this, Online.class)); android.os.Process.killProcess(android.os.Process.myPid()); }
    }

    /** The colours of the system's bars; bit 24 of each: dark icons. */
    @SuppressWarnings("deprecation") // the flags are for Android before 11
    void bars(int top, int bottom) {
        getWindow().setStatusBarColor(0xFF000000 | top);
        getWindow().setNavigationBarColor(0xFF000000 | bottom);
        getWindow().getDecorView().setBackgroundColor(0xFF000000 | bottom);
        boolean darkTop = (top >> 24 & 1) != 0, darkBottom = (bottom >> 24 & 1) != 0;
        if (Build.VERSION.SDK_INT >= 30) {
            WindowInsetsController c = getWindow().getInsetsController();
            int t = WindowInsetsController.APPEARANCE_LIGHT_STATUS_BARS, b = WindowInsetsController.APPEARANCE_LIGHT_NAVIGATION_BARS;
            if (c != null) c.setSystemBarsAppearance((darkTop ? t : 0) | (darkBottom ? b : 0), t | b);
        } else {
            int t = android.view.View.SYSTEM_UI_FLAG_LIGHT_STATUS_BAR, b = android.view.View.SYSTEM_UI_FLAG_LIGHT_NAVIGATION_BAR;
            getWindow().getDecorView().setSystemUiVisibility((darkTop ? t : 0) | (darkBottom ? b : 0));
        }
    }
}
