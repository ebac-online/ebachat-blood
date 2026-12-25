package app.ebac.ebachat.blood;

import android.app.PendingIntent;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageInstaller;
import android.os.Build;
import java.io.IOException;
import java.io.OutputStream;

/** A newer version of the app, put in place by the phone's own installer, which also checks that it is signed by the same key. */
public final class Update extends BroadcastReceiver {
    /**
     * `asked`: somebody pressed the button, and the phone may ask them back. Otherwise it is only done where nobody sees the
     * app and it takes no word: from Android 12 on, once the app may install (the first press of the button has asked for that).
     */
    static boolean install(byte[] apk, boolean asked, String done) throws IOException {
        Context c = Host.app; PackageInstaller all = c.getPackageManager().getPackageInstaller();
        if (!asked && (Main.seen || !(Build.VERSION.SDK_INT >= 31 && c.getPackageManager().canRequestPackageInstalls()))) return true; // it waits for the button
        for (PackageInstaller.SessionInfo s : all.getMySessions()) all.abandonSession(s.getSessionId()); // of an earlier try
        PackageInstaller.SessionParams p = new PackageInstaller.SessionParams(PackageInstaller.SessionParams.MODE_FULL_INSTALL);
        p.setAppPackageName(c.getPackageName());
        p.setSize(apk.length);
        if (Build.VERSION.SDK_INT >= 31) p.setRequireUserAction(PackageInstaller.SessionParams.USER_ACTION_NOT_REQUIRED);
        int id = all.createSession(p);
        try (PackageInstaller.Session s = all.openSession(id)) {
            try (OutputStream o = s.openWrite("ebachat", 0, apk.length)) { o.write(apk); s.fsync(o); }
            Host.updated(asked ? done : null);
            s.commit(PendingIntent.getBroadcast(c, id, new Intent(c, Update.class), PendingIntent.FLAG_UPDATE_CURRENT | (Build.VERSION.SDK_INT >= 31 ? PendingIntent.FLAG_MUTABLE : 0)).getIntentSender());
        }
        return true;
    }
    /** What the installer says. When all went well there is nobody here to hear it: the new version has taken over (Online.Again). */
    @SuppressWarnings("deprecation") // the new way is there from Android 13 on
    @Override public void onReceive(Context c, Intent i) {
        int how = i.getIntExtra(PackageInstaller.EXTRA_STATUS, PackageInstaller.STATUS_FAILURE);
        if (how == PackageInstaller.STATUS_PENDING_USER_ACTION) {
            Intent ask = i.getParcelableExtra(Intent.EXTRA_INTENT); Main m = Host.main;
            if (m != null && ask != null) m.startActivity(ask);
        } else if (how != PackageInstaller.STATUS_SUCCESS && Host.app != null) Host.event(Host.UPDATE, 0, how == PackageInstaller.STATUS_FAILURE_ABORTED ? 1 : 0, 0, 0, null); // aborted: they said no, for now
    }
}
