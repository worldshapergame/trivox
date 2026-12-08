package io.github.worldshapergame.trivox;

import android.app.Activity;
import android.app.PendingIntent;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageInfo;
import android.content.pm.PackageInstaller;
import android.content.pm.PackageManager;
import android.os.Build;
import android.util.Log;
import java.io.File;
import java.io.FileInputStream;
import java.io.InputStream;
import java.io.OutputStream;

// Installs an update the game downloaded from a GitHub release (src/update/updater.h) through Android's package
// installer. Android asks the player to confirm (on Android 12 and later, not when this app installed the version
// before), then replaces the app, which ends the game. Its answer comes to UpdateReceiver.
//
// Only in the test builds, the ones downloaded from GitHub (build.gradle adds src/selfupdate to them). The Play
// Store build has none of it: Google Play updates it, and Play's rules forbid any other way.
public final class Updater {
    static final String TAG = "Trivox";
    static final String EXTRA_RESULT = "io.github.worldshapergame.trivox.UPDATE_RESULT";

    private Updater() {}

    // Called by the game, from its updater's thread. Returns null once Android's installer has the APK, or why it
    // could not be given to it.
    public static String install(Activity activity, String apkPath, String resultPath) {
        Context ctx = activity.getApplicationContext();
        PackageManager pm = ctx.getPackageManager();
        File apk = new File(apkPath);
        try {
            // only this app, and only a newer version of it
            PackageInfo next = pm.getPackageArchiveInfo(apkPath, 0);
            PackageInfo mine = pm.getPackageInfo(ctx.getPackageName(), 0);
            if (next == null) return "the download is not an app";
            if (!ctx.getPackageName().equals(next.packageName)) return "the download is another app (" + next.packageName + ")";
            if (versionCode(next) <= versionCode(mine)) return "the download is not newer than this version";

            PackageInstaller installer = pm.getPackageInstaller();
            PackageInstaller.SessionParams params =
                new PackageInstaller.SessionParams(PackageInstaller.SessionParams.MODE_FULL_INSTALL);
            params.setAppPackageName(ctx.getPackageName());
            params.setSize(apk.length());
            if (Build.VERSION.SDK_INT >= 31) {
                // (Android still asks when it must: the first time, or when the player turned this off)
                params.setRequireUserAction(PackageInstaller.SessionParams.USER_ACTION_NOT_REQUIRED);
            }
            int id = installer.createSession(params);
            boolean committed = false;
            PackageInstaller.Session session = null;
            try {
                session = installer.openSession(id);
                InputStream in = new FileInputStream(apk);
                try {
                    OutputStream out = session.openWrite("trivox.apk", 0, apk.length());
                    try {
                        byte[] buf = new byte[1 << 16];
                        int n;
                        while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
                        session.fsync(out);
                    } finally {
                        out.close();
                    }
                } finally {
                    in.close();
                }
                Intent answer = new Intent(ctx, UpdateReceiver.class).putExtra(EXTRA_RESULT, resultPath);
                int flags = PendingIntent.FLAG_UPDATE_CURRENT;
                if (Build.VERSION.SDK_INT >= 31) flags |= PendingIntent.FLAG_MUTABLE;  // (the installer adds its answer)
                PendingIntent pi = PendingIntent.getBroadcast(ctx, id, answer, flags);
                session.commit(pi.getIntentSender());
                committed = true;
            } finally {
                if (session != null) session.close();
                if (!committed) installer.abandonSession(id);
            }
            return null;
        } catch (Exception e) {
            Log.e(TAG, "update: could not hand the APK to the installer", e);
            String m = e.getMessage();
            return m != null ? m : e.toString();
        }
    }

    @SuppressWarnings("deprecation")
    static long versionCode(PackageInfo p) {
        return Build.VERSION.SDK_INT >= 28 ? p.getLongVersionCode() : p.versionCode;
    }
}
