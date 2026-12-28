package com.core.engine;
import android.app.Activity;
import android.content.Intent;
import com.core.diagnostics.DiagnosticTermination;
public enum EngineHostDiagnostic {
    ENGINE_STARTUP_FAILED,
    ENGINE_MKXP_LAUNCH_INVALID,
    ENGINE_MKXP_LIBRARY_UNAVAILABLE,
    ENGINE_MKXP_NATIVE_INIT_FAILED,
    ENGINE_MKXP_RUBY_INIT_FAILED,
    ENGINE_MKXP_SCRIPT_LOAD_FAILED,
    ENGINE_MKXP_SCRIPT_RUNTIME_FAILED,
    ENGINE_MKXP_NATIVE_RUNTIME_FAILED,
    ENGINE_MKXP_FIRST_FRAME_TIMEOUT;
    public void record(Activity activity) {}
    public static void bind(Activity activity) {}
    public static void recordTermination(Activity activity, DiagnosticTermination termination) {}
    public static void recordAdmission(Intent intent, boolean rejected) {}
}
