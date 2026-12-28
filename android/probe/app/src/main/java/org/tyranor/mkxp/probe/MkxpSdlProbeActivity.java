package org.tyranor.mkxp.probe;

import android.content.Intent;

import org.libsdl.mkxp.SDLActivity;

/**
 * Minimal Activity for the mkxp-z SDL2 backend probe.
 *
 * The SDL backend Java classes live in org.libsdl.mkxp and load
 * libSDL2_mkxp.so, never libSDL2.so (ONS) or libSDL2x.so (xsystem).
 * No SDL entry point is started from Java except SDLActivity's single
 * SDLMain thread.
 */
public class MkxpSdlProbeActivity extends SDLActivity {
    @Override
    protected String[] getLibraries() {
        Intent intent = getIntent();
        String libDir = intent != null ? intent.getStringExtra("mkxp.probe.libdir") : null;
        if (libDir != null && !libDir.isEmpty()) {
            // Optional absolute-path loading test for a runtime-pack style
            // directory outside ApplicationInfo.nativeLibraryDir. SDL2_mkxp
            // must be loaded before the main library so DT_NEEDED resolves to it.
            return new String[] {
                libDir + "/libSDL2_mkxp.so",
                libDir + "/libsdl2_probe.so"
            };
        }
        return new String[] { "SDL2_mkxp", "sdl2_probe" };
    }

    @Override
    protected String[] getArguments() {
        Intent intent = getIntent();
        String driver = intent != null ? intent.getStringExtra("mkxp.probe.audio_driver") : null;
        if (driver != null && !driver.isEmpty()) {
            return new String[] { "--audio-driver=" + driver };
        }
        return super.getArguments();
    }
}
