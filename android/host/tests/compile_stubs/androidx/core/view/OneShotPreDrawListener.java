package androidx.core.view;
import android.view.View;
public final class OneShotPreDrawListener {
    public static OneShotPreDrawListener add(View view, Runnable runnable) { return new OneShotPreDrawListener(); }
    public void removeListener() {}
}
