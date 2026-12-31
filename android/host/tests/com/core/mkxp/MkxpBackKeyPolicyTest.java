package com.core.mkxp;

import android.view.InputDevice;

import java.util.ArrayList;
import java.util.List;

/** JVM regression for the mkxp-z back-key policy decisions. */
public final class MkxpBackKeyPolicyTest {
    private static final int KEYBOARD = InputDevice.SOURCE_KEYBOARD;
    private static final int MOUSE = InputDevice.SOURCE_MOUSE;
    private static final int ACTION_DOWN = 0;
    private static final int ACTION_UP = 1;
    private static final int ACTION_MULTIPLE = 2;
    private static int failures;

    private static void check(boolean condition, String label) {
        if (!condition) {
            failures++;
            System.err.println("FAIL: " + label);
        }
    }

    private static final class Recorder implements MkxpBackKeyPolicy.Callbacks {
        boolean startupFailed;
        boolean editing;
        boolean shouldExit;
        final List<String> events = new ArrayList<>();

        @Override public boolean startupFailed() { return startupFailed; }
        @Override public boolean cancelEditing() {
            if (editing) events.add("cancel-edit");
            return editing;
        }
        @Override public boolean shouldExit() {
            events.add("should-exit");
            return shouldExit;
        }
        @Override public void exitFromStartupFailure() { events.add("exit-startup-failure"); }
        @Override public void exitFromDoubleBack() { events.add("exit-double-back"); }
    }

    private static void testClassify() {
        check(MkxpBackKeyPolicy.classifyKeyEvent(false, KEYBOARD, ACTION_DOWN, 0, false)
                == MkxpBackKeyPolicy.KeyAction.IGNORE, "non-back ignored");
        check(MkxpBackKeyPolicy.classifyKeyEvent(true, KEYBOARD, ACTION_DOWN, 0, false)
                == MkxpBackKeyPolicy.KeyAction.HANDLE_BACK, "back down handled");
        check(MkxpBackKeyPolicy.classifyKeyEvent(true, KEYBOARD, ACTION_DOWN, 1, false)
                == MkxpBackKeyPolicy.KeyAction.CONSUME, "repeat down consumed");
        check(MkxpBackKeyPolicy.classifyKeyEvent(true, KEYBOARD, ACTION_UP, 0, false)
                == MkxpBackKeyPolicy.KeyAction.CONSUME, "up consumed");
        check(MkxpBackKeyPolicy.classifyKeyEvent(true, KEYBOARD, ACTION_MULTIPLE, 0, false)
                == MkxpBackKeyPolicy.KeyAction.CONSUME, "multiple consumed");
        check(MkxpBackKeyPolicy.classifyKeyEvent(true, MOUSE, ACTION_DOWN, 0, false)
                == MkxpBackKeyPolicy.KeyAction.CONSUME, "mouse down consumed");
        check(MkxpBackKeyPolicy.classifyKeyEvent(true, MOUSE, ACTION_UP, 0, false)
                == MkxpBackKeyPolicy.KeyAction.CONSUME, "mouse up consumed");
        check(MkxpBackKeyPolicy.classifyKeyEvent(true, KEYBOARD, ACTION_DOWN, 0, true)
                == MkxpBackKeyPolicy.KeyAction.PASS_TO_SDL, "trap back passes");
    }

    private static void testHandleBackPress() {
        Recorder recorder = new Recorder();
        recorder.shouldExit = false;
        MkxpBackKeyPolicy.handleBackPress(recorder);
        check(recorder.events.size() == 1 && recorder.events.get(0).equals("should-exit"),
                "first press only arms window");
        recorder.events.clear();
        recorder.shouldExit = true;
        MkxpBackKeyPolicy.handleBackPress(recorder);
        check(recorder.events.size() == 2 && recorder.events.get(1).equals("exit-double-back"),
                "second press exits");

        Recorder failure = new Recorder();
        failure.startupFailed = true;
        failure.shouldExit = true;
        MkxpBackKeyPolicy.handleBackPress(failure);
        check(failure.events.size() == 1 && failure.events.get(0).equals("exit-startup-failure"),
                "startup failure exits immediately");

        Recorder editing = new Recorder();
        editing.editing = true;
        editing.shouldExit = true;
        MkxpBackKeyPolicy.handleBackPress(editing);
        check(editing.events.size() == 1 && editing.events.get(0).equals("cancel-edit"),
                "editing consumes without arming");
        check(!editing.events.contains("should-exit"), "editing does not consult exit window");
    }

    public static void main(String[] args) {
        testClassify();
        testHandleBackPress();
        if (failures != 0) {
            System.err.println(failures + " check(s) failed");
            System.exit(1);
        }
        System.out.println("MkxpBackKeyPolicyTest: all checks passed");
    }
}
