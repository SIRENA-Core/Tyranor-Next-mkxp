package com.core.engine;
import android.content.Intent;
public final class LaunchContract {
    public static final String PATH = "path";
    public static final String GAME_PATH = "gamePath";
    public static final String GAMES_TITLE = "games_title";
    public static final String GAME_COVER_URI = "gameCoverUri";
    public static final String LAUNCH_MODE = "launchMode";
    public static final String ROOT_URI = "rootUri";
    public static final String MKXP_LAUNCH_MODE = "internal.mkxp";
    public static final String MKXP_KERNEL_SHA256 = "mkxpKernelSha256";
    public static final String MKXP_RGSS_MODE = "mkxpRgssMode";
    public static final String MKXP_OVERLAY_ROOT = "mkxpOverlayRoot";
    public static final String MKXP_RUNTIME_ROOT = "mkxpRuntimeRoot";
    public static final String MKXP_RTP_ROOTS = "mkxpRtpRoots";
    public static final String MKXP_FONT_ROOTS = "mkxpFontRoots";
    public static final String MKXP_PRELOAD_SCRIPTS = "mkxpPreloadScripts";
    public static final String MKXP_RUBY_LOADPATHS = "mkxpRubyLoadpaths";
    public static final String MKXP_MANAGED_CONFIG = "mkxpManagedConfig";
    public static final LaunchContract INSTANCE = new LaunchContract();
    public static void forwardDiagnostics(Intent source, Intent destination) {}
    public void forwardPlaytimeSession(Intent source, Intent destination) {}
}
