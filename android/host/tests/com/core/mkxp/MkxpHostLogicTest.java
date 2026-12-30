package com.core.mkxp;

import java.io.IOException;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;

/** JVM regression for the pure Java host gate, launch validation and timeout rules. */
public final class MkxpHostLogicTest {
    private static int failures;

    private static void check(boolean condition, String label) {
        if (!condition) {
            failures++;
            System.err.println("FAIL: " + label);
        }
    }

    private static MkxpLaunchSpec validSpec() {
        MkxpLaunchSpec spec = new MkxpLaunchSpec();
        spec.sessionId = "session-0123456789abcdef";
        spec.gameRoot = "/data/game";
        spec.overlayRoot = "/data/overlay";
        spec.runtimeRoot = "/data/runtime";
        spec.rtpRoots = new ArrayList<>(Arrays.asList("/data/rtp"));
        spec.fontRoots = new ArrayList<>(Arrays.asList("/data/fonts"));
        spec.rgssMode = 3;
        spec.managedConfigJson = "{}";
        spec.windowTitle = "Test Game";
        spec.width = 1280;
        spec.height = 720;
        return spec;
    }

    private static final class FakeProbe implements MkxpLaunchSpec.PathProbe {
        final Map<String, String> canonical = new HashMap<>();
        final Set<String> dirs = new HashSet<>();
        final Set<String> files = new HashSet<>();
        final Set<String> writable = new HashSet<>();
        final Set<String> unreadable = new HashSet<>();

        void addDir(String path) {
            canonical.put(path, path);
            dirs.add(path);
            writable.add(path);
        }

        void addFile(String path) {
            canonical.put(path, path);
            files.add(path);
            writable.add(path);
        }

        @Override public String canonical(String raw) throws IOException {
            if (canonical.containsKey(raw)) return canonical.get(raw);
            throw new IOException("missing");
        }

        @Override public boolean isDirectory(String p) { return dirs.contains(p); }

        @Override public boolean isFile(String p) { return files.contains(p); }

        @Override public boolean canRead(String p) { return dirs.contains(p) || files.contains(p); }

        @Override public boolean canWrite(String p) { return writable.contains(p); }
    }

    private static FakeProbe validProbe() {
        FakeProbe probe = new FakeProbe();
        probe.addDir("/data/game");
        probe.addDir("/data/overlay");
        probe.addDir("/data/runtime");
        probe.addDir("/data/rtp");
        probe.addDir("/data/fonts");
        probe.addDir("/data/runtime/ruby");
        probe.addFile("/data/runtime/preload.rb");
        probe.addFile("/data/outside.rb");
        probe.addDir("/data/rtp/inner");
        probe.addDir("/data/game/rtp");
        probe.addDir("/data/overlay/fonts");
        return probe;
    }

    private static void testLaunchSpec() {
        {
            MkxpLaunchSpec spec = validSpec();
            FakeProbe probe = validProbe();
            check(spec.validate(probe) == MkxpErrorCode.OK, "valid spec");
        }
        {
            MkxpLaunchSpec spec = validSpec();
            spec.preloadScripts = new ArrayList<>(Arrays.asList("/data/runtime/preload.rb"));
            spec.rubyLoadpaths = new ArrayList<>(Arrays.asList("/data/runtime/ruby"));
            check(spec.validate(validProbe()) == MkxpErrorCode.OK, "valid preload/loadpath");
        }
        {
            MkxpLaunchSpec spec = validSpec();
            spec.sessionId = "bad session";
            check(spec.validate(validProbe()) == MkxpErrorCode.INVALID_SESSION, "session id");
        }
        {
            MkxpLaunchSpec spec = validSpec();
            spec.rgssMode = 0;
            check(spec.validate(validProbe()) == MkxpErrorCode.UNSUPPORTED_RGSS_MODE, "rgss");
        }
        {
            MkxpLaunchSpec spec = validSpec();
            spec.windowTitle = "bad\ntitle";
            check(spec.validate(validProbe()) == MkxpErrorCode.INVALID_WINDOW, "title");
        }
        {
            MkxpLaunchSpec spec = validSpec();
            spec.width = -1;
            check(spec.validate(validProbe()) == MkxpErrorCode.INVALID_WINDOW, "window");
        }
        {
            MkxpLaunchSpec spec = validSpec();
            spec.managedConfigJson = null;
            check(spec.validate(validProbe()) == MkxpErrorCode.INVALID_CONFIG, "config null");
        }
        {
            MkxpLaunchSpec spec = validSpec();
            spec.gameRoot = "relative/game";
            check(spec.validate(validProbe()) == MkxpErrorCode.INVALID_GAME_ROOT, "game relative");
        }
        {
            MkxpLaunchSpec spec = validSpec();
            spec.gameRoot = "content://game";
            check(spec.validate(validProbe()) == MkxpErrorCode.INVALID_GAME_ROOT, "game uri");
        }
        {
            MkxpLaunchSpec spec = validSpec();
            spec.overlayRoot = "/data/game/overlay";
            check(spec.validate(validProbe()) == MkxpErrorCode.INVALID_OVERLAY_ROOT, "overlay in game");
        }
        {
            MkxpLaunchSpec spec = validSpec();
            spec.overlayRoot = "/data/overlay";
            FakeProbe probe = validProbe();
            probe.writable.remove("/data/overlay");
            check(spec.validate(probe) == MkxpErrorCode.INVALID_OVERLAY_ROOT, "overlay readonly");
        }
        {
            MkxpLaunchSpec spec = validSpec();
            spec.runtimeRoot = "/data/game/runtime";
            check(spec.validate(validProbe()) == MkxpErrorCode.INVALID_RUNTIME_ROOT, "runtime in game");
        }
        {
            MkxpLaunchSpec spec = validSpec();
            spec.runtimeRoot = "/data/overlay/runtime";
            check(spec.validate(validProbe()) == MkxpErrorCode.INVALID_RUNTIME_ROOT, "runtime in overlay");
        }
        {
            MkxpLaunchSpec spec = validSpec();
            spec.rtpRoots = new ArrayList<>(Arrays.asList("/data/game/rtp"));
            check(spec.validate(validProbe()) == MkxpErrorCode.INVALID_RTP_ROOT, "rtp in game");
        }
        {
            MkxpLaunchSpec spec = validSpec();
            spec.fontRoots = new ArrayList<>(Arrays.asList("/data/overlay/fonts"));
            check(spec.validate(validProbe()) == MkxpErrorCode.INVALID_FONT_ROOT, "font in overlay");
        }
        {
            MkxpLaunchSpec spec = validSpec();
            spec.preloadScripts = new ArrayList<>(Arrays.asList("/data/outside.rb"));
            check(spec.validate(validProbe()) == MkxpErrorCode.INVALID_PRELOAD_SCRIPT, "preload outside");
        }
        {
            MkxpLaunchSpec spec = validSpec();
            spec.preloadScripts = new ArrayList<>(Arrays.asList("/data/runtime/missing.rb"));
            check(spec.validate(validProbe()) == MkxpErrorCode.INVALID_PRELOAD_SCRIPT, "preload missing");
        }
        {
            MkxpLaunchSpec spec = validSpec();
            spec.rubyLoadpaths = new ArrayList<>(Arrays.asList("/data/game"));
            check(spec.validate(validProbe()) == MkxpErrorCode.INVALID_RUBY_LOADPATH, "loadpath outside");
        }
        {
            MkxpLaunchSpec spec = validSpec();
            FakeProbe probe = validProbe();
            probe.canonical.put("/data/../data/game", "/data/game");
            spec.gameRoot = "/data/../data/game";
            check(spec.validate(probe) == MkxpErrorCode.OK, "canonicalized game root");
            check(spec.gameRoot.equals("/data/game"), "game root canonical in place");
        }
        {
            MkxpLaunchSpec spec = validSpec();
            spec.rtpRoots = new ArrayList<>();
            for (int i = 0; i < 17; i++) spec.rtpRoots.add("/data/rtp");
            check(spec.validate(validProbe()) == MkxpErrorCode.INVALID_RTP_ROOT, "too many roots");
        }
        check(MkxpLaunchSpec.isNormalizedAbsolute("/data/game"), "normalized absolute");
        check(!MkxpLaunchSpec.isNormalizedAbsolute("/data/../game"), "reject dotdot");
        check(!MkxpLaunchSpec.isNormalizedAbsolute("/data/game/"), "reject trailing slash");
        check(MkxpLaunchSpec.within("/a/b/c", "/a/b"), "within child");
        check(MkxpLaunchSpec.within("/a/b", "/a/b"), "within self");
        check(!MkxpLaunchSpec.within("/a/bc", "/a/b"), "within boundary");
    }

    private static void testGateLifecycle() {
        MkxpSessionGate gate = new MkxpSessionGate();
        String session = "session-1";
        check(gate.begin(session), "begin");
        check(!gate.begin("other"), "begin twice");
        check(gate.state() == MkxpSessionGate.State.PREPARED, "prepared");
        check(gate.markStarted(), "started");
        check(!gate.markStarted(), "started twice");
        check(gate.onFirstFrame(session, 1) == MkxpSessionGate.FirstFrameResult.NO_SURFACE,
                "no surface");
        check(gate.attachSurface(1, 1280, 720), "attach gen1");
        check(!gate.attachSurface(1, 1280, 720), "attach gen1 twice");
        check(!gate.attachSurface(0, 1280, 720), "attach gen0");
        check(gate.onFirstFrame("other", 1) == MkxpSessionGate.FirstFrameResult.STALE_SESSION,
                "first frame stale session");
        check(gate.onFirstFrame(session, 2) == MkxpSessionGate.FirstFrameResult.STALE_GENERATION,
                "first frame stale gen");
        check(gate.onFirstFrame(session, 1) == MkxpSessionGate.FirstFrameResult.ACCEPTED,
                "first frame accepted");
        check(gate.firstFrameDelivered(), "first frame flag");
        check(gate.onFirstFrame(session, 1) == MkxpSessionGate.FirstFrameResult.ALREADY_DELIVERED,
                "first frame duplicate");
        check(gate.pause(), "pause");
        check(gate.state() == MkxpSessionGate.State.PAUSED, "paused");
        check(gate.onFirstFrame(session, 1) == MkxpSessionGate.FirstFrameResult.ALREADY_DELIVERED,
                "first frame after pause");
        check(gate.resume(), "resume");
        check(gate.detachSurface(1), "detach");
        check(!gate.detachSurface(1), "detach twice");
        check(gate.attachSurface(2, 1920, 1080), "attach gen2");
        check(gate.onFirstFrame(session, 2) == MkxpSessionGate.FirstFrameResult.ALREADY_DELIVERED,
                "first frame after recreate");

        // Recreate before first frame: future generation rejected, historical
        // generation accepted if native already accepted it before main thread
        // saw the surface change.
        MkxpSessionGate second = new MkxpSessionGate();
        check(second.begin(session) && second.markStarted(), "second begin");
        check(second.attachSurface(1, 640, 480), "second attach1");
        check(second.detachSurface(1), "second detach1");
        check(second.attachSurface(2, 640, 480), "second attach2");
        check(second.onFirstFrame(session, 3) == MkxpSessionGate.FirstFrameResult.STALE_GENERATION,
                "second future gen rejected");
        check(second.onFirstFrame(session, 1) == MkxpSessionGate.FirstFrameResult.ACCEPTED,
                "second historical gen accepted");
        check(second.isActivatedGeneration(1), "second gen1 known");
        check(!second.isActivatedGeneration(3), "second gen3 unknown");

        // Error / exit filtering: future generations are rejected, while a
        // historical generation native accepted before the surface change is
        // still accepted on the main thread.
        check(gate.onError("other", 2, MkxpErrorCode.ENGINE_SCRIPT_LOAD_FAILED)
                == MkxpSessionGate.CallbackResult.STALE_SESSION, "error stale session");
        check(gate.onError(session, 3, MkxpErrorCode.ENGINE_SCRIPT_LOAD_FAILED)
                == MkxpSessionGate.CallbackResult.STALE_GENERATION, "error future gen");
        check(gate.onError(session, 1, MkxpErrorCode.ENGINE_SCRIPT_LOAD_FAILED)
                == MkxpSessionGate.CallbackResult.ACCEPTED, "error historical gen accepted");
        check(gate.state() == MkxpSessionGate.State.FAILED, "failed state");
        check(gate.onError(session, 2, MkxpErrorCode.ENGINE_SCRIPT_RUNTIME_ERROR)
                == MkxpSessionGate.CallbackResult.DUPLICATE, "error duplicate");
        check(gate.onFirstFrame(session, 2) == MkxpSessionGate.FirstFrameResult.TERMINAL,
                "first frame after error");
        check(gate.onExit("other", 2, 2, 1) == MkxpSessionGate.CallbackResult.STALE_SESSION,
                "exit stale session");
        check(gate.onExit(session, 3, 2, 1) == MkxpSessionGate.CallbackResult.STALE_GENERATION,
                "exit future gen");
        check(gate.onExit(session, 1, 2, 1) == MkxpSessionGate.CallbackResult.ACCEPTED,
                "exit historical gen accepted");
        check(gate.state() == MkxpSessionGate.State.EXITED, "exited state");
        check(gate.onExit(session, 2, 2, 1) == MkxpSessionGate.CallbackResult.DUPLICATE,
                "exit duplicate");
        check(!gate.canShowMessageBox(session), "message box after exit");

        // Generation 0 startup error accepted after surface attach.
        MkxpSessionGate fourth = new MkxpSessionGate();
        check(fourth.begin(session) && fourth.markStarted(), "fourth begin");
        check(fourth.attachSurface(1, 640, 480), "fourth attach");
        check(fourth.onError(session, 0, MkxpErrorCode.ENGINE_SDL_INIT_FAILED)
                == MkxpSessionGate.CallbackResult.ACCEPTED, "startup gen0 error");
        check(fourth.onExit(session, 0, 3, 20) == MkxpSessionGate.CallbackResult.ACCEPTED,
                "startup gen0 exit");

        // Dispose drops late callbacks.
        MkxpSessionGate fifth = new MkxpSessionGate();
        check(fifth.begin(session) && fifth.markStarted(), "fifth begin");
        check(fifth.attachSurface(7, 800, 600), "fifth attach");
        check(fifth.canShowMessageBox(session), "message box allowed");
        fifth.dispose();
        check(fifth.state() == MkxpSessionGate.State.DESTROYED, "disposed");
        check(fifth.onFirstFrame(session, 7) == MkxpSessionGate.FirstFrameResult.STALE_SESSION,
                "dispose first frame");
        check(fifth.onError(session, 7, MkxpErrorCode.ENGINE_ABORTED)
                == MkxpSessionGate.CallbackResult.STALE_SESSION, "dispose error");
        check(fifth.onExit(session, 7, 4, 0) == MkxpSessionGate.CallbackResult.STALE_SESSION,
                "dispose exit");
        check(!fifth.canShowMessageBox(session), "dispose message box");
    }

    private static void testTimeout() {
        MkxpSessionGate gate = new MkxpSessionGate();
        String session = "timeout-session";
        check(gate.begin(session) && gate.markStarted(), "timeout begin");
        check(gate.attachSurface(1, 640, 480), "timeout attach");

        // Starts inactive until foreground + focus.
        gate.setForeground(true, 0L);
        gate.setFocused(true, 0L);
        check(gate.onClock(10_000_000_000L) == false, "not timed out at 10s");
        check(gate.remainingTimeoutNanos(10_000_000_000L) == 110_000_000_000L,
                "remaining 110s");

        // Pause/resume does not reset or rearm.
        check(gate.pause(), "timeout pause");
        gate.setForeground(false, 20_000_000_000L); // +10s -> 100s
        check(gate.remainingTimeoutNanos(20_000_000_000L) == 100_000_000_000L,
                "remaining 100s after background");
        check(gate.onClock(500_000_000_000L) == false, "background does not count");
        check(gate.remainingTimeoutNanos(500_000_000_000L) == 100_000_000_000L,
                "remaining unchanged while background");
        check(gate.resume(), "timeout resume");
        gate.setForeground(true, 500_000_000_000L);

        // Focus loss pauses counting.
        gate.setFocused(false, 510_000_000_000L); // +10s -> 90s
        check(gate.remainingTimeoutNanos(510_000_000_000L) == 90_000_000_000L,
                "remaining 90s after focus loss");
        check(gate.onClock(900_000_000_000L) == false, "unfocused does not count");
        gate.setFocused(true, 900_000_000_000L);

        // Modal message box pauses counting.
        gate.modalBegin(900_000_000_000L);
        check(gate.onClock(1_000_000_000_000L) == false, "modal does not count");
        check(gate.remainingTimeoutNanos(1_000_000_000_000L) == 90_000_000_000L,
                "remaining unchanged in modal");
        gate.modalEnd(1_000_000_000_000L);

        // 89s more: not yet; 1s more: timeout.
        check(gate.onClock(1_089_000_000_000L) == false, "not timed out at 119s");
        check(gate.onClock(1_090_000_000_000L) == true, "timed out at 120s");
        check(gate.isTimedOut(), "timedOut flag");
        check(gate.onClock(1_200_000_000_000L) == true, "timed out remains");

        // First frame before timeout stops the clock.
        MkxpSessionGate early = new MkxpSessionGate();
        check(early.begin(session) && early.markStarted(), "early begin");
        check(early.attachSurface(1, 640, 480), "early attach");
        early.setForeground(true, 0L);
        early.setFocused(true, 0L);
        check(!early.onClock(60_000_000_000L), "early 60s");
        check(early.onFirstFrame(session, 1) == MkxpSessionGate.FirstFrameResult.ACCEPTED,
                "early first frame");
        check(!early.onClock(500_000_000_000L), "early no timeout after frame");
        check(early.remainingTimeoutNanos(500_000_000_000L) == 60_000_000_000L,
                "early remaining frozen");

        // Error stops the clock too.
        MkxpSessionGate failed = new MkxpSessionGate();
        check(failed.begin(session) && failed.markStarted(), "failed begin");
        check(failed.attachSurface(1, 640, 480), "failed attach");
        failed.setForeground(true, 0L);
        failed.setFocused(true, 0L);
        check(failed.onError(session, 1, MkxpErrorCode.ENGINE_SCRIPT_LOAD_FAILED)
                == MkxpSessionGate.CallbackResult.ACCEPTED, "failed error");
        check(!failed.onClock(500_000_000_000L), "failed no timeout after error");
    }

    private static void testCallbackGenerationRace() {
        final String session = "race-session";

        // Native accepted first frame on gen 1, then main thread processed
        // surface destroy + recreate before the posted callback ran.
        MkxpSessionGate first = new MkxpSessionGate();
        check(first.begin(session) && first.markStarted(), "race first begin");
        check(first.attachSurface(1, 1280, 720), "race first attach1");
        check(first.detachSurface(1), "race first detach1");
        check(first.attachSurface(2, 1280, 720), "race first attach2");
        check(first.onFirstFrame(session, 1) == MkxpSessionGate.FirstFrameResult.ACCEPTED,
                "race historical first frame accepted");
        check(first.firstFrameDelivered(), "race first frame delivered");
        check(first.onFirstFrame(session, 1) == MkxpSessionGate.FirstFrameResult.ALREADY_DELIVERED,
                "race first frame duplicate");

        // Historical first frame also accepted after the surface is merely
        // detached (no replacement generation yet).
        MkxpSessionGate detached = new MkxpSessionGate();
        check(detached.begin(session) && detached.markStarted(), "detached begin");
        check(detached.attachSurface(4, 800, 600), "detached attach4");
        check(detached.detachSurface(4), "detached detach4");
        check(detached.onFirstFrame(session, 4) == MkxpSessionGate.FirstFrameResult.ACCEPTED,
                "detached historical first frame accepted");

        // Future / never-activated generations are still rejected.
        MkxpSessionGate future = new MkxpSessionGate();
        check(future.begin(session) && future.markStarted(), "future begin");
        check(future.attachSurface(1, 640, 480), "future attach1");
        check(future.onFirstFrame(session, 2) == MkxpSessionGate.FirstFrameResult.STALE_GENERATION,
                "future first frame rejected");
        check(future.onError(session, 2, MkxpErrorCode.ENGINE_GL_INIT_FAILED)
                == MkxpSessionGate.CallbackResult.STALE_GENERATION, "future error rejected");
        check(future.onExit(session, 2, MkxpExitReason.EXIT_SCRIPT_ERROR, 26)
                == MkxpSessionGate.CallbackResult.STALE_GENERATION, "future exit rejected");
        check(!future.errorDelivered() && !future.exitDelivered(), "future callbacks not delivered");

        // Native accepted error on gen 1, then surface moved to gen 2.
        MkxpSessionGate error = new MkxpSessionGate();
        check(error.begin(session) && error.markStarted(), "race error begin");
        check(error.attachSurface(1, 640, 480), "race error attach1");
        check(error.detachSurface(1), "race error detach1");
        check(error.attachSurface(2, 640, 480), "race error attach2");
        check(error.onError(session, 1, MkxpErrorCode.ENGINE_GL_INIT_FAILED)
                == MkxpSessionGate.CallbackResult.ACCEPTED, "race historical error accepted");
        check(error.state() == MkxpSessionGate.State.FAILED, "race error failed");
        check(error.lastErrorCode() == MkxpErrorCode.ENGINE_GL_INIT_FAILED, "race error code kept");

        // Native accepted exit on gen 1, then surface moved to gen 2.
        MkxpSessionGate exit = new MkxpSessionGate();
        check(exit.begin(session) && exit.markStarted(), "race exit begin");
        check(exit.attachSurface(1, 640, 480), "race exit attach1");
        check(exit.detachSurface(1), "race exit detach1");
        check(exit.attachSurface(2, 640, 480), "race exit attach2");
        check(exit.onExit(session, 1, MkxpExitReason.EXIT_SCRIPT_ERROR, 26)
                == MkxpSessionGate.CallbackResult.ACCEPTED, "race historical exit accepted");
        check(exit.state() == MkxpSessionGate.State.EXITED, "race exit state");
        check(exit.lastExitReason() == MkxpExitReason.EXIT_SCRIPT_ERROR, "race exit reason kept");
        check(exit.lastExitCode() == 26, "race exit code kept");
    }

    private static void testSurfaceStateLifecycle() {
        MkxpSurfaceState state = new MkxpSurfaceState();
        check(state.lastGeneration() == 0L, "surface initial last");
        check(!state.needsAttach() && !state.isAttached(), "surface initial detached");

        // Created -> Changed -> Destroyed -> Created -> Changed full chain.
        long gen1 = state.onCreated(true, 1280, 720);
        check(gen1 == 1L, "surface created gen1");
        check(state.isSurfaceReady() && state.needsAttach() && !state.isAttached(),
                "surface created needs attach");
        check(!state.canResume(), "surface created cannot resume before attach");
        state.onNativeAttached(gen1);
        check(state.isAttached() && state.canResume(), "surface gen1 attached");

        long gen2 = state.onChanged(true, 1920, 1080);
        check(gen2 == 2L, "surface changed gen2");
        check(state.activeGeneration() == 2L && state.needsAttach() && !state.isAttached(),
                "surface changed invalidates old attachment");
        check(state.width() == 1920 && state.height() == 1080, "surface changed size");
        state.onNativeAttached(gen2);
        check(state.isAttached() && state.canResume(), "surface gen2 attached");

        long destroyed = state.onDestroyed();
        check(destroyed == gen2, "surface destroyed returns gen2");
        check(!state.isSurfaceReady() && !state.needsAttach() && !state.isAttached(),
                "surface destroyed resets state");
        check(state.activeGeneration() == 0L && state.nativeAttachedGeneration() == 0L,
                "surface destroyed clears generations");
        check(state.lastGeneration() == 2L, "surface destroyed keeps monotonic counter");

        long gen3 = state.onCreated(true, 1280, 720);
        check(gen3 == 3L, "surface recreated gen3");
        check(gen3 > gen2, "surface recreated generation is fresh");
        check(state.needsAttach() && !state.canResume(), "surface recreated needs attach");
        state.onNativeAttached(gen2); // stale generation must not satisfy new surface
        check(!state.isAttached(), "surface stale attach ignored");
        state.onNativeAttached(gen3);
        check(state.isAttached() && state.canResume(), "surface gen3 attached");

        long gen4 = state.onChanged(true, 1280, 720);
        check(gen4 == 4L && gen4 > gen3, "surface recreated changed gen4");
        check(state.needsAttach() && !state.canResume(), "surface gen4 needs attach");
        state.onNativeAttached(gen4);
        check(state.isAttached() && state.canResume(), "surface gen4 attached");

        // Unready callbacks never allocate generations.
        MkxpSurfaceState unready = new MkxpSurfaceState();
        check(unready.onCreated(false, 640, 480) == 0L, "surface unready created");
        check(unready.onChanged(false, 640, 480) == 0L, "surface unready changed");
        check(unready.lastGeneration() == 0L && !unready.isSurfaceReady(), "surface unready state");
        check(unready.onCreated(true, 640, 480) == 1L, "surface ready after unready created");
    }

    private static void testExitReasonAndPolicy() {
        check(MkxpExitReason.isSuccessfulExit(MkxpExitReason.EXIT_NORMAL, 0),
                "normal exit success");
        check(MkxpExitReason.isSuccessfulExit(MkxpExitReason.EXIT_USER_REQUESTED, 0),
                "user exit success");
        check(MkxpExitReason.isSuccessfulExit(MkxpExitReason.EXIT_USER_REQUESTED, 1),
                "user requested exit success");
        check(!MkxpExitReason.isSuccessfulExit(MkxpExitReason.EXIT_NORMAL, 1),
                "normal with nonzero code failure");
        check(!MkxpExitReason.isSuccessfulExit(MkxpExitReason.EXIT_SCRIPT_ERROR, 26),
                "script error failure");
        check(!MkxpExitReason.isSuccessfulExit(MkxpExitReason.EXIT_STARTUP_FAILED, 24),
                "startup failed failure");
        check(!MkxpExitReason.isSuccessfulExit(MkxpExitReason.EXIT_STUCK, 28),
                "stuck failure");
        check(MkxpExitReason.isDestroyed(MkxpExitReason.EXIT_DESTROYED), "destroyed reason");
        check(!MkxpExitReason.isFailureExit(MkxpExitReason.EXIT_DESTROYED, 0),
                "destroyed not failure");
        check(!MkxpExitReason.isFailureExit(MkxpExitReason.EXIT_NORMAL, 0),
                "normal not failure");
        check(!MkxpExitReason.isFailureExit(MkxpExitReason.EXIT_USER_REQUESTED, 0),
                "user not failure");
        check(MkxpExitReason.isFailureExit(MkxpExitReason.EXIT_SCRIPT_ERROR, 26),
                "script error failure exit");
        check(MkxpExitReason.errorCodeFor(MkxpExitReason.EXIT_STUCK, 0) == MkxpErrorCode.ENGINE_STUCK,
                "stuck maps to ENGINE_STUCK");
        check(MkxpExitReason.errorCodeFor(MkxpExitReason.EXIT_SCRIPT_ERROR,
                MkxpErrorCode.ENGINE_SCRIPT_RUNTIME_ERROR)
                == MkxpErrorCode.ENGINE_SCRIPT_RUNTIME_ERROR, "script error keeps code");
        check(MkxpExitReason.errorCodeFor(MkxpExitReason.EXIT_SCRIPT_ERROR, 1)
                == MkxpErrorCode.ENGINE_SCRIPT_RUNTIME_ERROR, "script error generic maps");
        check(MkxpExitReason.errorCodeFor(MkxpExitReason.EXIT_STARTUP_FAILED,
                MkxpErrorCode.ENGINE_RUBY_INIT_FAILED) == MkxpErrorCode.ENGINE_RUBY_INIT_FAILED,
                "startup failure keeps code");
        check(MkxpExitReason.errorCodeFor(MkxpExitReason.EXIT_STARTUP_FAILED, 0)
                == MkxpErrorCode.ENGINE_NATIVE_RUNTIME_ERROR, "startup failure fallback");
        check("EXIT_STUCK".equals(MkxpExitReason.nameOf(MkxpExitReason.EXIT_STUCK)),
                "exit reason name stuck");
        check("UNKNOWN".equals(MkxpExitReason.nameOf(99)), "exit reason name unknown");

        // M2: terminal gate states ignore late native rejections.
        check(MkxpHostPolicy.shouldIgnoreNativeReject(MkxpSessionGate.State.FAILED, false),
                "ignore reject failed");
        check(MkxpHostPolicy.shouldIgnoreNativeReject(MkxpSessionGate.State.EXITED, false),
                "ignore reject exited");
        check(MkxpHostPolicy.shouldIgnoreNativeReject(MkxpSessionGate.State.EXITING, false),
                "ignore reject exiting");
        check(MkxpHostPolicy.shouldIgnoreNativeReject(MkxpSessionGate.State.DESTROYED, false),
                "ignore reject destroyed");
        check(!MkxpHostPolicy.shouldIgnoreNativeReject(MkxpSessionGate.State.PREPARED, false),
                "reject prepared not ignored");
        check(!MkxpHostPolicy.shouldIgnoreNativeReject(MkxpSessionGate.State.RUNNING, false),
                "reject running not ignored");
        check(MkxpHostPolicy.shouldIgnoreNativeReject(MkxpSessionGate.State.PREPARED, true),
                "pending callback ignores reject");

        // Gate terminal state is what suppresses stale attach/start rejection.
        MkxpSessionGate terminalError = new MkxpSessionGate();
        check(terminalError.begin("terminal-error") && terminalError.markStarted(),
                "terminal error begin");
        check(terminalError.attachSurface(1, 640, 480), "terminal error attach");
        check(terminalError.onError("terminal-error", 1, MkxpErrorCode.ENGINE_GL_INIT_FAILED)
                == MkxpSessionGate.CallbackResult.ACCEPTED, "terminal error accepted");
        check(terminalError.isTerminal(), "terminal error gate state");
        check(MkxpHostPolicy.shouldIgnoreNativeReject(terminalError.state(), false),
                "terminal error ignores native reject");
        MkxpSessionGate terminalExit = new MkxpSessionGate();
        check(terminalExit.begin("terminal-exit") && terminalExit.markStarted(),
                "terminal exit begin");
        check(terminalExit.attachSurface(1, 640, 480), "terminal exit attach");
        check(terminalExit.onExit("terminal-exit", 1, MkxpExitReason.EXIT_NORMAL, 0)
                == MkxpSessionGate.CallbackResult.ACCEPTED, "terminal exit accepted");
        check(terminalExit.isTerminal(), "terminal exit gate state");
        check(MkxpHostPolicy.shouldIgnoreNativeReject(terminalExit.state(), false),
                "terminal exit ignores native reject");

        // M7: still delegate super surface callbacks when finishing/destroyed.
        check(MkxpHostPolicy.shouldSkipHostSurfaceLifecycle(true, false, false),
                "skip host finishing");
        check(MkxpHostPolicy.shouldSkipHostSurfaceLifecycle(false, true, false),
                "skip host activity destroyed");
        check(MkxpHostPolicy.shouldSkipHostSurfaceLifecycle(false, false, true),
                "skip host destroyed");
        check(!MkxpHostPolicy.shouldSkipHostSurfaceLifecycle(false, false, false),
                "do not skip host active");

        // Failure panel retention and M10 termination classification.
        check(MkxpHostPolicy.shouldKeepFailurePanel(true, true, false, false),
                "keep failure panel");
        check(!MkxpHostPolicy.shouldKeepFailurePanel(true, true, true, false),
                "user can leave failure panel");
        check(!MkxpHostPolicy.shouldKeepFailurePanel(true, false, false, false),
                "no overlay no keep panel");
        check(MkxpHostPolicy.shouldDeferFinishToMainThread(false, false),
                "background finish deferred to main thread");
        check(!MkxpHostPolicy.shouldDeferFinishToMainThread(true, false),
                "main thread finish immediate");
        check(!MkxpHostPolicy.shouldDeferFinishToMainThread(false, true),
                "destroyed host never defers finish");
        check(MkxpHostPolicy.terminationFor(true, true, true)
                == MkxpHostPolicy.Termination.STARTUP_FAILED, "termination startup failed");
        check(MkxpHostPolicy.terminationFor(false, true, false)
                == MkxpHostPolicy.Termination.NORMAL, "termination normal script");
        check(MkxpHostPolicy.terminationFor(false, false, true)
                == MkxpHostPolicy.Termination.NORMAL, "termination user exit");
        check(MkxpHostPolicy.terminationFor(false, false, false)
                == MkxpHostPolicy.Termination.NONE, "termination none");

        // M1: STUCK callback captured while main thread is blocked in nativeDestroy.
        MkxpShutdownState shutdown = new MkxpShutdownState();
        check(shutdown.diagnosticCode(true) == MkxpErrorCode.OK, "shutdown clean join");
        check(shutdown.diagnosticCode(false) == MkxpErrorCode.ENGINE_STUCK,
                "shutdown timeout fallback stuck");
        shutdown.onNativeError(MkxpErrorCode.ENGINE_STUCK);
        check(shutdown.hasError(), "shutdown stuck error recorded");
        check(shutdown.diagnosticCode(false) == MkxpErrorCode.ENGINE_STUCK,
                "shutdown stuck diagnostic");
        MkxpShutdownState stuckExit = new MkxpShutdownState();
        stuckExit.onNativeExit(MkxpExitReason.EXIT_STUCK, MkxpErrorCode.ENGINE_STUCK);
        check(stuckExit.lastExitReason() == MkxpExitReason.EXIT_STUCK, "shutdown exit reason");
        check(stuckExit.diagnosticCode(true) == MkxpErrorCode.ENGINE_STUCK,
                "shutdown exit stuck diagnostic");
        MkxpShutdownState scriptExit = new MkxpShutdownState();
        scriptExit.onNativeExit(MkxpExitReason.EXIT_SCRIPT_ERROR,
                MkxpErrorCode.ENGINE_SCRIPT_RUNTIME_ERROR);
        check(scriptExit.diagnosticCode(true) == MkxpErrorCode.ENGINE_SCRIPT_RUNTIME_ERROR,
                "shutdown script error diagnostic from exit");
        MkxpShutdownState normalExit = new MkxpShutdownState();
        normalExit.onNativeExit(MkxpExitReason.EXIT_NORMAL, 0);
        check(normalExit.diagnosticCode(true) == MkxpErrorCode.OK,
                "shutdown normal exit clean");
        check(MkxpShutdownState.NATIVE_DESTROY_TIMEOUT_MS
                > MkxpShutdownState.ENTRY_ACK_WAIT_MS, "shutdown timeout covers entry ack");
    }

    private static void testErrorNames() {
        check("OK".equals(MkxpErrorCode.nameOf(MkxpErrorCode.OK)), "name ok");
        check("ENGINE_SCRIPT_LOAD_FAILED".equals(
                MkxpErrorCode.nameOf(MkxpErrorCode.ENGINE_SCRIPT_LOAD_FAILED)), "name script");
        check("ENGINE_GL_INIT_FAILED".equals(
                MkxpErrorCode.nameOf(MkxpErrorCode.ENGINE_GL_INIT_FAILED)), "name gl");
        check("ENGINE_AUDIO_INIT_FAILED".equals(
                MkxpErrorCode.nameOf(MkxpErrorCode.ENGINE_AUDIO_INIT_FAILED)), "name audio");
        check("UNKNOWN".equals(MkxpErrorCode.nameOf(9999)), "name unknown");
    }

    private static void testUtf8AndByteLimits() {
        check(MkxpUtf8.byteLength("abc") == 3, "ascii bytes");
        check(MkxpUtf8.byteLength("\u4e2d\u6587") == 6, "cjk bytes");
        check(MkxpUtf8.byteLength("\uD83D\uDE00") == 4, "emoji bytes");
        check(MkxpUtf8.byteLength("\uD83D") == -1, "lone high surrogate");
        check(MkxpUtf8.byteLength("\uDE00") == -1, "lone low surrogate");

        StringBuilder cjk = new StringBuilder();
        for (int i = 0; i < 170; i++) cjk.append('\u4e2d');
        MkxpLaunchSpec spec = validSpec();
        spec.windowTitle = cjk.toString();
        check(spec.validate(validProbe()) == MkxpErrorCode.OK, "170 CJK title ok");
        spec = validSpec();
        spec.windowTitle = cjk.append('\u4e2d').toString();
        check(spec.validate(validProbe()) == MkxpErrorCode.INVALID_WINDOW, "171 CJK title");

        StringBuilder emoji = new StringBuilder();
        for (int i = 0; i < 128; i++) emoji.append("\uD83D\uDE00");
        spec = validSpec();
        spec.windowTitle = emoji.toString();
        check(spec.validate(validProbe()) == MkxpErrorCode.OK, "128 emoji title ok");
        spec = validSpec();
        spec.windowTitle = emoji.append("\uD83D\uDE00").toString();
        check(spec.validate(validProbe()) == MkxpErrorCode.INVALID_WINDOW, "129 emoji title");

        spec = validSpec();
        spec.windowTitle = "\uD83D";
        check(spec.validate(validProbe()) == MkxpErrorCode.INVALID_WINDOW, "lone surrogate title");

        spec = validSpec();
        spec.fontRoots = new ArrayList<>(Arrays.asList("/data/fonts", "/data/fonts"));
        check(spec.validate(validProbe()) == MkxpErrorCode.INVALID_FONT_ROOT, "duplicate font root");
    }

    private static void testTimeoutConsumptionAndFailedExit() {
        MkxpSessionGate gate = new MkxpSessionGate();
        String session = "consume-session";
        check(gate.begin(session), "consume begin");
        check(gate.attachSurface(1, 640, 480), "consume attach");
        // PREPARED (not started) never accumulates the startup timeout.
        gate.setForeground(true, 0L);
        gate.setFocused(true, 0L);
        check(!gate.onClock(200_000_000_000L), "prepared does not count");
        check(!gate.isTimedOut(), "prepared never timed out");
        check(gate.markStarted(), "consume started");
        check(gate.onFirstFrame(session, 1, false) == MkxpSessionGate.FirstFrameResult.SWAP_FAILED,
                "swap failed rejected");
        check(!gate.firstFrameDelivered(), "swap failed not delivered");
        check(!gate.onClock(300_000_000_000L), "100s after start");
        check(gate.onClock(400_000_000_000L), "timed out from started clock");
        check(gate.consumeTimedOut(), "consume timeout once");
        check(!gate.consumeTimedOut(), "timeout consumed only once");
        check(gate.isAwaitingFirstFrame(), "still awaiting first frame after timeout");
        check(!gate.isStartupPending(), "isStartupPending excludes timedOut");

        MkxpSessionGate focusTimeout = new MkxpSessionGate();
        check(focusTimeout.begin(session) && focusTimeout.markStarted(), "focus begin");
        check(focusTimeout.attachSurface(1, 640, 480), "focus attach");
        focusTimeout.setForeground(true, 0L);
        focusTimeout.setFocused(true, 0L);
        check(!focusTimeout.onClock(60_000_000_000L), "focus 60s");
        focusTimeout.setFocused(false, 200_000_000_000L);
        check(focusTimeout.isTimedOut(), "focus loss accumulated crossing 120s");
        check(focusTimeout.consumeTimedOut(), "consume timeout after focus change");

        MkxpSessionGate failed = new MkxpSessionGate();
        check(failed.begin(session) && failed.markStarted(), "failed begin");
        check(failed.attachSurface(1, 640, 480), "failed attach");
        check(failed.onError(session, 1, MkxpErrorCode.ENGINE_GL_INIT_FAILED)
                == MkxpSessionGate.CallbackResult.ACCEPTED, "gl error accepted");
        check(failed.state() == MkxpSessionGate.State.FAILED, "failed state");
        check(failed.requestExit(), "failed state allows requestExit");
        check(failed.state() == MkxpSessionGate.State.EXITING, "exiting state");
    }

    public static void main(String[] args) {
        testLaunchSpec();
        testGateLifecycle();
        testTimeout();
        testErrorNames();
        testUtf8AndByteLimits();
        testTimeoutConsumptionAndFailedExit();
        testCallbackGenerationRace();
        testSurfaceStateLifecycle();
        testExitReasonAndPolicy();
        if (failures != 0) {
            System.err.println(failures + " check(s) failed");
            System.exit(1);
        }
        System.out.println("MkxpHostLogicTest: all checks passed");
    }
}
