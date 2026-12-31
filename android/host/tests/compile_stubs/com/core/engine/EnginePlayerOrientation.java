package com.core.engine;
import android.app.Activity;
import android.os.Bundle;
import java.util.function.IntConsumer;
public final class EnginePlayerOrientation {
    public static int lockOnCreate(Activity activity, Bundle saved) { return 0; }
    public static int followSensorOnCreate(Activity activity) { return 0; }
    public static void applyLocked(Activity activity) {}
    public static void saveState(Activity activity, Bundle outState) {}
    public static void applyWithSuper(Activity activity, IntConsumer superSetter) {}
}
