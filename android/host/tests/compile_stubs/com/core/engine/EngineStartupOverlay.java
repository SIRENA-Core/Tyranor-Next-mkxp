package com.core.engine;
import android.app.Activity;
import android.view.ViewGroup;
public final class EngineStartupOverlay {
    public EngineStartupOverlay(Activity activity) {}
    public void attachTo(ViewGroup parent) {}
    public void reveal() {}
    public void fail(CharSequence message) {}
    public void fail(CharSequence message, EngineHostDiagnostic diagnostic) {}
    public void dispose() {}
    public boolean isLoading() { return false; }
}
