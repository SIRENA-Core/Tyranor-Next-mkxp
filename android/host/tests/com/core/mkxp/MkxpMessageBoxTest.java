package com.core.mkxp;

import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;

/** JVM concurrency regression for MkxpMessageBox show/close/destroy races. */
public final class MkxpMessageBoxTest {
    private static int failures;

    private static void check(boolean condition, String label) {
        if (!condition) {
            failures++;
            System.err.println("FAIL: " + label);
        }
    }

    private static final class FakeDelegate implements MkxpMessageBox.Delegate {
        final CountDownLatch entered = new CountDownLatch(1);
        final CountDownLatch release = new CountDownLatch(1);
        final CountDownLatch closed = new CountDownLatch(1);
        volatile int shows;
        volatile int closes;
        volatile int releaseOnCloseCall = 1;

        @Override public int show(String title, String message, int[] flags, int[] ids,
                                  String[] labels, boolean allowSingleButtonCancel,
                                  int failureResult) {
            shows++;
            entered.countDown();
            try {
                if (!release.await(5, TimeUnit.SECONDS)) return -2;
            } catch (InterruptedException e) {
                Thread.currentThread().interrupt();
                return -3;
            }
            return 7;
        }

        @Override public void close() {
            closes++;
            if (closes >= releaseOnCloseCall) release.countDown();
            closed.countDown();
        }
    }

    private static void testDestroyUnblocksShow() throws Exception {
        FakeDelegate delegate = new FakeDelegate();
        MkxpMessageBox box = new MkxpMessageBox(delegate);
        final int[] result = {-99};
        Thread nativeThread = new Thread(() -> {
            result[0] = box.show("t", "m", new int[] {3}, new int[] {0},
                    new String[] {"OK"}, false, -1);
        }, "native-show");
        nativeThread.start();
        check(delegate.entered.await(2, TimeUnit.SECONDS), "show entered delegate");
        check(!box.isIdle(), "show active");
        box.destroy();
        check(box.isDestroyed(), "destroyed flag");
        check(delegate.closed.await(2, TimeUnit.SECONDS), "delegate closed");
        nativeThread.join(2000);
        check(!nativeThread.isAlive(), "native thread released");
        check(result[0] == 7 || result[0] == -1, "show result delivered once");
        check(box.awaitIdle(1000), "idle after destroy");
        // Later show calls are rejected immediately without touching delegate.
        check(box.show("t", "m", new int[] {3}, new int[] {0}, new String[] {"OK"},
                false, -1) == -1, "show after destroy");
        check(delegate.shows == 1, "delegate show count");
    }

    private static void testCloseBeforeShow() {
        FakeDelegate delegate = new FakeDelegate();
        MkxpMessageBox box = new MkxpMessageBox(delegate);
        box.close();
        check(box.isClosed(), "closed");
        check(box.show("t", "m", new int[] {3}, new int[] {0}, new String[] {"OK"},
                false, -1) == -1, "show after close");
        check(delegate.shows == 0, "no delegate show after close");
    }

    private static void testConcurrentShowOnlyOneEnters() throws Exception {
        final FakeDelegate delegate = new FakeDelegate();
        final MkxpMessageBox box = new MkxpMessageBox(delegate);
        final CountDownLatch start = new CountDownLatch(1);
        final List<Integer> results = new ArrayList<>();
        final Object resultLock = new Object();
        Thread a = new Thread(() -> {
            try { start.await(); } catch (InterruptedException ignored) {}
            int r = box.show("t", "m", new int[] {3}, new int[] {0}, new String[] {"OK"},
                    false, -1);
            synchronized (resultLock) { results.add(r); }
        });
        Thread b = new Thread(() -> {
            try { start.await(); } catch (InterruptedException ignored) {}
            int r = box.show("t", "m", new int[] {3}, new int[] {0}, new String[] {"OK"},
                    false, -1);
            synchronized (resultLock) { results.add(r); }
        });
        a.start();
        b.start();
        start.countDown();
        check(delegate.entered.await(2, TimeUnit.SECONDS), "first show entered");
        // Give the second show time to observe activeShows and return -1.
        Thread.sleep(50);
        check(delegate.shows == 1, "only one delegate show");
        box.destroy();
        a.join(2000);
        b.join(2000);
        check(results.size() == 2, "both threads returned");
        check(results.contains(-1), "second show rejected");
    }

    private static void testCloseWaitsForInFlightShow() throws Exception {
        FakeDelegate delegate = new FakeDelegate();
        delegate.releaseOnCloseCall = 2; // first close happens before show is released
        MkxpMessageBox box = new MkxpMessageBox(delegate);
        final int[] result = {-99};
        Thread nativeThread = new Thread(() -> {
            result[0] = box.show("t", "m", new int[] {3}, new int[] {0},
                    new String[] {"OK"}, false, -1);
        }, "native-show-close-wait");
        nativeThread.start();
        check(delegate.entered.await(2, TimeUnit.SECONDS), "show entered before close");
        box.close();
        check(box.isIdle(), "close waits until in-flight show finishes");
        check(delegate.closes >= 2, "close retried after show entered delegate");
        check(delegate.shows == 1, "delegate show called once");
        nativeThread.join(2000);
        check(!nativeThread.isAlive(), "show thread finished after close");
        check(result[0] == 7 || result[0] == -1, "show result delivered");
    }

    private static void testCloseDuringShowEntryWindow() throws Exception {
        final FakeDelegate delegate = new FakeDelegate();
        final CountDownLatch enteredWindow = new CountDownLatch(1);
        final CountDownLatch closedLatch = new CountDownLatch(1);
        MkxpMessageBox box = new MkxpMessageBox(delegate, () -> {
            enteredWindow.countDown();
            try {
                closedLatch.await(2, TimeUnit.SECONDS);
            } catch (InterruptedException e) {
                Thread.currentThread().interrupt();
            }
        });
        final int[] result = {-99};
        Thread nativeThread = new Thread(() -> {
            result[0] = box.show("t", "m", new int[] {3}, new int[] {0},
                    new String[] {"OK"}, false, -1);
        }, "native-show-entry-window");
        nativeThread.start();
        check(enteredWindow.await(2, TimeUnit.SECONDS), "show reached entry window");
        box.close();
        check(delegate.closed.await(2, TimeUnit.SECONDS), "delegate closed");
        nativeThread.join(2000);
        check(!nativeThread.isAlive(), "show thread aborted");
        check(result[0] == -1, "late show returned -1");
        check(delegate.shows == 0, "delegate.show not called after close");
        check(box.isClosed() && box.isIdle(), "box closed and idle");
    }

    private static void testDestroyDuringShowEntryWindow() throws Exception {
        final FakeDelegate delegate = new FakeDelegate();
        final CountDownLatch enteredWindow = new CountDownLatch(1);
        final CountDownLatch closedLatch = new CountDownLatch(1);
        MkxpMessageBox box = new MkxpMessageBox(delegate, () -> {
            enteredWindow.countDown();
            try {
                closedLatch.await(2, TimeUnit.SECONDS);
            } catch (InterruptedException e) {
                Thread.currentThread().interrupt();
            }
        });
        final int[] result = {-99};
        Thread nativeThread = new Thread(() -> {
            result[0] = box.show("t", "m", new int[] {3}, new int[] {0},
                    new String[] {"OK"}, false, -1);
        }, "native-show-destroy-window");
        nativeThread.start();
        check(enteredWindow.await(2, TimeUnit.SECONDS), "show reached destroy window");
        box.destroy();
        check(delegate.closed.await(2, TimeUnit.SECONDS), "delegate closed on destroy");
        nativeThread.join(2000);
        check(!nativeThread.isAlive(), "show thread aborted on destroy");
        check(result[0] == -1, "show rejected on destroy");
        check(delegate.shows == 0, "no delegate.show after destroy");
        check(box.isDestroyed() && box.isIdle(), "box destroyed and idle");
    }

    public static void main(String[] args) throws Exception {
        testDestroyUnblocksShow();
        testCloseBeforeShow();
        testConcurrentShowOnlyOneEnters();
        testCloseWaitsForInFlightShow();
        testCloseDuringShowEntryWindow();
        testDestroyDuringShowEntryWindow();
        if (failures != 0) {
            System.err.println(failures + " check(s) failed");
            System.exit(1);
        }
        System.out.println("MkxpMessageBoxTest: all checks passed");
    }
}
