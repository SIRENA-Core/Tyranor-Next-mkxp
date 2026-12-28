package com.core.mkxp;

import android.content.Context;
import android.content.Intent;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.util.Log;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowManager;
import android.widget.FrameLayout;
import android.widget.Toast;

import androidx.core.view.WindowCompat;
import androidx.core.view.WindowInsetsCompat;
import androidx.core.view.WindowInsetsControllerCompat;

import com.core.diagnostics.DiagnosticTermination;
import com.core.engine.EngineHostDiagnostic;
import com.core.engine.EnginePlayerOrientation;
import com.core.engine.EngineSessionRegistry;
import com.core.engine.EngineStartupOverlay;
import com.core.engine.EngineThemeColors;
import com.core.engine.EngineUiText;
import com.core.engine.LaunchContract;
import com.core.engine.R;
import com.core.engine.SdlMessageBox;
import com.core.input.InputRemapController;
import com.core.nativeplugin.NativeRuntimePack;

import org.libsdl.mkxp.SDLActivity;
import org.libsdl.mkxp.SDLSurface;

import java.io.File;
import java.util.UUID;

/**
 * mkxp-z built-in engine host (package com.core.mkxp, process :mkxp).
 *
 * The Activity extends the dedicated org.libsdl.mkxp.SDLActivity. That class
 * owns the single SDLSurface, the SDL2 Android backend JNI lifecycle and the
 * one SDLMain thread which calls SDL_main from libmkxp-z.so. MkxpActivity
 * only prepares the managed native session, attaches the startup overlay /
 * input remap / message box UI, and mirrors Surface generations for callback
 * filtering. It never creates a second engine thread or calls SDL_main itself.
 *
 * Startup overlay protocol:
 *  - overlay attaches above the SDLSurface from onCreate;
 *  - native signals first frame only after a successful SDL_GL_SwapWindow
 *    (initial clear excluded; black frame valid) and only once accepted by
 *    the session gate;
 *  - 120 s timeout accumulates only while RUNNING/PAUSED + resumed + focused
 *    + no modal dialog, and timedOut is consumed on resume/focus/modalEnd/
 *    ticker;
 *  - pause/resume and surface recreation never re-show or re-reveal overlay;
 *  - dispose()/destroy() on destroy; late callbacks are filtered by session id
 *    and generation. Native SessionGate is the single acceptance authority;
 *    MkxpSessionGate accepts historical activated generations so a native-
 *    accepted callback cannot be lost if the surface changes before the main
 *    thread handles the posted callback, while rejecting future generations.
 */
public final class MkxpActivity extends SDLActivity {
    private static final String TAG = "MkxpHost";
    private static final long BACK_EXIT_WINDOW_MS = 2_000L;
    private static final long TIMEOUT_TICK_MS = 250L;

    private final Handler mainHandler = new Handler(Looper.getMainLooper());
    private final MkxpSessionGate gate = new MkxpSessionGate();
    private String sessionId;

    private FrameLayout inputLayer;
    private EngineStartupOverlay loadingOverlay;
    private volatile MkxpMessageBox messageBox;
    private MkxpInputSink inputSink;
    private InputRemapController remap;

    private volatile boolean destroyed;
    private volatile boolean startupFailed;
    private boolean resumed;
    private boolean diagnosticRecorded;
    private boolean engineCreated;
    private boolean engineStarted;
    private boolean nativeLibrariesLoaded;
    private boolean libraryUnavailable;
    private final MkxpSurfaceState surfaceState = new MkxpSurfaceState();
    private final MkxpShutdownState shutdownState = new MkxpShutdownState();
    private Surface surface;
    private ViewGroup hostLayout;
    private String sdlLibraryPath;
    private String mainLibraryPath;
    private Runnable startupFailureListener;
    private long lastBackMs;
    private boolean tickerScheduled;
    private volatile boolean userRequestedExit;
    private boolean normalExit;
    private volatile boolean nativeErrorPending;
    private volatile boolean nativeExitPending;

    private final Runnable timeoutTick = new Runnable() {
        @Override public void run() {
            tickerScheduled = false;
            if (destroyed || startupFailed || !engineStarted) return;
            if (!gate.isAwaitingFirstFrame()) return;
            if (gate.onClock(nowNanos()) || gate.isTimedOut()) {
                consumeStartupTimeout();
                return;
            }
            scheduleTicker();
        }
    };

    private final NativeMkxp.Callback nativeCallback = new NativeMkxp.Callback() {
        @Override public void onFirstFrame(final String sid, final long generation) {
            mainHandler.post(() -> handleFirstFrame(sid, generation));
        }

        @Override public void onError(final String sid, final long generation,
                                      final int errorCode, final String stage) {
            shutdownState.onNativeError(errorCode);
            nativeErrorPending = true;
            mainHandler.post(() -> handleError(sid, generation, errorCode, stage));
        }

        @Override public void onExit(final String sid, final long generation,
                                     final int exitReason, final int exitCode) {
            shutdownState.onNativeExit(exitReason, exitCode);
            nativeExitPending = true;
            mainHandler.post(() -> handleExit(sid, generation, exitReason, exitCode));
        }

        @Override public int onMessageBox(String sid, String title, String message, int flags) {
            return handleMessageBoxBlocking(sid, title, message, flags);
        }
    };

    /**
     * SDLSurface subclass owned by SDLActivity. Surface callbacks always
     * delegate to super so the SDL handshake completes even while the host is
     * finishing/destroyed; only host native attach/detach/pause/start work is
     * skipped in that state. surfaceChanged updates the generation and
     * attaches the new generation before super.surfaceChanged() lets
     * SDLActivity start the SDLMain thread.
     */
    private static final class MkxpSDLSurface extends SDLSurface {
        private final MkxpActivity activity;

        MkxpSDLSurface(Context context, MkxpActivity activity) {
            super(context);
            this.activity = activity;
        }

        @Override public void surfaceCreated(SurfaceHolder holder) {
            super.surfaceCreated(holder);
            if (!activity.shouldSkipHostSurfaceLifecycle()) {
                activity.onSdlSurfaceCreated(holder);
            }
        }

        @Override public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {
            if (!activity.shouldSkipHostSurfaceLifecycle()) {
                activity.onSdlSurfaceChanged(holder, width, height);
            }
            super.surfaceChanged(holder, format, width, height);
        }

        @Override public void surfaceDestroyed(SurfaceHolder holder) {
            if (!activity.shouldSkipHostSurfaceLifecycle()) {
                activity.onSdlSurfaceDestroyed(holder);
            }
            super.surfaceDestroyed(holder);
        }
    }

    @Override protected String[] getLibraries() {
        if (sdlLibraryPath != null && mainLibraryPath != null) {
            return new String[] {sdlLibraryPath, mainLibraryPath};
        }
        sdlLibraryPath = resolveLibrary(MkxpLaunchExtras.SDL_LIBRARY_NAME);
        mainLibraryPath = resolveLibrary(MkxpLaunchExtras.LIBRARY_NAME);
        if (sdlLibraryPath == null || mainLibraryPath == null) {
            libraryUnavailable = true;
            throw new UnsatisfiedLinkError("mkxp runtime libraries unavailable");
        }
        // Order matters: libSDL2_mkxp.so must be loaded before libmkxp-z.so
        // so its SONAME satisfies the main library's DT_NEEDED.
        return new String[] {sdlLibraryPath, mainLibraryPath};
    }

    private String resolveLibrary(String name) {
        String path = null;
        try {
            path = NativeRuntimePack.libraryPath(this, MkxpLaunchExtras.RUNTIME_PACK_ID, name);
        } catch (RuntimeException failure) {
            Log.w(TAG, "runtime pack lookup failed for " + name);
        }
        if (path != null && !path.isEmpty()) {
            File file = new File(path);
            if (file.isAbsolute() && file.isFile()) return file.getAbsolutePath();
        }
        File fallback = new File(getApplicationInfo().nativeLibraryDir, name);
        return fallback.isFile() ? fallback.getAbsolutePath() : null;
    }

    @Override protected String[] getArguments() {
        // Host mode marker: if nativeCreate failed, SDL_main must not fall back
        // to the legacy desktop/M0 configuration reader.
        return new String[] {"--mkxp-host"};
    }

    @Override protected SDLSurface createSDLSurface(Context context) {
        return new MkxpSDLSurface(context, this);
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        EngineHostDiagnostic.bind(this);
        EnginePlayerOrientation.lockOnCreate(this, savedInstanceState);
        sessionId = UUID.randomUUID().toString();
        gate.begin(sessionId);
        super.onCreate(savedInstanceState);
        if (mBrokenLibraries || libraryUnavailable) {
            Log.w(TAG, "mkxp runtime library unavailable");
            failStartup(MkxpErrorCode.ENGINE_LIBRARY_UNAVAILABLE);
            return;
        }
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
            getWindow().getAttributes().layoutInDisplayCutoutMode =
                    WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
        }
        NativeMkxp.markLoaded();
        nativeLibrariesLoaded = true;
        if (!attachHostUi()) {
            Log.w(TAG, "mkxp host UI unavailable");
            failStartup(MkxpErrorCode.ENGINE_NATIVE_RUNTIME_ERROR);
            return;
        }
        prepareEngine();
    }

    private boolean attachHostUi() {
        ViewGroup layout = mLayout instanceof ViewGroup ? (ViewGroup) mLayout : null;
        if (layout == null) {
            try {
                FrameLayout fallback = new FrameLayout(this);
                setContentView(fallback);
                layout = fallback;
                Log.w(TAG, "SDLActivity content layout unavailable; using fallback container");
            } catch (RuntimeException failure) {
                Log.w(TAG, "SDLActivity content layout unavailable");
                return false;
            }
        }
        hostLayout = layout;
        try {
            inputLayer = new FrameLayout(this);
            layout.addView(inputLayer, new ViewGroup.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
            EngineStartupOverlay overlay = new EngineStartupOverlay(this);
            overlay.attachTo(layout);
            loadingOverlay = overlay;
            final SdlMessageBox sdlBox = new SdlMessageBox(this);
            messageBox = new MkxpMessageBox(new MkxpMessageBox.Delegate() {
                @Override public int show(String title, String message, int[] flags, int[] ids,
                                          String[] labels, boolean allowSingleButtonCancel,
                                          int failureResult) {
                    return sdlBox.show(title, message, flags, ids, labels,
                            allowSingleButtonCancel, failureResult);
                }

                @Override public void close() {
                    sdlBox.close();
                }
            });
            return true;
        } catch (RuntimeException failure) {
            Log.w(TAG, "unable to attach mkxp host UI");
            return false;
        }
    }

    /**
     * Best-effort overlay attachment for failures that occur before the normal
     * host UI was mounted (missing runtime libraries or attachHostUi failure).
     */
    private boolean ensureLoadingOverlay() {
        if (loadingOverlay != null) return true;
        ViewGroup container = hostLayout;
        if (!(container instanceof ViewGroup) && mLayout instanceof ViewGroup) {
            container = (ViewGroup) mLayout;
        }
        if (container == null) {
            try {
                FrameLayout fallback = new FrameLayout(this);
                setContentView(fallback);
                hostLayout = fallback;
                container = fallback;
            } catch (RuntimeException failure) {
                Log.w(TAG, "unable to create startup failure panel container");
                return false;
            }
        }
        try {
            EngineStartupOverlay overlay = new EngineStartupOverlay(this);
            overlay.attachTo(container);
            loadingOverlay = overlay;
            return true;
        } catch (RuntimeException failure) {
            Log.w(TAG, "unable to attach startup failure overlay");
            return false;
        }
    }

    private static long nowNanos() {
        return SystemClock.elapsedRealtimeNanos();
    }

    private MkxpLaunchSpec readLaunchSpec(Intent intent) {
        MkxpLaunchSpec spec = new MkxpLaunchSpec();
        spec.sessionId = sessionId;
        String game = intent.getStringExtra(LaunchContract.PATH);
        if (game == null || game.isEmpty()) game = intent.getStringExtra(LaunchContract.GAME_PATH);
        spec.gameRoot = game == null ? "" : game;
        String overlay = intent.getStringExtra(MkxpLaunchExtras.OVERLAY_ROOT);
        spec.overlayRoot = overlay == null ? "" : overlay;
        String runtime = intent.getStringExtra(MkxpLaunchExtras.RUNTIME_ROOT);
        spec.runtimeRoot = runtime == null ? "" : runtime;
        String[] rtp = intent.getStringArrayExtra(MkxpLaunchExtras.RTP_ROOTS);
        if (rtp != null) for (String value : rtp) spec.rtpRoots.add(value);
        String[] fonts = intent.getStringArrayExtra(MkxpLaunchExtras.FONT_ROOTS);
        if (fonts != null) for (String value : fonts) spec.fontRoots.add(value);
        String[] preloads = intent.getStringArrayExtra(MkxpLaunchExtras.PRELOAD_SCRIPTS);
        if (preloads != null) for (String value : preloads) spec.preloadScripts.add(value);
        String[] loadpaths = intent.getStringArrayExtra(MkxpLaunchExtras.RUBY_LOADPATHS);
        if (loadpaths != null) for (String value : loadpaths) spec.rubyLoadpaths.add(value);
        spec.rgssMode = intent.getIntExtra(MkxpLaunchExtras.RGSS_MODE, 0);
        String config = intent.getStringExtra(MkxpLaunchExtras.MANAGED_CONFIG);
        spec.managedConfigJson = config == null ? "{}" : config;
        String title = intent.getStringExtra(LaunchContract.GAMES_TITLE);
        spec.windowTitle = title == null || title.isEmpty() ? "mkxp-z" : title;
        spec.width = surfaceState.width();
        spec.height = surfaceState.height();
        return spec;
    }

    private void prepareEngine() {
        if (destroyed || isFinishing() || startupFailed || engineCreated) return;
        final Intent intent = getIntent();
        if (!MkxpLaunchExtras.LAUNCH_MODE.equals(intent.getStringExtra(LaunchContract.LAUNCH_MODE))) {
            failStartup(MkxpErrorCode.INVALID_ARGUMENT);
            return;
        }
        final MkxpLaunchSpec spec = readLaunchSpec(intent);
        final int validation = spec.validate();
        if (validation != MkxpErrorCode.OK) {
            Log.w(TAG, "launch spec rejected code=" + MkxpErrorCode.nameOf(validation));
            failStartup(validation);
            return;
        }
        if (mainLibraryPath == null || mainLibraryPath.isEmpty()) {
            Log.w(TAG, "mkxp runtime library unavailable");
            failStartup(MkxpErrorCode.ENGINE_LIBRARY_UNAVAILABLE);
            return;
        }
        NativeMkxp.nativeSetCallback(nativeCallback);
        final int created = NativeMkxp.nativeCreate(
                spec.sessionId, spec.gameRoot, spec.overlayRoot, spec.runtimeRoot,
                spec.rtpRootArray(), spec.fontRootArray(), spec.preloadScriptArray(),
                spec.rubyLoadpathArray(), spec.rgssMode, spec.managedConfigJson,
                spec.windowTitle, spec.width, spec.height);
        if (created != MkxpErrorCode.OK) {
            Log.w(TAG, "nativeCreate failed code=" + MkxpErrorCode.nameOf(created));
            failStartup(created);
            return;
        }
        engineCreated = true;
        EngineSessionRegistry.record(this, EngineSessionRegistry.HOST_MKXP, spec.gameRoot);

        inputSink = new MkxpInputSink();
        inputSink.setViewportSize(surfaceState.width(), surfaceState.height());
        final String gameId = valueOrDefault(intent.getStringExtra(LaunchContract.ROOT_URI),
                spec.gameRoot);
        // mkxp-z has no native touch-to-key mapping (RGSS Input only reads keys and
        // controller buttons), so the editable virtual pad is on by default for it.
        remap = InputRemapController.Companion.install(this, inputLayer, gameId,
                EngineThemeColors.fromIntent(intent), inputSink, true);
        maybeAttachSurface();
        maybeStartEngine();
    }

    private static String valueOrDefault(String value, String fallback) {
        return value == null || value.isEmpty() ? fallback : value;
    }

    private boolean shouldSkipHostSurfaceLifecycle() {
        return MkxpHostPolicy.shouldSkipHostSurfaceLifecycle(
                isFinishing(), isDestroyed(), destroyed);
    }

    private boolean isEngineSurfaceAttached() {
        return surfaceState.isAttached() && surface != null && surface.isValid();
    }

    private void onSdlSurfaceCreated(SurfaceHolder holder) {
        if (destroyed || startupFailed || isFinishing() || isDestroyed()) return;
        surface = holder.getSurface();
        final boolean ready = surface != null && surface.isValid();
        int width = surfaceState.width();
        int height = surfaceState.height();
        if (width <= 0 && mSurface != null) {
            width = mSurface.getWidth();
            height = mSurface.getHeight();
        }
        final long generation = surfaceState.onCreated(ready, width, height);
        if (inputSink != null) {
            inputSink.setViewportSize(surfaceState.width(), surfaceState.height());
        }
        Log.i(TAG, "SDL surfaceCreated ready=" + ready + " gen=" + generation);
        if (ready) maybeAttachSurface();
    }

    private void onSdlSurfaceChanged(SurfaceHolder holder, int width, int height) {
        if (destroyed || startupFailed || isFinishing() || isDestroyed()) return;
        surface = holder.getSurface();
        final boolean ready = surface != null && surface.isValid();
        final long generation = surfaceState.onChanged(ready, width, height);
        if (inputSink != null) {
            inputSink.setViewportSize(surfaceState.width(), surfaceState.height());
        }
        if (!ready) return;
        Log.i(TAG, "SDL surfaceChanged " + width + "x" + height + " gen=" + generation);
        maybeAttachSurface();
        if (engineCreated && resumed) maybeStartEngine();
    }

    private void onSdlSurfaceDestroyed(SurfaceHolder holder) {
        final long generation = surfaceState.onDestroyed();
        surface = null;
        Log.i(TAG, "SDL surfaceDestroyed gen=" + generation);
        if (engineCreated && generation > 0L && !destroyed) {
            NativeMkxp.nativeDetachSurface(generation);
        }
        if (generation > 0L) gate.detachSurface(generation);
        if (engineStarted && !destroyed) {
            gate.pause();
            NativeMkxp.nativePause();
        }
    }

    private void maybeAttachSurface() {
        if (!engineCreated || startupFailed || destroyed
                || isFinishing() || isDestroyed()) return;
        if (!surfaceState.needsAttach()) return;
        if (surface == null || !surface.isValid()) return;
        final long generation = surfaceState.activeGeneration();
        if (MkxpHostPolicy.shouldIgnoreNativeReject(
                gate.state(), nativeErrorPending || nativeExitPending)) {
            Log.i(TAG, "skipping nativeAttachSurface for terminal/pending session gen="
                    + generation);
            return;
        }
        if (!NativeMkxp.nativeAttachSurface(surface, generation,
                surfaceState.width(), surfaceState.height())) {
            Log.w(TAG, "nativeAttachSurface rejected generation=" + generation);
            handleNativeAttachRejected(generation);
            return;
        }
        surfaceState.onNativeAttached(generation);
        // Record the activated generation in the host gate as well; otherwise
        // native-accepted first-frame callbacks for this generation are
        // rejected as NO_SURFACE/STALE_GENERATION and the startup overlay
        // never reveals (observed as a 120 s startup timeout).
        if (!gate.attachSurface(generation, surfaceState.width(), surfaceState.height())) {
            Log.w(TAG, "gate.attachSurface rejected generation=" + generation
                    + " state=" + gate.state());
        }
    }

    private void handleNativeAttachRejected(final long generation) {
        if (destroyed || startupFailed) return;
        if (MkxpHostPolicy.shouldIgnoreNativeReject(
                gate.state(), nativeErrorPending || nativeExitPending)) {
            Log.i(TAG, "nativeAttachSurface rejection superseded by terminal state gen="
                    + generation);
            return;
        }
        // Let an already-emitted native error/exit callback establish the real
        // terminal state instead of overwriting it with WINDOW_CREATE_FAILED.
        mainHandler.postDelayed(() -> {
            if (destroyed || startupFailed) return;
            if (MkxpHostPolicy.shouldIgnoreNativeReject(
                    gate.state(), nativeErrorPending || nativeExitPending)) {
                Log.i(TAG, "nativeAttachSurface rejection superseded by terminal callback gen="
                        + generation);
                return;
            }
            if (surfaceState.activeGeneration() != generation || !surfaceState.needsAttach()) {
                return;
            }
            Log.w(TAG, "nativeAttachSurface failed generation=" + generation);
            failStartup(MkxpErrorCode.ENGINE_WINDOW_CREATE_FAILED);
        }, 50L);
    }

    private void handleNativeStartRejected() {
        if (destroyed || startupFailed || engineStarted) return;
        if (MkxpHostPolicy.shouldIgnoreNativeReject(
                gate.state(), nativeErrorPending || nativeExitPending)) {
            Log.i(TAG, "nativeStart rejection superseded by terminal state");
            return;
        }
        // Same deferral as attach: a native error/exit callback may already be
        // queued and must not be overwritten by ALREADY_STARTED.
        mainHandler.postDelayed(() -> {
            if (destroyed || startupFailed || engineStarted) return;
            if (MkxpHostPolicy.shouldIgnoreNativeReject(
                    gate.state(), nativeErrorPending || nativeExitPending)) {
                Log.i(TAG, "nativeStart rejection superseded by terminal callback");
                return;
            }
            if (!isEngineSurfaceAttached() || !resumed) return;
            Log.w(TAG, "nativeStart failed");
            failStartup(MkxpErrorCode.ALREADY_STARTED);
        }, 50L);
    }

    private void maybeStartEngine() {
        if (!engineCreated || startupFailed || destroyed
                || isFinishing() || isDestroyed()) return;
        if (!resumed) return;
        if (!surfaceState.isSurfaceReady() || surface == null || !surface.isValid()) return;
        maybeAttachSurface();
        if (startupFailed) return;
        if (!isEngineSurfaceAttached()) return;
        if (engineStarted) {
            if (gate.state() == MkxpSessionGate.State.PAUSED) {
                gate.resume();
                NativeMkxp.nativeResume();
            }
            scheduleTicker();
            return;
        }
        if (MkxpHostPolicy.shouldIgnoreNativeReject(
                gate.state(), nativeErrorPending || nativeExitPending)) {
            Log.i(TAG, "nativeStart skipped for terminal/pending session");
            return;
        }
        if (!NativeMkxp.nativeStart()) {
            Log.w(TAG, "nativeStart rejected gen=" + surfaceState.activeGeneration());
            handleNativeStartRejected();
            return;
        }
        engineStarted = true;
        if (gate.state() == MkxpSessionGate.State.PREPARED) gate.markStarted();
        gate.setForeground(resumed, nowNanos());
        gate.setFocused(hasWindowFocus(), nowNanos());
        Log.i(TAG, "engine start requested gen=" + surfaceState.activeGeneration());
        scheduleTicker();
    }

    private void scheduleTicker() {
        if (tickerScheduled || destroyed || startupFailed || !engineStarted) return;
        if (!gate.isAwaitingFirstFrame()) return;
        tickerScheduled = true;
        mainHandler.postDelayed(timeoutTick, TIMEOUT_TICK_MS);
    }

    private void stopTicker() {
        mainHandler.removeCallbacks(timeoutTick);
        tickerScheduled = false;
    }

    private void consumeStartupTimeout() {
        if (destroyed || startupFailed) return;
        if (gate.consumeTimedOut()) {
            Log.w(TAG, "startup timeout waiting for first frame");
            failStartup(MkxpErrorCode.HOST_STARTUP_TIMEOUT);
        }
    }

    private void handleFirstFrame(String sid, long generation) {
        if (destroyed || startupFailed) return;
        final MkxpSessionGate.FirstFrameResult result = gate.onFirstFrame(sid, generation);
        if (result != MkxpSessionGate.FirstFrameResult.ACCEPTED) {
            Log.i(TAG, "stale first frame dropped: " + result);
            return;
        }
        stopTicker();
        Log.i(TAG, "first game frame presented; revealing startup overlay");
        if (loadingOverlay != null && loadingOverlay.isLoading()) loadingOverlay.reveal();
    }

    private void handleError(String sid, long generation, int errorCode, String stage) {
        if (destroyed) return;
        final MkxpSessionGate.CallbackResult result = gate.onError(sid, generation, errorCode);
        if (result != MkxpSessionGate.CallbackResult.ACCEPTED) {
            Log.i(TAG, "stale error callback dropped: " + result);
            return;
        }
        Log.w(TAG, "native error code=" + MkxpErrorCode.nameOf(errorCode) + " stage=" + stage);
        if (startupFailed) return;
        if (loadingOverlay != null && loadingOverlay.isLoading()) {
            failStartup(errorCode);
        } else if (!diagnosticRecorded) {
            diagnosticRecorded = true;
            diagnosticFor(errorCode).record(this);
        }
    }

    private void handleExit(String sid, long generation, int exitReason, int exitCode) {
        if (destroyed) return;
        final MkxpSessionGate.CallbackResult result =
                gate.onExit(sid, generation, exitReason, exitCode);
        if (result != MkxpSessionGate.CallbackResult.ACCEPTED) {
            Log.i(TAG, "stale exit callback dropped: " + result);
            return;
        }
        stopTicker();
        Log.i(TAG, "native exit reason=" + MkxpExitReason.nameOf(exitReason)
                + " code=" + exitCode);
        if (startupFailed) {
            // Keep the returnable failure panel visible until the user leaves.
            return;
        }
        if (MkxpExitReason.isDestroyed(exitReason)) {
            return;
        }
        if (MkxpExitReason.isSuccessfulExit(exitReason, exitCode)) {
            normalExit = true;
            finish();
            return;
        }
        final int errorCode = MkxpExitReason.errorCodeFor(exitReason, exitCode);
        Log.w(TAG, "native failure exit mapped code=" + MkxpErrorCode.nameOf(errorCode));
        if (loadingOverlay != null && loadingOverlay.isLoading()) {
            failStartup(errorCode);
            return;
        }
        if (!diagnosticRecorded) {
            diagnosticRecorded = true;
            diagnosticFor(errorCode).record(this);
        }
        finish();
    }

    private int handleMessageBoxBlocking(String sid, String title, String message, int flags) {
        if (destroyed) return -1;
        final MkxpMessageBox box = messageBox;
        if (box == null || !gate.canShowMessageBox(sid)) return -1;
        gate.modalBegin(nowNanos());
        try {
            // Single OK button; Enter and Escape both confirm (flags 1|2), no cancel.
            return box.show(title, message, new int[] {3}, new int[] {0},
                    new String[] {"OK"}, false, -1);
        } finally {
            gate.modalEnd(nowNanos());
            if (!destroyed) mainHandler.post(this::consumeStartupTimeout);
        }
    }

    private EngineHostDiagnostic diagnosticFor(int errorCode) {
        switch (errorCode) {
            case MkxpErrorCode.ENGINE_LIBRARY_UNAVAILABLE:
                return EngineHostDiagnostic.ENGINE_MKXP_LIBRARY_UNAVAILABLE;
            case MkxpErrorCode.ENGINE_RUBY_INIT_FAILED:
                return EngineHostDiagnostic.ENGINE_MKXP_RUBY_INIT_FAILED;
            case MkxpErrorCode.ENGINE_SCRIPT_LOAD_FAILED:
                return EngineHostDiagnostic.ENGINE_MKXP_SCRIPT_LOAD_FAILED;
            case MkxpErrorCode.ENGINE_SCRIPT_RUNTIME_ERROR:
                return EngineHostDiagnostic.ENGINE_MKXP_SCRIPT_RUNTIME_FAILED;
            case MkxpErrorCode.ENGINE_STUCK:
            case MkxpErrorCode.ENGINE_NATIVE_RUNTIME_ERROR:
                return EngineHostDiagnostic.ENGINE_MKXP_NATIVE_RUNTIME_FAILED;
            case MkxpErrorCode.HOST_STARTUP_TIMEOUT:
                return EngineHostDiagnostic.ENGINE_MKXP_FIRST_FRAME_TIMEOUT;
            case MkxpErrorCode.ENGINE_SDL_INIT_FAILED:
            case MkxpErrorCode.ENGINE_WINDOW_CREATE_FAILED:
            case MkxpErrorCode.ENGINE_GL_INIT_FAILED:
            case MkxpErrorCode.ENGINE_AUDIO_INIT_FAILED:
                return EngineHostDiagnostic.ENGINE_MKXP_NATIVE_INIT_FAILED;
            default:
                return EngineHostDiagnostic.ENGINE_MKXP_LAUNCH_INVALID;
        }
    }

    private void failStartup(int errorCode) {
        if (startupFailed || destroyed) return;
        startupFailed = true;
        stopTicker();
        final EngineHostDiagnostic diagnostic = diagnosticFor(errorCode);
        final CharSequence message = EngineUiText.get(this, R.string.engine_return_and_retry);
        diagnosticRecorded = true;
        if (loadingOverlay == null) ensureLoadingOverlay();
        if (loadingOverlay != null) loadingOverlay.fail(message, diagnostic);
        else diagnostic.record(this);
        if (startupFailureListener != null) startupFailureListener.run();
        if (engineCreated) NativeMkxp.nativeRequestExit();
    }

    public boolean hasStartupFailed() {
        return startupFailed;
    }

    public void setStartupFailureListener(Runnable listener) {
        startupFailureListener = listener;
    }

    @Override
    public void finish() {
        // SDLActivity's SDLMain thread calls finish() as soon as SDL_main
        // returns. Keep a startup failure panel visible until the user leaves.
        if (MkxpHostPolicy.shouldKeepFailurePanel(startupFailed, loadingOverlay != null,
                userRequestedExit, isFinishing())) {
            Log.i(TAG, "keeping startup failure panel visible");
            return;
        }
        super.finish();
    }

    @Override
    public void onBackPressed() {
        if (startupFailed) {
            userRequestedExit = true;
            finish();
            return;
        }
        if (remap != null && (loadingOverlay == null || !loadingOverlay.isLoading())
                && remap.handleBack()) {
            lastBackMs = 0L;
            return;
        }
        final long now = SystemClock.uptimeMillis();
        if (lastBackMs != 0L && now - lastBackMs <= BACK_EXIT_WINDOW_MS) {
            userRequestedExit = true;
            if (engineCreated) NativeMkxp.nativeRequestExit();
            finish();
            return;
        }
        lastBackMs = now;
        Toast.makeText(MkxpActivity.this,
                EngineUiText.get(MkxpActivity.this, R.string.engine_fb_back_again_to_exit),
                Toast.LENGTH_SHORT).show();
    }

    private void immersive() {
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_FULLSCREEN);
        getWindow().getDecorView().setSystemUiVisibility(
                View.SYSTEM_UI_FLAG_FULLSCREEN
                        | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                        | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                        | View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                        | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                        | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION);
        final WindowInsetsControllerCompat bars =
                WindowCompat.getInsetsController(getWindow(), getWindow().getDecorView());
        bars.hide(WindowInsetsCompat.Type.systemBars());
        bars.setSystemBarsBehavior(
                WindowInsetsControllerCompat.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        gate.setFocused(hasFocus, nowNanos());
        if (hasFocus) immersive();
        consumeStartupTimeout();
        if (!startupFailed && engineStarted) {
            if (hasFocus && resumed) {
                maybeAttachSurface();
                if (!startupFailed && isEngineSurfaceAttached()
                        && gate.state() == MkxpSessionGate.State.PAUSED) {
                    gate.resume();
                    NativeMkxp.nativeResume();
                }
                scheduleTicker();
            } else if (!hasFocus) {
                gate.pause();
                NativeMkxp.nativePause();
            }
        } else if (hasFocus && resumed && engineCreated && !engineStarted) {
            maybeStartEngine();
        }
        super.onWindowFocusChanged(hasFocus);
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        final String requested = valueOrDefault(intent.getStringExtra(LaunchContract.PATH),
                intent.getStringExtra(LaunchContract.GAME_PATH));
        final String current = valueOrDefault(getIntent().getStringExtra(LaunchContract.PATH),
                getIntent().getStringExtra(LaunchContract.GAME_PATH));
        final boolean rejected = requested != null && !requested.equals(current);
        EngineHostDiagnostic.recordAdmission(intent, rejected);
        if (rejected) {
            Toast.makeText(this, EngineUiText.get(this, R.string.engine_another_game_running),
                    Toast.LENGTH_SHORT).show();
        }
    }

    @Override
    protected void onSaveInstanceState(Bundle outState) {
        super.onSaveInstanceState(outState);
        EnginePlayerOrientation.saveState(this, outState);
    }

    @Override
    protected void onResume() {
        resumed = true;
        gate.setForeground(true, nowNanos());
        gate.setFocused(hasWindowFocus(), nowNanos());
        consumeStartupTimeout();
        if (!startupFailed && engineCreated) {
            if (!engineStarted) {
                maybeStartEngine();
            } else {
                maybeAttachSurface();
                if (!startupFailed && isEngineSurfaceAttached()
                        && gate.state() == MkxpSessionGate.State.PAUSED) {
                    gate.resume();
                    NativeMkxp.nativeResume();
                }
                if (remap != null) remap.onResume();
                scheduleTicker();
            }
        }
        super.onResume();
        EnginePlayerOrientation.applyLocked(this);
        immersive();
    }

    @Override
    protected void onPause() {
        resumed = false;
        gate.setForeground(false, nowNanos());
        consumeStartupTimeout();
        stopTicker();
        if (engineStarted) {
            gate.pause();
            NativeMkxp.nativePause();
        }
        if (inputSink != null) inputSink.releaseAll();
        if (remap != null) remap.onPause();
        super.onPause();
    }

    @Override
    protected void onDestroy() {
        destroyed = true;
        stopTicker();
        if (loadingOverlay != null) loadingOverlay.dispose();
        // Release a native thread blocked in onMessageBox before joining it.
        final MkxpMessageBox box = messageBox;
        if (box != null) box.destroy();
        // Keep the native callback registered while nativeDestroy() waits: the
        // C++ entry emits ENGINE_STUCK/EXIT_STUCK after its ~3 s ack wait and
        // the 5 s join leaves time for the callback to reach shutdownState.
        boolean joined = true;
        if (engineCreated) {
            joined = NativeMkxp.nativeDestroy();
            if (joined && nativeLibrariesLoaded) NativeMkxp.nativeSetCallback(null);
        } else if (nativeLibrariesLoaded) {
            NativeMkxp.nativeSetCallback(null);
        }
        gate.dispose();
        if (remap != null) remap.onDestroy();
        EngineSessionRegistry.clear(this, EngineSessionRegistry.HOST_MKXP);
        startupFailureListener = null;
        final int shutdownDiagnostic = shutdownState.diagnosticCode(joined);
        if (shutdownDiagnostic != MkxpErrorCode.OK && !diagnosticRecorded) {
            diagnosticRecorded = true;
            diagnosticFor(shutdownDiagnostic).record(this);
        }
        if (!joined) {
            Log.w(TAG, "engine still alive after destroy timeout; terminating process");
            android.os.Process.killProcess(android.os.Process.myPid());
            return;
        }
        super.onDestroy();
        if (isFinishing()) {
            final boolean normalExitSeen = normalExit
                    || MkxpExitReason.isSuccessfulExit(
                            shutdownState.lastExitReason(), shutdownState.lastExitCode());
            final MkxpHostPolicy.Termination termination =
                    MkxpHostPolicy.terminationFor(startupFailed, normalExitSeen, userRequestedExit);
            if (termination == MkxpHostPolicy.Termination.STARTUP_FAILED) {
                EngineHostDiagnostic.recordTermination(this, DiagnosticTermination.STARTUP_FAILED);
            } else if (termination == MkxpHostPolicy.Termination.NORMAL) {
                EngineHostDiagnostic.recordTermination(this, DiagnosticTermination.NORMAL);
            }
            android.os.Process.killProcess(android.os.Process.myPid());
        }
    }

    @Override
    public boolean dispatchTouchEvent(MotionEvent event) {
        // Observe physical touches and virtual-control touches on inputLayer so
        // virtual mouse buttons land at the touched location even without a
        // physical mouse hover event.
        if (inputSink != null && event != null) {
            final int action = event.getActionMasked();
            if (action == MotionEvent.ACTION_DOWN || action == MotionEvent.ACTION_MOVE
                    || action == MotionEvent.ACTION_UP
                    || action == MotionEvent.ACTION_POINTER_DOWN
                    || action == MotionEvent.ACTION_POINTER_UP) {
                inputSink.updatePointer(event.getX(), event.getY());
            }
        }
        return super.dispatchTouchEvent(event);
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        // InputRemapController handles gamepad events and consumes them before
        // SDLSurface sees them, so SDL2 and the remapper never inject twice.
        if (remap != null && (loadingOverlay == null || !loadingOverlay.isLoading())
                && remap.dispatchKeyEvent(event)) {
            return true;
        }
        return super.dispatchKeyEvent(event);
    }

    @Override
    public boolean dispatchGenericMotionEvent(MotionEvent event) {
        if (remap != null && (loadingOverlay == null || !loadingOverlay.isLoading())
                && remap.dispatchGenericMotionEvent(event)) {
            return true;
        }
        // Observe physical mouse coordinates for virtual mouse buttons without
        // injecting a duplicate event: SDLSurface owns physical mouse motion.
        if (inputSink != null && (event.getSource() & android.view.InputDevice.SOURCE_MOUSE)
                == android.view.InputDevice.SOURCE_MOUSE
                && (event.getActionMasked() == MotionEvent.ACTION_HOVER_MOVE
                || event.getActionMasked() == MotionEvent.ACTION_MOVE)) {
            inputSink.updatePointer(event.getX(), event.getY());
        }
        return super.dispatchGenericMotionEvent(event);
    }
}
