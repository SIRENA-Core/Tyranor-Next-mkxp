// Fault-injection / state-machine tests for the pause and exit handshake.
// The production SyncPoint/EventThread implementation from src/eventthread.cpp
// is linked into this test (with host SDL/AL stubs) so the concurrency paths
// are exercised for real:
//  - startup before RGSS reaches a sync point -> bounded wait -> Deferred;
//  - rqTerm/rqTermAck while waiting -> immediate Aborted and locks released;
//  - error message box keeps the event thread responsive (Deferred);
//  - resume after Deferred wakes the RGSS thread;
//  - SyncPoint lost-wakeup race between unlock and waitForUnlock;
//  - EventThread pause/resume from the SDL filter (UI thread) concurrently
//    with REQUEST_PAUSE/RESUME on the event loop, and event-filter cleanup
//    before process() returns.

#include "util/pause-gate.h"
#include "eventthread.h"
#include "host_sdl_stub.h"

#include <SDL.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <unistd.h>

namespace {

int g_failures = 0;

#define CHECK(cond)                                                            \
    do {                                                                       \
        if (!(cond)) {                                                         \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++g_failures;                                                      \
        }                                                                      \
    } while (0)

using mkxp_pause::HaltOutcome;
using mkxp_pause::HaltPolicy;

bool waitForFlag(const std::atomic<bool> &flag, int timeoutMs)
{
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < deadline) {
        if (flag.load())
            return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return flag.load();
}

void testNormalPause()
{
    CHECK(!HaltPolicy::abortBeforeWait(false, false));
    const HaltOutcome outcome = HaltPolicy::afterWait(true, false, false);
    CHECK(outcome == HaltOutcome::Halted);
    CHECK(HaltPolicy::shouldKeepAudioPaused(outcome));
}

void testStartupTimeoutDeferred()
{
    // RGSS thread has not reached checkSyncLock (startup/GL init).
    const HaltOutcome outcome = HaltPolicy::afterWait(false, false, false);
    CHECK(outcome == HaltOutcome::Deferred);
    CHECK(HaltPolicy::shouldKeepAudioPaused(outcome));
    // Event thread is free to process SDL_QUIT; exit resumes the parked RGSS.
}

void testExitDuringWaitAborted()
{
    CHECK(HaltPolicy::abortBeforeWait(true, false));
    CHECK(HaltPolicy::abortBeforeWait(false, true));
    const HaltOutcome outcome = HaltPolicy::afterWait(false, true, false);
    CHECK(outcome == HaltOutcome::Aborted);
    CHECK(!HaltPolicy::shouldKeepAudioPaused(outcome));
    // A late reply from RGSS after abort still means it was parked; no harm.
    CHECK(HaltPolicy::afterWait(true, true, false) == HaltOutcome::Halted);
}

void testErrorMessageBoxDeferred()
{
    // RGSS is blocked in showMsg() waiting for the event thread message box;
    // pause must not wait forever, and exit must still be processable.
    const HaltOutcome outcome = HaltPolicy::afterWait(false, false, false);
    CHECK(outcome == HaltOutcome::Deferred);
    CHECK(HaltPolicy::afterWait(false, false, true) == HaltOutcome::Aborted);
}

void testSequence()
{
    bool mainSyncLocked = false;
    bool paused = false;
    bool rqTerm = false;
    bool rqTermAck = false;

    // Pause during startup: deferred, mainSync remains locked.
    if (!HaltPolicy::abortBeforeWait(rqTerm, rqTermAck)) {
        paused = true;
        const HaltOutcome outcome = HaltPolicy::afterWait(false, rqTerm, rqTermAck);
        if (outcome == HaltOutcome::Deferred)
            mainSyncLocked = true;
        CHECK(outcome == HaltOutcome::Deferred);
    }
    CHECK(paused && mainSyncLocked);

    // RGSS reaches its first sync point and waits on mainSync.
    // Resume clears mainSync so it continues.
    mainSyncLocked = false;
    paused = false;

    // Pause while RGSS is parked: Halted.
    if (!HaltPolicy::abortBeforeWait(rqTerm, rqTermAck)) {
        paused = true;
        const HaltOutcome outcome = HaltPolicy::afterWait(true, rqTerm, rqTermAck);
        CHECK(outcome == HaltOutcome::Halted);
        if (outcome == HaltOutcome::Halted)
            mainSyncLocked = true;
    }
    CHECK(paused && mainSyncLocked);

    // Exit while paused: rqTerm is set, resume unlocks mainSync, RGSS exits.
    rqTerm = true;
    rqTermAck = true;
    mainSyncLocked = false;
    paused = false;
    CHECK(HaltPolicy::abortBeforeWait(rqTerm, rqTermAck));
}

void testSyncPointAbortFlags()
{
    SyncPoint sp;
    AtomicFlag rqTerm;
    AtomicFlag rqTermAck;
    rqTerm.set();
    CHECK(sp.haltThreads(rqTerm, rqTermAck, 1000) == SyncPoint::HaltOutcome::Aborted);
    CHECK(!sp.mainSyncLocked());

    SyncPoint sp2;
    AtomicFlag term2;
    AtomicFlag ack2;
    ack2.set();
    CHECK(sp2.haltThreads(term2, ack2, 1000) == SyncPoint::HaltOutcome::Aborted);
    CHECK(!sp2.mainSyncLocked());
}

void testSyncPointHaltAndResume()
{
    hostSdlSetCondWaitDelayMs(0);
    SyncPoint sp;
    AtomicFlag rqTerm;
    AtomicFlag rqTermAck;
    std::atomic<bool> stop{false};
    std::atomic<int> frames{0};
    std::thread rgss([&] {
        while (!stop.load()) {
            sp.waitMainSync();
            frames.fetch_add(1);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    });
    const SyncPoint::HaltOutcome outcome = sp.haltThreads(rqTerm, rqTermAck, 2000);
    CHECK(outcome == SyncPoint::HaltOutcome::Halted);
    CHECK(sp.mainSyncLocked());
    // A second halt while mainSync is already locked reports Halted immediately.
    CHECK(sp.haltThreads(rqTerm, rqTermAck, 10) == SyncPoint::HaltOutcome::Halted);
    sp.resumeThreads();
    CHECK(!sp.mainSyncLocked());
    const int before = frames.load();
    for (int i = 0; i < 500 && frames.load() <= before; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    CHECK(frames.load() > before);
    stop.store(true);
    sp.resumeThreads();
    rgss.join();
}

void testSyncPointTimeoutThenResume()
{
    hostSdlSetCondWaitDelayMs(0);
    SyncPoint sp;
    AtomicFlag rqTerm;
    AtomicFlag rqTermAck;
    // No RGSS waiter yet: bounded wait returns Deferred and keeps mainSync locked.
    CHECK(sp.haltThreads(rqTerm, rqTermAck, 20) == SyncPoint::HaltOutcome::Deferred);
    CHECK(sp.mainSyncLocked());
    std::atomic<bool> done{false};
    std::thread waiter([&] {
        sp.waitMainSync();
        done.store(true);
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    sp.resumeThreads();
    CHECK(waitForFlag(done, 1000));
    waiter.join();
    CHECK(!sp.mainSyncLocked());
}

void testWaitForUnlockLostWakeupRace()
{
    // Hold mainSync's mutex across a widened CondWait scheduling window. With
    // the old unlocked clear/signal, resumeThreads() signals while the waiter
    // has checked locked=true but has not entered CondWait -> lost wakeup.
    // With unlock() clearing/signaling under mut, resumeThreads blocks until
    // the waiter is actually waiting and the wakeup is delivered.
    hostSdlSetCondWaitDelayMs(20);
    for (int iter = 0; iter < 20; ++iter) {
        SyncPoint sp;
        AtomicFlag rqTerm;
        AtomicFlag rqTermAck;
        CHECK(sp.haltThreads(rqTerm, rqTermAck, 0) == SyncPoint::HaltOutcome::Deferred);
        CHECK(sp.mainSyncLocked());
        std::atomic<bool> started{false};
        std::atomic<bool> done{false};
        std::thread waiter([&] {
            started.store(true);
            sp.waitMainSync();
            done.store(true);
        });
        while (!started.load())
            std::this_thread::yield();
        std::this_thread::sleep_for(std::chrono::milliseconds(3));
        sp.resumeThreads();
        const bool ok = waitForFlag(done, 1500);
        CHECK(ok);
        if (!ok) {
            std::fprintf(stderr, "waitForUnlock lost wakeup at iter %d\n", iter);
            std::_Exit(1);
        }
        waiter.join();
        CHECK(!sp.mainSyncLocked());
    }
    hostSdlSetCondWaitDelayMs(0);
}

void testEventThreadPauseResumeConcurrency()
{
    hostSdlResetState();
    hostSdlSetCondWaitDelayMs(0);
    EventThread ethread;
    Config conf;
    RGSSThreadData rtData(&ethread, "mkxp-test", nullptr, nullptr, 60, 1, conf, nullptr);

    std::atomic<bool> stop{false};
    std::atomic<int> frames{0};
    std::thread rgss([&] {
        while (!stop.load()) {
            rtData.syncPoint.waitMainSync();
            frames.fetch_add(1);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    });

    std::thread eventLoop([&] { ethread.process(rtData); });
    bool filterInstalled = false;
    for (int i = 0; i < 1000; ++i) {
        if (hostSdlFilterInstalled()) {
            filterInstalled = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(filterInstalled);

    // Drive pause/resume from both paths at once: SDL_PushEvent runs the SDL
    // filter on this UI-like thread, while requestPause/requestResume queue
    // user events handled by the event loop.
    std::thread uiDriver([&] {
        for (int i = 0; i < 10; ++i) {
            SDL_Event pauseEvent;
            std::memset(&pauseEvent, 0, sizeof(pauseEvent));
            pauseEvent.type = SDL_APP_WILLENTERBACKGROUND;
            SDL_PushEvent(&pauseEvent);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            SDL_Event resumeEvent;
            std::memset(&resumeEvent, 0, sizeof(resumeEvent));
            resumeEvent.type = SDL_APP_DIDENTERFOREGROUND;
            SDL_PushEvent(&resumeEvent);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    });
    std::thread requestDriver([&] {
        for (int i = 0; i < 10; ++i) {
            ethread.requestPause();
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            ethread.requestResume();
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    });
    uiDriver.join();
    requestDriver.join();

    // Final resume through both paths; the queued user resume is processed
    // after any earlier pause events because the event queue is FIFO.
    SDL_Event finalResume;
    std::memset(&finalResume, 0, sizeof(finalResume));
    finalResume.type = SDL_APP_DIDENTERFOREGROUND;
    SDL_PushEvent(&finalResume);
    ethread.requestResume();

    bool unlocked = false;
    for (int i = 0; i < 3000; ++i) {
        if (!rtData.syncPoint.mainSyncLocked()) {
            unlocked = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(unlocked);
    const int before = frames.load();
    bool advanced = false;
    for (int i = 0; i < 3000; ++i) {
        if (frames.load() > before) {
            advanced = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(advanced);
    CHECK(hostSdlAudioPauseCount() > 0);
    CHECK(hostSdlAudioPauseCount() == hostSdlAudioResumeCount());

    // Terminate the event loop; process() must clear the filter pointing at
    // the stack rtData before returning.
    SDL_Event quitEvent;
    std::memset(&quitEvent, 0, sizeof(quitEvent));
    quitEvent.type = SDL_QUIT;
    SDL_PushEvent(&quitEvent);
    eventLoop.join();
    CHECK(!hostSdlFilterInstalled());
    const int filterCalls = hostSdlFilterCalls();
    SDL_Event lateEvent;
    std::memset(&lateEvent, 0, sizeof(lateEvent));
    lateEvent.type = SDL_APP_WILLENTERBACKGROUND;
    SDL_PushEvent(&lateEvent);
    CHECK(hostSdlFilterCalls() == filterCalls);

    stop.store(true);
    rtData.syncPoint.resumeThreads();
    rgss.join();
    hostSdlResetState();
}

} // namespace

int main()
{
    alarm(90);
    testNormalPause();
    testStartupTimeoutDeferred();
    testExitDuringWaitAborted();
    testErrorMessageBoxDeferred();
    testSequence();
    testSyncPointAbortFlags();
    testSyncPointHaltAndResume();
    testSyncPointTimeoutThenResume();
    testWaitForUnlockLostWakeupRace();
    testEventThreadPauseResumeConcurrency();
    if (g_failures != 0) {
        std::fprintf(stderr, "%d check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("mkxp_pause_state_test: all checks passed\n");
    return 0;
}
