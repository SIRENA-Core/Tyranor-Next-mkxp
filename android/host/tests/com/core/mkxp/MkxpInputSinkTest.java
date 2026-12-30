package com.core.mkxp;

import android.view.KeyEvent;

import java.util.ArrayList;
import java.util.List;

/** JVM regression for canonical-key -> SDL scancode mapping and injection de-dup. */
public final class MkxpInputSinkTest {
    private static int failures;

    private static void check(boolean condition, String label) {
        if (!condition) {
            failures++;
            System.err.println("FAIL: " + label);
        }
    }

    private static final class Recorder implements MkxpInputSink.Dispatcher {
        final List<String> events = new ArrayList<>();

        @Override public boolean sendKey(int scancode, boolean down) {
            events.add("key:" + scancode + ":" + down);
            return true;
        }

        @Override public boolean sendMouseButton(int button, boolean down) {
            events.add("mouse:" + button + ":" + down);
            return true;
        }

        @Override public boolean sendMouseMove(float x, float y) {
            events.add("move:" + x + ":" + y);
            return true;
        }

        @Override public boolean sendTouch(int phase, float x, float y) {
            events.add("touch:" + phase + ":" + x + ":" + y);
            return true;
        }
    }

    private static void testDefaultKeys() {
        check(MkxpInputSink.scancodeOf(KeyEvent.KEYCODE_A) == 4, "A");
        check(MkxpInputSink.scancodeOf(KeyEvent.KEYCODE_Z) == 29, "Z");
        check(MkxpInputSink.scancodeOf(KeyEvent.KEYCODE_Q) == 20, "Q");
        check(MkxpInputSink.scancodeOf(KeyEvent.KEYCODE_W) == 26, "W");
        check(MkxpInputSink.scancodeOf(KeyEvent.KEYCODE_X) == 27, "X");
        check(MkxpInputSink.scancodeOf(KeyEvent.KEYCODE_1) == 30, "1");
        check(MkxpInputSink.scancodeOf(KeyEvent.KEYCODE_0) == 39, "0");
        check(MkxpInputSink.scancodeOf(KeyEvent.KEYCODE_ENTER) == 40, "Enter");
        check(MkxpInputSink.scancodeOf(KeyEvent.KEYCODE_ESCAPE) == 41, "Esc");
        check(MkxpInputSink.scancodeOf(KeyEvent.KEYCODE_SPACE) == 44, "Space");
        check(MkxpInputSink.scancodeOf(KeyEvent.KEYCODE_TAB) == 43, "Tab");
        check(MkxpInputSink.scancodeOf(KeyEvent.KEYCODE_DPAD_UP) == 82, "Up");
        check(MkxpInputSink.scancodeOf(KeyEvent.KEYCODE_DPAD_DOWN) == 81, "Down");
        check(MkxpInputSink.scancodeOf(KeyEvent.KEYCODE_DPAD_LEFT) == 80, "Left");
        check(MkxpInputSink.scancodeOf(KeyEvent.KEYCODE_DPAD_RIGHT) == 79, "Right");
        check(MkxpInputSink.scancodeOf(KeyEvent.KEYCODE_PAGE_UP) == 75, "PgUp");
        check(MkxpInputSink.scancodeOf(KeyEvent.KEYCODE_PAGE_DOWN) == 78, "PgDn");
        check(MkxpInputSink.scancodeOf(KeyEvent.KEYCODE_CTRL_LEFT) == 224, "LCtrl");
        check(MkxpInputSink.scancodeOf(KeyEvent.KEYCODE_SHIFT_LEFT) == 225, "LShift");
        check(MkxpInputSink.scancodeOf(KeyEvent.KEYCODE_MINUS) == 45, "Minus");
        check(MkxpInputSink.scancodeOf(KeyEvent.KEYCODE_F1) == 58, "F1");
        check(MkxpInputSink.scancodeOf(KeyEvent.KEYCODE_NUMPAD_1) == 89, "KP1");
        check(MkxpInputSink.scancodeOf(KeyEvent.KEYCODE_NUMPAD_ENTER) == 88, "KPEnter");
        // KEYCODE_AT is Shift+2 on a physical keyboard; without a Shift modifier it
        // must not reach the game as a plain '2' scancode.
        check(MkxpInputSink.scancodeOf(KeyEvent.KEYCODE_AT) == -1, "At stays unmapped");
        check(MkxpInputSink.scancodeOf(KeyEvent.KEYCODE_NUMPAD_COMMA) == 133,
                "Numpad comma maps to KP_COMMA");
        check(MkxpInputSink.scancodeOf(KeyEvent.KEYCODE_BACK) == -1, "Back unmapped");
    }

    private static void testInjectionAndRelease() {
        Recorder recorder = new Recorder();
        MkxpInputSink sink = new MkxpInputSink(recorder);
        // Two canonical keys mapped to the same scancode are reference counted.
        sink.send(KeyEvent.KEYCODE_ENTER, true);
        sink.send(KeyEvent.KEYCODE_ENTER, true);
        check(recorder.events.size() == 1, "duplicate down suppressed");
        check("key:40:true".equals(recorder.events.get(0)), "enter down");
        sink.send(KeyEvent.KEYCODE_ENTER, false);
        check(recorder.events.size() == 1, "one release still held");
        sink.send(KeyEvent.KEYCODE_ENTER, false);
        check(recorder.events.size() == 2, "final release emitted");
        check("key:40:false".equals(recorder.events.get(1)), "enter up");

        recorder.events.clear();
        sink.updatePointer(320f, 240f);
        sink.send(com.core.input.CanonicalKeys.MOUSE_LEFT, true);
        check(recorder.events.size() == 2, "mouse move + button down");
        check("move:320.0:240.0".equals(recorder.events.get(0)), "pointer move before button");
        check("mouse:0:true".equals(recorder.events.get(1)), "left down");
        sink.send(com.core.input.CanonicalKeys.MOUSE_RIGHT, true);
        check(recorder.events.size() == 3, "second button no extra move");
        check("mouse:1:true".equals(recorder.events.get(2)), "right down");
        sink.releaseAll();
        check(recorder.events.contains("mouse:0:false"), "left release all");
        check(recorder.events.contains("mouse:1:false"), "right release all");
    }

    private static void testPointerHelpers() {
        Recorder recorder = new Recorder();
        MkxpInputSink sink = new MkxpInputSink(recorder);
        check(sink.sendMouseMove(10f, 20f), "mouse move helper");
        check(sink.sendTouch(0, 0.25f, 0.75f), "touch helper");
        check("move:10.0:20.0".equals(recorder.events.get(0)), "move forwarded");
        check("touch:0:0.25:0.75".equals(recorder.events.get(1)), "touch forwarded");
    }

    private static void testTouchUpdatesVirtualPointer() {
        Recorder recorder = new Recorder();
        MkxpInputSink sink = new MkxpInputSink(recorder);
        sink.setViewportSize(1000, 500);
        check(sink.sendTouch(0, 0.25f, 0.75f), "touch down forwarded");
        sink.send(com.core.input.CanonicalKeys.MOUSE_LEFT, true);
        check(recorder.events.size() == 3, "touch + move + button");
        check("touch:0:0.25:0.75".equals(recorder.events.get(0)), "touch event first");
        check("move:250.0:375.0".equals(recorder.events.get(1)),
                "normalized touch converted to pixel pointer");
        check("mouse:0:true".equals(recorder.events.get(2)), "left button after touch");
        sink.releaseAll();

        recorder.events.clear();
        sink.setViewportSize(1000, 500);
        check(sink.sendTouch(0, 120f, 80f), "pixel touch forwarded");
        sink.send(com.core.input.CanonicalKeys.MOUSE_RIGHT, true);
        check("move:120.0:80.0".equals(recorder.events.get(1)),
                "pixel touch updates pointer directly");
        sink.releaseAll();
    }

    private static void testClickWithoutPhysicalMouse() {
        // No mouse hover ever happened: viewport center is used, not (0,0).
        Recorder recorder = new Recorder();
        MkxpInputSink sink = new MkxpInputSink(recorder);
        sink.setViewportSize(800, 600);
        sink.send(com.core.input.CanonicalKeys.MOUSE_LEFT, true);
        check(recorder.events.size() == 2, "default pointer move + button");
        check("move:400.0:300.0".equals(recorder.events.get(0)),
                "default pointer is viewport center, not 0,0");
        check("mouse:0:true".equals(recorder.events.get(1)), "default left down");
        sink.releaseAll();

        // Even without a viewport the fallback pointer must not stay at 0,0.
        Recorder fallbackRecorder = new Recorder();
        MkxpInputSink fallbackSink = new MkxpInputSink(fallbackRecorder);
        fallbackSink.send(com.core.input.CanonicalKeys.MOUSE_LEFT, true);
        check(fallbackRecorder.events.size() == 2, "fallback move + button");
        check(!fallbackRecorder.events.get(0).startsWith("move:0.0:0.0"),
                "fallback pointer not 0,0");
        check("mouse:0:true".equals(fallbackRecorder.events.get(1)), "fallback left down");
    }

    public static void main(String[] args) {
        testDefaultKeys();
        testInjectionAndRelease();
        testPointerHelpers();
        testTouchUpdatesVirtualPointer();
        testClickWithoutPhysicalMouse();
        if (failures != 0) {
            System.err.println(failures + " check(s) failed");
            System.exit(1);
        }
        System.out.println("MkxpInputSinkTest: all checks passed");
    }
}
