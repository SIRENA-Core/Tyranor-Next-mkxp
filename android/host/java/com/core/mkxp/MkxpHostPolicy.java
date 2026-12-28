package com.core.mkxp;

/** Pure Java lifecycle policy decisions shared by MkxpActivity and JVM tests. */
public final class MkxpHostPolicy {
    private MkxpHostPolicy() {}

    public enum Termination { NONE, NORMAL, STARTUP_FAILED }

    /** Terminal session states whose late native reject must not overwrite diagnostics. */
    public static boolean isTerminalGateState(MkxpSessionGate.State state) {
        return state == MkxpSessionGate.State.FAILED
                || state == MkxpSessionGate.State.EXITED
                || state == MkxpSessionGate.State.EXITING
                || state == MkxpSessionGate.State.DESTROYED;
    }

    /**
     * A nativeAttachSurface/nativeStart rejection is ignored when the gate is
     * already terminal or a native terminal callback is queued for delivery.
     */
    public static boolean shouldIgnoreNativeReject(MkxpSessionGate.State state,
                                                   boolean callbackPending) {
        return isTerminalGateState(state) || callbackPending;
    }

    /** Host native state must be skipped once the Activity is finishing/destroyed. */
    public static boolean shouldSkipHostSurfaceLifecycle(boolean finishing,
                                                         boolean activityDestroyed,
                                                         boolean hostDestroyed) {
        return finishing || activityDestroyed || hostDestroyed;
    }

    /** Keep the failure panel visible until the user leaves, when one was attached. */
    public static boolean shouldKeepFailurePanel(boolean startupFailed, boolean hasOverlay,
                                                 boolean userRequestedExit,
                                                 boolean finishing) {
        return startupFailed && hasOverlay && !userRequestedExit && !finishing;
    }

    /** Termination classification used by onDestroy() diagnostics. */
    public static Termination terminationFor(boolean startupFailed, boolean normalExit,
                                             boolean userRequestedExit) {
        if (startupFailed) return Termination.STARTUP_FAILED;
        if (normalExit || userRequestedExit) return Termination.NORMAL;
        return Termination.NONE;
    }
}
