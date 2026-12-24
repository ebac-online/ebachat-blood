package app.ebac.ebachat.blood;

import android.Manifest;
import android.app.Dialog;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.content.ActivityNotFoundException;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.ContentResolver;
import android.content.ContentValues;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.database.Cursor;
import android.graphics.Color;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.provider.MediaStore;
import android.provider.OpenableColumns;
import android.provider.Settings;
import android.service.notification.StatusBarNotification;
import android.view.Gravity;
import android.view.ViewGroup;
import android.webkit.MimeTypeMap;
import android.widget.FrameLayout;
import android.widget.MediaController;
import android.widget.TextView;
import android.widget.Toast;
import android.widget.VideoView;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import java.util.TimeZone;

/** What the program asks the phone for (../../sys.c, by the numbers of ../../eb.h) and what the phone tells it. */
final class Host {
    private Host() {}
    static Context app;
    static volatile Main main; // null while the screen is gone

    /** A result for the program: the kinds are those of ../ebwin.h. */
    static native void event(long kind, long id, long a, long b, long c, byte[] data);
    static native void front(boolean on);
    static final int HTTP = 1, CLOCK = 12, TOAST = 14, PHONE = 22, UPDATE = 23;
    static final int TYPED = 1, BACK = 2, FILES = 3, GROUPS = 4, FRESH = 5; // the ids of PHONE, mirrored in app/native.blood

    static final int OPEN = 1, ZONE = 2, ZONE_NAME = 3, COPY = 4, PASTE = 5, PASTE_HTML = 6, PASTE_FILES = 7, COPY_PICTURE = 8, NOTIFY = 9, NOTIFY_CLEAR = 10, SILENCED = 11, PICK = 12, SAVED = 13,
        ANIMATIONS = 14, OS = 15, FIELD = 16, BARS = 17, PLAY = 18, ONLINE = 19, LEAVE = 20, QUIT = 21, DRAWN = 22, SHA1 = 23, INSTALL = 24, INSTALLED = 25;

    static byte[] bytes(String s) { return s.getBytes(StandardCharsets.UTF_8); }
    private static String str(byte[] b) { return b == null ? "" : new String(b, StandardCharsets.UTF_8); }
    private static void onScreen(java.util.function.Consumer<Main> f) { Main.ui.post(() -> { Main m = main; if (m != null) f.accept(m); }); }

    static long ask(int what, final long a, final long b, byte[] x, byte[] y, byte[] z, byte[][] out) throws Exception {
        switch (what) {
            case OPEN: return open(str(x));
            case ZONE: {
                String id = str(x); TimeZone t = TimeZone.getTimeZone(id);
                return t.getID().equals("GMT") && !id.equals("GMT") ? Integer.MIN_VALUE : t.getOffset(a) / 1000; } // it answers GMT for a name it doesn't know
            case ZONE_NAME: out[0] = bytes(TimeZone.getDefault().getID()); return 1;
            case COPY: clipboard().setPrimaryClip(ClipData.newPlainText(null, str(x))); return 1;
            case PASTE: { ClipData.Item i = pasted(); CharSequence s = i == null ? null : i.getUri() != null && i.getText() == null ? null : i.coerceToText(app); if (s != null) out[0] = bytes(s.toString()); return 1; }
            case PASTE_HTML: { ClipData.Item i = pasted(); if (i != null && i.getHtmlText() != null) out[0] = bytes(i.getHtmlText()); return 1; }
            case PASTE_FILES: {
                ClipData c = clipboard().getPrimaryClip(); StringBuilder s = new StringBuilder();
                for (int i = 0; c != null && i < c.getItemCount(); i++) { Uri u = c.getItemAt(i).getUri(); String p = u == null || !"content".equals(u.getScheme()) ? null : copied(u, null); if (p != null) s.append(p).append('\n'); }
                if (s.length() > 0) out[0] = bytes(s.toString());
                return 1; }
            case COPY_PICTURE: {
                android.graphics.BitmapFactory.Options o = new android.graphics.BitmapFactory.Options(); o.inJustDecodeBounds = true;
                android.graphics.BitmapFactory.decodeFile(str(x), o);
                String e = o.outMimeType == null ? null : MimeTypeMap.getSingleton().getExtensionFromMimeType(o.outMimeType); File f = new File(str(x) + "." + (e == null ? "png" : e));
                if (!new File(str(x)).renameTo(f)) return 0;
                clipboard().setPrimaryClip(ClipData.newUri(app.getContentResolver(), f.getName(), Files.uri(f))); return 1; }
            case NOTIFY: notify(str(x), str(y), str(z)); return 1;
            case NOTIFY_CLEAR: { String g = str(x); for (StatusBarNotification s : notes().getActiveNotifications()) if (g.equals(s.getNotification().extras.getString(GROUP))) notes().cancel(s.getTag(), s.getId()); return 1; }
            case SILENCED: return notes().areNotificationsEnabled() ? 0 : 1;
            case PICK: onScreen(m -> pick(m, a, b != 0)); return 1;
            case SAVED: return saved(new File(str(x)), str(y)) ? 1 : 0;
            case ANIMATIONS: return Settings.Global.getFloat(app.getContentResolver(), Settings.Global.ANIMATOR_DURATION_SCALE, 1) > 0 ? 1 : 0;
            case OS: out[0] = bytes("Android " + Build.VERSION.RELEASE + " (API " + Build.VERSION.SDK_INT + ", " + Build.MANUFACTURER + " " + Build.MODEL + ")"); return 1;
            case FIELD: { String s = str(x); onScreen(m -> m.screen.field((int) (a >>> 32) & 255, a >>> 40, (int) a, (int) b, (int) (b >>> 32), s)); return 1; }
            case BARS: onScreen(m -> m.bars((int) a, (int) b)); return 1;
            case PLAY: { String url = str(x); String[] words = str(z).split("\n", 2); onScreen(m -> play(m, url, y, words)); return 1; }
            case ONLINE: online(a != 0, str(x)); return 1;
            case LEAVE: onScreen(m -> m.moveTaskToBack(true)); return 1;
            case QUIT: over = true; onScreen(Main::finishAndRemoveTask); return main == null ? 0 : 1;
            case DRAWN: onScreen(Main::drawn); return 1;
            case SHA1: out[0] = java.security.MessageDigest.getInstance("SHA-1").digest(x); return 1;
            case INSTALL: return Update.install(x, a != 0, kept().getString("done", "")) ? 1 : 0;
            case INSTALLED: kept().edit().putString("done", str(x)).apply(); return 1;
            default: return 0;
        }
    }
    static ClipboardManager clipboard() { return (ClipboardManager) app.getSystemService(Context.CLIPBOARD_SERVICE); }
    private static ClipData.Item pasted() { ClipData c = clipboard().getPrimaryClip(); return c == null || c.getItemCount() == 0 ? null : c.getItemAt(0); }

    // ---------------------------------------------------------------- notifications

    static final String POST = "app.ebac.ebachat.post", MESSAGES = "messages", CONNECTION = "connection";
    private static final String GROUP = "app.ebac.ebachat.group";
    static NotificationManager notes() { return (NotificationManager) app.getSystemService(Context.NOTIFICATION_SERVICE); }
    /** Opens the app, on a post when there is one. */
    static PendingIntent opens(String post) {
        Intent i = new Intent(app, Main.class).addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP | Intent.FLAG_ACTIVITY_NEW_TASK);
        if (!post.isEmpty()) i.setAction("app.ebac.ebachat.OPEN/" + post).putExtra(POST, post); // an action of its own: two that differ in extras alone are one to the system
        return PendingIntent.getActivity(app, 0, i, PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);
    }
    /** One a post: another for the same one takes its place. `words`: the title, a line end, the text. */
    private static void notify(String post, String group, String words) {
        int k = words.indexOf('\n'); String title = words.substring(0, k), text = words.substring(k + 1);
        Bundle more = new Bundle();
        more.putString(GROUP, group);
        if (notes().getNotificationChannel(MESSAGES) == null) channel(MESSAGES, "EBAChat", NotificationManager.IMPORTANCE_HIGH); // before the first time the chat was open
        notes().notify(post, 1, new Notification.Builder(app, MESSAGES).setSmallIcon(R.drawable.ic_stat_ebac).setContentTitle(title).setContentText(text)
            .setStyle(new Notification.BigTextStyle().bigText(text)).setCategory(Notification.CATEGORY_MESSAGE).setShowWhen(true).setAutoCancel(true)
            .setContentIntent(opens(post)).addExtras(more).build());
    }
    private static void channel(String id, String name, int how) { NotificationChannel c = new NotificationChannel(id, name, how); c.setShowBadge(how > NotificationManager.IMPORTANCE_MIN); notes().createNotificationChannel(c); }
    /** What the notifications are in that an earlier run left out: the system keeps them. */
    static void groups() {
        StringBuilder s = new StringBuilder();
        for (StatusBarNotification n : notes().getActiveNotifications()) { String g = n.getNotification().extras.getString(GROUP); if (g != null) s.append(g).append('\n'); }
        if (s.length() > 0) event(PHONE, GROUPS, 0, 0, 0, bytes(s.toString()));
    }
    /** A chat is open: the app stays connected when it is out of sight. The words: both channels' names, the notice's title and text. */
    static boolean over; // the program has ended by itself
    /** What the quiet notice says while somebody is signed in, kept for a start without a screen; null: nobody is. */
    static String online() { return kept().getString("online", null); }
    private static android.content.SharedPreferences kept() { return app.getSharedPreferences("phone", 0); }
    private static void online(boolean on, String words) {
        kept().edit().putString("online", on ? words : null).apply();
        if (!on) { app.stopService(new Intent(app, Online.class)); return; }
        String[] w = words.split("\n", 4);
        channel(MESSAGES, w[0], NotificationManager.IMPORTANCE_HIGH);
        channel(CONNECTION, w[1], NotificationManager.IMPORTANCE_MIN);
        onScreen(m -> {
            if (Build.VERSION.SDK_INT >= 33 && m.checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED) m.requestPermissions(new String[] {Manifest.permission.POST_NOTIFICATIONS}, 1);
            try { m.startForegroundService(new Intent(m, Online.class)); } catch (IllegalStateException e) { /* it is behind others by now: the next time it is opened */ }
        });
    }

    /** What to say once the version now being installed is there, to whoever asked for it; null: nobody did. */
    static void updated(String words) { kept().edit().putString("updated", words).commit(); } // at once: this process is about to end
    /** The new version has taken over, and the app was closed for it: a tap brings it back. */
    static void tellUpdated() {
        String w = kept().getString("updated", null);
        updated(null);
        if (w != null) notify("", "", w);
    }

    // ---------------------------------------------------------------- files

    static String mime(String name) {
        String t = MimeTypeMap.getSingleton().getMimeTypeFromExtension(name.substring(name.lastIndexOf('.') + 1).toLowerCase(java.util.Locale.ROOT));
        return t == null ? "application/octet-stream" : t;
    }
    /** An address or a file of ours in the app that takes it. */
    private static long open(String what) {
        boolean file = what.startsWith("/");
        Uri u = file ? Files.uri(new File(what)) : Uri.parse(what);
        Intent i = new Intent(Intent.ACTION_VIEW).addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
        if (file) i.setDataAndType(u, mime(what)); else i.setData(u);
        Intent go = file ? Intent.createChooser(i, null).addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION) : i;
        onScreen(m -> { try { m.startActivity(go); } catch (ActivityNotFoundException e) { Toast.makeText(m, what, Toast.LENGTH_LONG).show(); } });
        return 1;
    }
    private static void copy(InputStream in, OutputStream out) throws IOException {
        if (in == null || out == null) throw new IOException("nothing there");
        byte[] b = new byte[65536];
        for (int n; (n = in.read(b)) > 0; ) out.write(b, 0, n);
    }
    /**
     * Moves a downloaded file to where every app finds it, the phone's Downloads, and says so. Before Android 10 that would take a
     * permission: it goes to the app's own folder on the shared storage.
     */
    private static boolean saved(File f, String words) {
        try {
            if (Build.VERSION.SDK_INT >= 29) {
                ContentResolver r = app.getContentResolver(); ContentValues v = new ContentValues();
                v.put(MediaStore.MediaColumns.DISPLAY_NAME, f.getName());
                v.put(MediaStore.MediaColumns.MIME_TYPE, mime(f.getName()));
                v.put(MediaStore.MediaColumns.RELATIVE_PATH, Environment.DIRECTORY_DOWNLOADS);
                v.put(MediaStore.MediaColumns.IS_PENDING, 1);
                Uri u = r.insert(MediaStore.Downloads.EXTERNAL_CONTENT_URI, v);
                if (u == null) return false;
                try (InputStream in = new FileInputStream(f); OutputStream out = r.openOutputStream(u)) { copy(in, out); } catch (IOException e) { r.delete(u, null, null); return false; }
                v.clear();
                v.put(MediaStore.MediaColumns.IS_PENDING, 0);
                r.update(u, v, null, null);
            } else {
                File dir = app.getExternalFilesDir(Environment.DIRECTORY_DOWNLOADS);
                if (dir == null) return false;
                try (InputStream in = new FileInputStream(f); OutputStream out = new FileOutputStream(new File(dir, f.getName()))) { copy(in, out); }
            }
        } catch (IOException | RuntimeException e) { return false; }
        if (!f.delete()) f.deleteOnExit();
        Main.ui.post(() -> Toast.makeText(app, words, Toast.LENGTH_SHORT).show());
        return true;
    }
    private static final int PICKS = 1000;
    private static final List<Long> waiting = new ArrayList<>();
    private static void pick(Main m, long id, boolean many) {
        waiting.add(id);
        try {
            m.startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*").putExtra(Intent.EXTRA_ALLOW_MULTIPLE, many), PICKS + waiting.size() - 1);
        } catch (ActivityNotFoundException e) { event(HTTP, id, 200, 0, 0, null); }
    }
    /** The documents chosen, copied to where the program can read them; an answer without any: none were. */
    static void picked(int request, Intent data) {
        if (request < PICKS || request - PICKS >= waiting.size()) return;
        final long id = waiting.get(request - PICKS);
        final List<Uri> all = new ArrayList<>();
        ClipData c = data == null ? null : data.getClipData();
        for (int i = 0; c != null && i < c.getItemCount(); i++) all.add(c.getItemAt(i).getUri());
        if (all.isEmpty() && data != null && data.getData() != null) all.add(data.getData());
        new Thread(() -> {
            StringBuilder s = new StringBuilder();
            for (Uri u : all) { String p = copied(u, null); if (p != null) s.append(p).append('\n'); }
            byte[] b = bytes(s.toString());
            event(HTTP, id, 200, 0, b.length, b);
        }).start();
    }
    private static int copies;
    /** Somebody else's document as a file under its own name, in a folder of its own; null when it can't be read. */
    static String copied(Uri u, String type) {
        String name = null;
        try (Cursor c = app.getContentResolver().query(u, new String[] {OpenableColumns.DISPLAY_NAME}, null, null, null)) { if (c != null && c.moveToFirst()) name = c.getString(0); } catch (RuntimeException e) { /* it has none */ }
        if (name == null || name.isEmpty()) name = u.getLastPathSegment() == null ? "file" : u.getLastPathSegment();
        name = name.replaceAll("[/\\\\\\p{Cntrl}]", "_");
        if (name.equals(".") || name.equals("..")) name = "file";
        if (name.indexOf('.') < 0) { // a picture out of the clipboard or the keyboard
            if (type == null) type = app.getContentResolver().getType(u);
            String e = type == null ? null : MimeTypeMap.getSingleton().getExtensionFromMimeType(type);
            if (e != null) name += "." + e;
        }
        File dir;
        synchronized (Host.class) { dir = new File(app.getCacheDir(), "picked/" + System.currentTimeMillis() + "-" + copies++); }
        File f = new File(dir, name);
        if (!dir.mkdirs()) return null;
        try (InputStream in = app.getContentResolver().openInputStream(u); OutputStream out = new FileOutputStream(f)) { copy(in, out); return f.getPath(); } catch (IOException | RuntimeException e) { f.delete(); return null; }
    }

    // ---------------------------------------------------------------- videos and sound

    /** Over the whole screen, a part of the file at a time; Back closes it. */
    /** `words`: what to say when it can't be played, and the file's name. */
    private static void play(Main m, String url, byte[] headers, String[] words) {
        final Dialog d = new Dialog(m, android.R.style.Theme_Material_NoActionBar_Fullscreen);
        FrameLayout all = new FrameLayout(m);
        all.setBackgroundColor(Color.BLACK);
        final VideoView v = new VideoView(m);
        all.addView(v, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT, Gravity.CENTER));
        // A sound has nothing to look at but its name.
        final TextView name = new TextView(m);
        name.setText(words[1]); name.setTextColor(Color.WHITE); name.setTextSize(20); name.setGravity(Gravity.CENTER);
        final MediaController c = new MediaController(d.getContext()) {
            // Over a dialog the controls would keep Back to themselves.
            @Override public boolean dispatchKeyEvent(android.view.KeyEvent e) { if (e.getKeyCode() == android.view.KeyEvent.KEYCODE_BACK) { if (e.getAction() == android.view.KeyEvent.ACTION_UP) d.dismiss(); return true; } return super.dispatchKeyEvent(e); }
        };
        c.setAnchorView(all);
        v.setMediaController(c);
        v.setVideoURI(Uri.parse(url), Pics.headers(headers));
        v.setOnPreparedListener(p -> { boolean sound = p.getVideoWidth() == 0; if (sound) all.addView(name); v.start(); c.show(sound ? 0 : 3000); });
        v.setOnCompletionListener(p -> c.show(0)); // the view hides them at the end
        v.setOnErrorListener((p, what, extra) -> { Toast.makeText(m, words[0], Toast.LENGTH_LONG).show(); d.dismiss(); return true; });
        all.setOnClickListener(x -> c.show());
        d.setContentView(all);
        d.setOnDismissListener(x -> { c.hide(); v.stopPlayback(); });
        d.getWindow().addFlags(android.view.WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        d.show();
    }
}
