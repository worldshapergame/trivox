package io.github.worldshapergame.trivox;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageInstaller;
import android.os.Build;
import android.util.Log;
import java.io.FileOutputStream;
import java.nio.charset.StandardCharsets;

// Android's installer answers here (Updater.java). When it needs the player's confirmation, its confirmation screen
// is shown. When it did not install the update, the reason goes to the result file the game reads (its status code,
// then a line in words); when it did, Android has already ended the game to replace it.
public final class UpdateReceiver extends BroadcastReceiver {
    @Override
    public void onReceive(Context ctx, Intent intent) {
        int status = intent.getIntExtra(PackageInstaller.EXTRA_STATUS, PackageInstaller.STATUS_FAILURE);
        String resultPath = intent.getStringExtra(Updater.EXTRA_RESULT);
        if (status == PackageInstaller.STATUS_PENDING_USER_ACTION) {
            Intent confirm = confirmation(intent);
            if (confirm != null) {
                confirm.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
                try {
                    ctx.startActivity(confirm);
                    return;
                } catch (Exception e) {
                    Log.e(Updater.TAG, "update: could not show Android's confirmation", e);
                }
            }
            write(resultPath, PackageInstaller.STATUS_FAILURE, "Android's confirmation could not be shown");
            return;
        }
        if (status == PackageInstaller.STATUS_SUCCESS) return;
        String msg = intent.getStringExtra(PackageInstaller.EXTRA_STATUS_MESSAGE);
        Log.w(Updater.TAG, "update: not installed (" + status + "): " + msg);
        write(resultPath, status, describe(status, msg));
    }

    @SuppressWarnings("deprecation")
    private static Intent confirmation(Intent intent) {
        if (Build.VERSION.SDK_INT >= 33) return intent.getParcelableExtra(Intent.EXTRA_INTENT, Intent.class);
        return intent.getParcelableExtra(Intent.EXTRA_INTENT);
    }

    private static String describe(int status, String msg) {
        switch (status) {
            case PackageInstaller.STATUS_FAILURE_ABORTED: return "it was cancelled";
            case PackageInstaller.STATUS_FAILURE_BLOCKED: return "Android blocked it";
            case PackageInstaller.STATUS_FAILURE_CONFLICT:
                return "it is signed with another key than this copy, so Android won't put it over this one";
            case PackageInstaller.STATUS_FAILURE_INCOMPATIBLE: return "it does not suit this device";
            case PackageInstaller.STATUS_FAILURE_INVALID: return "the download is not a valid app";
            case PackageInstaller.STATUS_FAILURE_STORAGE: return "there is not enough storage";
            default: return msg != null && !msg.isEmpty() ? msg : "Android's installer failed";
        }
    }

    private static void write(String path, int status, String why) {
        if (path == null) return;
        try {
            FileOutputStream out = new FileOutputStream(path);
            try {
                out.write((status + "\n" + why.replace('\n', ' ') + "\n").getBytes(StandardCharsets.UTF_8));
            } finally {
                out.close();
            }
        } catch (Exception e) {
            Log.e(Updater.TAG, "update: could not write " + path, e);
        }
    }
}
