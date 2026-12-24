package app.ebac.ebachat.blood;

import android.app.Notification;
import android.app.Service;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.os.Build;
import android.os.IBinder;

/** While it runs, with a quiet notice the system asks for, the app goes on out of sight and without its screen: else Android stops it within seconds. */
public final class Online extends Service {
    @Override public int onStartCommand(Intent i, int flags, int id) {
        Host.app = getApplicationContext();
        String words = Host.online();
        String[] w = words == null ? new String[] {"", "", "EBAChat", ""} : words.split("\n", 4);
        Notification n = new Notification.Builder(this, Host.CONNECTION).setSmallIcon(R.drawable.ic_stat_ebac).setContentTitle(w[2]).setContentText(w[3])
            .setOngoing(true).setShowWhen(false).setContentIntent(Host.opens("")).build();
        // Started anew by the system it may be refused: then the messages come when the app is opened.
        try { if (Build.VERSION.SDK_INT >= 34) startForeground(2, n, ServiceInfo.FOREGROUND_SERVICE_TYPE_REMOTE_MESSAGING); else startForeground(2, n); }
        catch (IllegalStateException e) { stopSelf(); return START_NOT_STICKY; }
        if (words == null) { stopSelf(); return START_NOT_STICKY; }
        Main.begin();
        return START_STICKY;
    }
    @Override public IBinder onBind(Intent i) { return null; }

    /** The phone was switched on, or the app replaced by a newer one: the messages go on coming. */
    public static final class Again extends BroadcastReceiver {
        @Override public void onReceive(Context c, Intent i) {
            Host.app = c.getApplicationContext();
            if (Intent.ACTION_MY_PACKAGE_REPLACED.equals(i.getAction())) Host.tellUpdated();
            if (Host.online() != null) try { c.startForegroundService(new Intent(c, Online.class)); } catch (IllegalStateException e) { /* not now, says the system */ }
        }
    }
}
