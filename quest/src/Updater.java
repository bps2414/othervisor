// SPDX-License-Identifier: GPL-3.0-or-later
package dev.othervisor.quest;

import android.app.PendingIntent;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.pm.PackageInstaller;
import android.util.Log;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;

/**
 * Gets the app from the PS5 and hands it to Android, which asks the person and only accepts one signed with
 * the same key. The only Java of the app: Android answers to a receiver, which cannot be written in C++.
 */
final class Updater extends BroadcastReceiver {
    // The same as Java::Update in android.hpp.
    static final int IDLE = 0, GETTING = 1, CONFIRM = 2, FAILED = 3;
    private static final String ANSWER = "dev.othervisor.quest.INSTALL";
    private static final int LARGEST = 64 << 20;
    static volatile int state = IDLE;
    private static Updater receiver;

    static void start(Context activity, String address) {
        if (state == GETTING)
            return;
        state = GETTING;
        Context context = activity.getApplicationContext();
        if (receiver == null) {
            receiver = new Updater();
            context.registerReceiver(receiver, new IntentFilter(ANSWER));
        }
        new Thread() {
            @Override
            public void run() {
                try {
                    install(context, address);
                } catch (Exception error) {
                    Log.e("othervisor", "update", error);
                    state = FAILED;
                }
            }
        }.start();
    }

    private static void install(Context context, String address) throws Exception {
        PackageInstaller installer = context.getPackageManager().getPackageInstaller();
        for (PackageInstaller.SessionInfo old : installer.getMySessions())
            installer.abandonSession(old.getSessionId());
        PackageInstaller.SessionParams wanted =
                new PackageInstaller.SessionParams(PackageInstaller.SessionParams.MODE_FULL_INSTALL);
        wanted.setAppPackageName(context.getPackageName());
        HttpURLConnection http = (HttpURLConnection) new URL(address).openConnection();
        http.setConnectTimeout(5000);
        http.setReadTimeout(10000);
        int size = http.getContentLength();
        if (http.getResponseCode() != 200 || size <= 0 || size > LARGEST)
            throw new Exception("answer " + http.getResponseCode() + ", " + size + " bytes");
        int id = installer.createSession(wanted);
        try (PackageInstaller.Session session = installer.openSession(id)) {
            try (InputStream in = http.getInputStream(); OutputStream out = session.openWrite("app", 0, size)) {
                byte[] data = new byte[65536];
                int total = 0;
                for (int got; (got = in.read(data)) > 0; total += got)
                    out.write(data, 0, got);
                if (total != size)
                    throw new Exception(total + " of " + size + " bytes");
                session.fsync(out);
            }
            int mutable = android.os.Build.VERSION.SDK_INT >= 31 ? PendingIntent.FLAG_MUTABLE : 0;
            Intent answer = new Intent(ANSWER).setPackage(context.getPackageName());
            session.commit(PendingIntent.getBroadcast(context, id, answer,
                    PendingIntent.FLAG_UPDATE_CURRENT | mutable).getIntentSender());
        } finally {
            http.disconnect();
        }
    }

    @Override
    public void onReceive(Context context, Intent answer) {
        int status = answer.getIntExtra(PackageInstaller.EXTRA_STATUS, PackageInstaller.STATUS_FAILURE);
        Log.i("othervisor", "update: status " + status + " " + answer.getStringExtra(PackageInstaller.EXTRA_STATUS_MESSAGE));
        if (status == PackageInstaller.STATUS_PENDING_USER_ACTION) {
            Intent confirm = answer.getParcelableExtra(Intent.EXTRA_INTENT);
            state = CONFIRM;
            try {
                context.startActivity(confirm.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
            } catch (RuntimeException error) {
                Log.e("othervisor", "update", error);
                state = FAILED;
            }
        } else {
            state = status == PackageInstaller.STATUS_SUCCESS || status == PackageInstaller.STATUS_FAILURE_ABORTED
                    ? IDLE : FAILED;
        }
    }
}
