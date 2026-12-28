package com.core.input;
import android.app.Activity;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.ViewGroup;
import com.core.engine.EngineThemeColors;
public final class InputRemapController {
    public static final Companion Companion = new Companion();
    public static final class Companion {
        public InputRemapController install(Activity activity, ViewGroup container, String gameId,
                EngineThemeColors.Palette theme, InputSink sink, boolean engineDefaultsEnabled) {
            return new InputRemapController();
        }
    }
    public boolean dispatchKeyEvent(KeyEvent event) { return false; }
    public boolean dispatchGenericMotionEvent(MotionEvent event) { return false; }
    public boolean handleBack() { return false; }
    public void onResume() {}
    public void onPause() {}
    public void onDestroy() {}
}
