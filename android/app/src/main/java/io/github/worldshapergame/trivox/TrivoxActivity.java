package io.github.worldshapergame.trivox;

import android.app.Activity;
import android.database.Cursor;
import android.net.Uri;
import android.provider.OpenableColumns;

import org.libsdl.app.SDLActivity;

// SDL is linked statically into libmain.so, so that is the only native library to load.
public class TrivoxActivity extends SDLActivity {
    @Override
    protected String[] getLibraries() {
        return new String[] { "main" };
    }

    // The name a picked file had where it was (palace.lua): a content:// address does not say it. Null when the
    // place it came from does not tell. (Called from the game's code.)
    public static String displayName(Activity activity, String uri) {
        Cursor c = null;
        try {
            c = activity.getContentResolver().query(Uri.parse(uri), new String[] { OpenableColumns.DISPLAY_NAME },
                                                    null, null, null);
            if (c != null && c.moveToFirst() && !c.isNull(0)) return c.getString(0);
        } catch (Exception e) {
            // (no name, then)
        } finally {
            if (c != null) c.close();
        }
        return null;
    }
}
