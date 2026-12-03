package io.github.worldshapergame.trivox;

import org.libsdl.app.SDLActivity;

// SDL is linked statically into libmain.so, so that is the only native library to load.
public class TrivoxActivity extends SDLActivity {
    @Override
    protected String[] getLibraries() {
        return new String[] { "main" };
    }
}
