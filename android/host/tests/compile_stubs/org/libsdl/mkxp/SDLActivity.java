package org.libsdl.mkxp;

import android.app.Activity;
import android.content.Context;
import android.os.Bundle;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.ViewGroup;

/** Compile-only stub of SDL2's dedicated Android backend Activity. */
public class SDLActivity extends Activity {
    protected static boolean mBrokenLibraries;
    protected static ViewGroup mLayout;
    protected static SDLSurface mSurface;
    protected static Thread mSDLThread;

    protected String[] getLibraries() { return new String[] {"SDL2_mkxp", "main"}; }
    protected String[] getArguments() { return new String[0]; }
    protected SDLSurface createSDLSurface(Context context) { return new SDLSurface(context); }
    protected String getMainSharedObject() { return ""; }
    protected String getMainFunction() { return "SDL_main"; }
    protected void onLibraryLoadFailed(String errorMessage) {}
    protected void onCreate(Bundle savedInstanceState) {}
    protected void onResume() {}
    protected void onPause() {}
    protected void onDestroy() {}
    protected void onNewIntent(android.content.Intent intent) {}
    public void onWindowFocusChanged(boolean hasFocus) {}
    public void onBackPressed() {}
    public static boolean nativeGetHintBoolean(String name, boolean defaultValue) { return false; }
    public boolean dispatchKeyEvent(KeyEvent event) { return false; }
    public boolean dispatchGenericMotionEvent(MotionEvent event) { return false; }
    public void finish() {}
}
