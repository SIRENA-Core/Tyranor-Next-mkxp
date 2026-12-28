// Host-side regression tests for EngineController / EngineControlChannel using
// a fake engine entry (no SDL/Ruby/OpenGL dependency).

#include "mkxp_engine_bridge.h"

#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace mkxp_host;

// Test-only fallback; the real entry lives in mkxp_engine_entry.cpp (M0 deps).
namespace mkxp_host {
int mkxp_android_run_engine(const EngineRunRequest &, const EngineCallbacks &,
                            EngineControlChannel &)
{
    return static_cast<int>(ENGINE_NATIVE_RUNTIME_ERROR);
}
} // namespace mkxp_host

namespace {

int g_failures = 0;

#define CHECK(cond)                                                            \
    do {                                                                       \
        if (!(cond)) {                                                         \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++g_failures;                                                      \
        }                                                                      \
    } while (0)

std::string tempRoot;

std::string makeDir(const std::string &relative)
{
    const std::string path = tempRoot + "/" + relative;
    ::mkdir(path.c_str(), 0755);
    return path;
}

LaunchRequest validRequest()
{
    LaunchRequest request;
    request.sessionId = "bridge-session-0123456789";
    request.gameRoot = makeDir("game");
    request.overlayRoot = makeDir("overlay");
    request.runtimeRoot = makeDir("runtime");
    request.rgssMode = RGSS3;
    request.managedConfigJson = "{}";
    request.windowTitle = "Bridge Test";
    request.width = 640;
    request.height = 480;
    return request;
}

struct FakeEngine {
    std::mutex mutex;
    std::condition_variable cv;
    bool allowPublish = true;
    bool exitRequested = false;
    bool paused = false;
    bool sawPendingPause = false;
    int lastKey = -1;
    bool lastKeyDown = false;
    void *surface = nullptr;
    uint64_t surfaceGeneration = 0;
    int surfaceWidth = 0;
    int surfaceHeight = 0;
    int messageBoxResult = -1;
    bool messageBoxCalled = false;
    bool releaseMessageBox = true;

    // Scenario switches
    bool skipExitCallback = false;
    bool emitError = false;
    int errorGeneration = 0;
    bool emitMessageBox = false;
    uint64_t firstFrameGeneration = 0; // 0 => request surfaceGeneration
    bool emitFirstFrame = true;
    bool emitWrongGenerationFirst = false;
    bool emitLateFirstFrameAfterMessageBox = false;

    uint64_t requestGeneration = 0;
};

FakeEngine *g_fake = nullptr;

void fakeRequestPause(void *ctx)
{
    FakeEngine *fake = static_cast<FakeEngine *>(ctx);
    std::lock_guard<std::mutex> lock(fake->mutex);
    fake->paused = true;
}

void fakeRequestResume(void *ctx)
{
    FakeEngine *fake = static_cast<FakeEngine *>(ctx);
    std::lock_guard<std::mutex> lock(fake->mutex);
    fake->paused = false;
}

void fakeRequestExit(void *ctx)
{
    FakeEngine *fake = static_cast<FakeEngine *>(ctx);
    std::lock_guard<std::mutex> lock(fake->mutex);
    fake->exitRequested = true;
    fake->cv.notify_all();
}

bool fakeSendKey(void *ctx, int scancode, bool down)
{
    FakeEngine *fake = static_cast<FakeEngine *>(ctx);
    std::lock_guard<std::mutex> lock(fake->mutex);
    fake->lastKey = scancode;
    fake->lastKeyDown = down;
    return true;
}

bool fakeSendTouch(void *, int, float, float) { return true; }
bool fakeSendMouseButton(void *, int, bool) { return true; }
bool fakeSendMouseMove(void *, float, float) { return true; }

void fakeSetSurface(void *ctx, void *window, uint64_t generation, int width, int height)
{
    FakeEngine *fake = static_cast<FakeEngine *>(ctx);
    std::lock_guard<std::mutex> lock(fake->mutex);
    fake->surface = window;
    fake->surfaceGeneration = generation;
    fake->surfaceWidth = width;
    fake->surfaceHeight = height;
}

int fakeEntry(const EngineRunRequest &request, const EngineCallbacks &callbacks,
              EngineControlChannel &control)
{
    FakeEngine *fake = g_fake;
    {
        std::unique_lock<std::mutex> lock(fake->mutex);
        fake->requestGeneration = request.surfaceGeneration;
        fake->cv.wait(lock, [fake] { return fake->allowPublish; });
    }

    EngineControl table;
    table.context = fake;
    table.requestPause = fakeRequestPause;
    table.requestResume = fakeRequestResume;
    table.requestExit = fakeRequestExit;
    table.sendKey = fakeSendKey;
    table.sendTouch = fakeSendTouch;
    table.sendMouseButton = fakeSendMouseButton;
    table.sendMouseMove = fakeSendMouseMove;
    table.setSurface = fakeSetSurface;
    control.publish(fake, table);

    {
        std::lock_guard<std::mutex> lock(fake->mutex);
        fake->sawPendingPause = control.takePendingPause();
        if (fake->sawPendingPause)
            fake->paused = true;
        if (control.takePendingExit())
            fake->exitRequested = true;
        void *pendingWindow = nullptr;
        uint64_t pendingGeneration = 0;
        int pendingWidth = 0;
        int pendingHeight = 0;
        if (control.takePendingSurface(&pendingWindow, &pendingGeneration, &pendingWidth,
                                       &pendingHeight)) {
            fake->surface = pendingWindow;
            fake->surfaceGeneration = pendingGeneration;
            fake->surfaceWidth = pendingWidth;
            fake->surfaceHeight = pendingHeight;
        }
    }

    const std::string session = request.launch.sessionId;
    uint64_t gen = fake->requestGeneration;
    if (fake->emitFirstFrame) {
        if (fake->emitWrongGenerationFirst) {
            callbacks.onFirstFrame(session, gen + 99);
        }
        callbacks.onFirstFrame(session, gen);
        callbacks.onFirstFrame(session, gen); // duplicate must be dropped
    }
    if (fake->emitError) {
        callbacks.onError(session, fake->errorGeneration, ENGINE_SCRIPT_LOAD_FAILED,
                          "SCRIPT_LOAD");
    }
    if (fake->emitMessageBox) {
        fake->messageBoxCalled = true;
        {
            std::unique_lock<std::mutex> lock(fake->mutex);
            fake->cv.wait(lock, [fake] { return fake->releaseMessageBox; });
        }
        fake->messageBoxResult = callbacks.onMessageBox(session, "Title", "Body", 1);
        if (fake->emitLateFirstFrameAfterMessageBox)
            callbacks.onFirstFrame(session, gen);
    }

    {
        std::unique_lock<std::mutex> lock(fake->mutex);
        fake->cv.wait(lock, [fake] { return fake->exitRequested; });
    }
    uint64_t exitGeneration = 0;
    {
        std::lock_guard<std::mutex> lock(fake->mutex);
        exitGeneration = fake->surfaceGeneration;
    }
    if (!fake->skipExitCallback) {
        callbacks.onExit(session, exitGeneration, EXIT_USER_REQUESTED, 0);
    }
    return 0;
}

struct Delivered {
    std::mutex mutex;
    int firstFrames = 0;
    uint64_t lastFirstFrameGeneration = 0;
    std::vector<int> errors;
    std::vector<int> exitReasons;
    int lastMessageBoxFlags = 0;
};

EngineCallbacks makeCallbacks(Delivered &d)
{
    EngineCallbacks callbacks;
    callbacks.onFirstFrame = [&d](const std::string &, uint64_t generation) -> bool {
        std::lock_guard<std::mutex> lock(d.mutex);
        ++d.firstFrames;
        d.lastFirstFrameGeneration = generation;
        return true;
    };
    callbacks.onError = [&d](const std::string &, uint64_t, ErrorCode code, const char *) {
        std::lock_guard<std::mutex> lock(d.mutex);
        d.errors.push_back(static_cast<int>(code));
    };
    callbacks.onExit = [&d](const std::string &, uint64_t, ExitReason reason, int) {
        std::lock_guard<std::mutex> lock(d.mutex);
        d.exitReasons.push_back(static_cast<int>(reason));
    };
    callbacks.onMessageBox = [&d](const std::string &, const char *, const char *, int flags) {
        std::lock_guard<std::mutex> lock(d.mutex);
        d.lastMessageBoxFlags = flags;
        return 7;
    };
    return callbacks;
}

void testNormalLifecycle()
{
    SessionGate gate;
    Delivered delivered;
    FakeEngine fake;
    g_fake = &fake;
    EngineController controller(gate, makeCallbacks(delivered), &fakeEntry);

    LaunchRequest request = validRequest();
    std::string detail;
    CHECK(controller.prepare(request, "{}", &detail) == OK);
    CHECK(controller.attachSurface(1, reinterpret_cast<void *>(0x1000), 1280, 720));
    CHECK(controller.start());
    CHECK(!controller.start());

    CHECK(controller.waitForExit(2000) == false); // still running
    CHECK(controller.isWorkerRunning());

    // First frame accepted exactly once (fake emitted it twice).
    {
        std::lock_guard<std::mutex> lock(delivered.mutex);
        CHECK(delivered.firstFrames == 1);
        CHECK(delivered.lastFirstFrameGeneration == 1);
    }

    // Input forwarding.
    CHECK(controller.sendKey(42, true));
    {
        std::lock_guard<std::mutex> lock(fake.mutex);
        CHECK(fake.lastKey == 42);
        CHECK(fake.lastKeyDown);
        CHECK(fake.surfaceGeneration == 1);
        CHECK(fake.surfaceWidth == 1280);
    }

    // Pause / resume forwarded after publication.
    CHECK(controller.pause());
    CHECK(gate.state() == HostState::Paused);
    {
        std::lock_guard<std::mutex> lock(fake.mutex);
        CHECK(fake.paused);
    }
    CHECK(controller.resume());
    CHECK(gate.state() == HostState::Running);
    {
        std::lock_guard<std::mutex> lock(fake.mutex);
        CHECK(!fake.paused);
    }

    // Surface recreation.
    CHECK(!controller.attachSurface(1, reinterpret_cast<void *>(0x1001), 800, 600));
    CHECK(controller.detachSurface(1));
    CHECK(!controller.detachSurface(1));
    CHECK(controller.attachSurface(2, reinterpret_cast<void *>(0x2000), 1920, 1080));
    {
        std::lock_guard<std::mutex> lock(fake.mutex);
        CHECK(fake.surfaceGeneration == 2);
        CHECK(fake.surfaceWidth == 1920);
    }

    // Exit request reaches fake; exit callback delivered; destroy joins.
    CHECK(controller.requestExit());
    CHECK(controller.waitForExit(2000));
    CHECK(controller.destroy(2000));
    CHECK(controller.workerJoined());
    {
        std::lock_guard<std::mutex> lock(delivered.mutex);
        CHECK(delivered.exitReasons.size() == 1);
        CHECK(delivered.exitReasons[0] == static_cast<int>(EXIT_USER_REQUESTED));
        CHECK(delivered.errors.empty());
    }
}

void waitUntilFirstFrame(SessionGate &gate)
{
    for (int i = 0; i < 400; ++i) {
        if (gate.firstFrameDelivered())
            return;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}

void testStaleGenerationAndError()
{
    SessionGate gate;
    Delivered delivered;
    FakeEngine fake;
    fake.emitWrongGenerationFirst = true;
    fake.emitError = true;
    fake.errorGeneration = 99; // stale generation while gen 3 attached
    g_fake = &fake;
    EngineController controller(gate, makeCallbacks(delivered), &fakeEntry);
    CHECK(controller.prepare(validRequest(), "{}") == OK);
    CHECK(controller.attachSurface(3, reinterpret_cast<void *>(0x3000), 640, 480));
    CHECK(controller.start());
    waitUntilFirstFrame(gate);
    CHECK(controller.requestExit());
    CHECK(controller.waitForExit(2000));
    CHECK(controller.destroy(2000));
    {
        std::lock_guard<std::mutex> lock(delivered.mutex);
        CHECK(delivered.firstFrames == 1);
        CHECK(delivered.lastFirstFrameGeneration == 3);
        CHECK(delivered.errors.empty()); // stale generation error dropped
    }
}

void testMessageBoxAndPendingPause()
{
    SessionGate gate;
    Delivered delivered;
    FakeEngine fake;
    fake.emitMessageBox = true;
    fake.allowPublish = false;
    g_fake = &fake;
    EngineController controller(gate, makeCallbacks(delivered), &fakeEntry);
    CHECK(controller.prepare(validRequest(), "{}") == OK);
    CHECK(controller.attachSurface(1, reinterpret_cast<void *>(0x4000), 640, 480));
    CHECK(controller.start());
    CHECK(controller.pause()); // before publish: latched
    {
        std::lock_guard<std::mutex> lock(fake.mutex);
        fake.allowPublish = true;
        fake.cv.notify_all();
    }
    // Wait for message box callback to be invoked and return 7.
    for (int i = 0; i < 200; ++i) {
        {
            std::lock_guard<std::mutex> lock(fake.mutex);
            if (fake.messageBoxCalled && fake.messageBoxResult != -1)
                break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    {
        std::lock_guard<std::mutex> lock(fake.mutex);
        CHECK(fake.sawPendingPause);
        CHECK(fake.paused);
        CHECK(fake.messageBoxCalled);
        CHECK(fake.messageBoxResult == 7);
    }
    {
        std::lock_guard<std::mutex> lock(delivered.mutex);
        CHECK(delivered.lastMessageBoxFlags == 1);
    }
    CHECK(controller.resume());
    CHECK(controller.requestExit());
    CHECK(controller.waitForExit(2000));
    CHECK(controller.destroy(2000));
}

void testDestroyDropsLateCallbacks()
{
    SessionGate gate;
    Delivered delivered;
    FakeEngine fake;
    fake.emitFirstFrame = false;
    fake.emitMessageBox = true;
    fake.emitLateFirstFrameAfterMessageBox = true;
    fake.releaseMessageBox = false;
    g_fake = &fake;
    EngineController controller(gate, makeCallbacks(delivered), &fakeEntry);
    CHECK(controller.prepare(validRequest(), "{}") == OK);
    CHECK(controller.attachSurface(1, reinterpret_cast<void *>(0x5000), 640, 480));
    CHECK(controller.start());
    // Wait until the fake is blocked inside the message box callback.
    for (int i = 0; i < 200; ++i) {
        {
            std::lock_guard<std::mutex> lock(fake.mutex);
            if (fake.messageBoxCalled)
                break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    std::thread releaser([&fake] {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        std::lock_guard<std::mutex> lock(fake.mutex);
        fake.releaseMessageBox = true;
        fake.cv.notify_all();
    });
    CHECK(controller.destroy(3000));
    releaser.join();
    CHECK(controller.workerJoined());
    {
        std::lock_guard<std::mutex> lock(delivered.mutex);
        // destroy() marks the session destroyed before unblocking the worker:
        // late first frame / exit callbacks must not reach Java.
        CHECK(delivered.firstFrames == 0);
        CHECK(delivered.exitReasons.empty());
    }
}

void testSynthesizedExit()
{
    SessionGate gate;
    Delivered delivered;
    FakeEngine fake;
    fake.skipExitCallback = true;
    g_fake = &fake;
    EngineController controller(gate, makeCallbacks(delivered), &fakeEntry);
    CHECK(controller.prepare(validRequest(), "{}") == OK);
    CHECK(controller.attachSurface(1, reinterpret_cast<void *>(0x6000), 640, 480));
    CHECK(controller.start());
    waitUntilFirstFrame(gate);
    CHECK(controller.requestExit());
    CHECK(controller.waitForExit(2000));
    CHECK(controller.destroy(2000));
    {
        std::lock_guard<std::mutex> lock(delivered.mutex);
        CHECK(delivered.firstFrames == 1);
        CHECK(delivered.exitReasons.size() == 1);
        CHECK(delivered.exitReasons[0] == static_cast<int>(EXIT_NORMAL));
    }
}

void testChannelLatches()
{
    EngineControlChannel channel;
    CHECK(!channel.pause());
    CHECK(!channel.requestExit());
    CHECK(channel.takePendingPause());
    CHECK(!channel.takePendingPause());
    CHECK(channel.takePendingExit());
    CHECK(!channel.takePendingExit());
    channel.setSurface(reinterpret_cast<void *>(0x7000), 9, 100, 200);
    void *window = nullptr;
    uint64_t generation = 0;
    int width = 0;
    int height = 0;
    CHECK(channel.takePendingSurface(&window, &generation, &width, &height));
    CHECK(window == reinterpret_cast<void *>(0x7000));
    CHECK(generation == 9);
    CHECK(width == 100 && height == 200);
    CHECK(!channel.takePendingSurface(&window, &generation, &width, &height));
    CHECK(!channel.sendKey(1, true));
}

void testStartRequiresSurfaceAndFailedExit()
{
    SessionGate gate;
    Delivered delivered;
    FakeEngine fake;
    g_fake = &fake;
    EngineController controller(gate, makeCallbacks(delivered), &fakeEntry);
    CHECK(controller.prepare(validRequest(), "{}") == OK);
    // No surface attached: neither worker start nor markStarted may succeed.
    CHECK(!controller.start());
    CHECK(!controller.markStarted());
    CHECK(controller.attachSurface(1, reinterpret_cast<void *>(0x8000), 640, 480));
    CHECK(controller.markStarted());
    CHECK(controller.requestExit());
    CHECK(controller.destroy(2000));

    // Failed gate still allows requestExit.
    SessionGate failedGate;
    Delivered failedDelivered;
    FakeEngine failedFake;
    g_fake = &failedFake;
    EngineController failedController(failedGate, makeCallbacks(failedDelivered), &fakeEntry);
    CHECK(failedController.prepare(validRequest(), "{}") == OK);
    CHECK(failedController.attachSurface(1, reinterpret_cast<void *>(0x9000), 640, 480));
    CHECK(failedController.markStarted());
    CHECK(failedGate.notifyError(failedGate.sessionId(), 1, ENGINE_GL_INIT_FAILED,
                                 "GL_INIT") == CallbackResult::Accepted);
    CHECK(failedGate.state() == HostState::Failed);
    CHECK(failedController.requestExit());
    CHECK(failedController.destroy(2000));
}

int g_statusEntryValue = 0;
int statusEntry(const EngineRunRequest &, const EngineCallbacks &, EngineControlChannel &)
{
    return g_statusEntryValue;
}

void testEntryStatusMapping()
{
    struct Case { int status; ExitReason reason; int error; };
    const Case cases[] = {
        {static_cast<int>(ENGINE_GL_INIT_FAILED), EXIT_STARTUP_FAILED,
         static_cast<int>(ENGINE_GL_INIT_FAILED)},
        {static_cast<int>(ENGINE_AUDIO_INIT_FAILED), EXIT_STARTUP_FAILED,
         static_cast<int>(ENGINE_AUDIO_INIT_FAILED)},
        {static_cast<int>(ENGINE_NATIVE_RUNTIME_ERROR), EXIT_STARTUP_FAILED,
         static_cast<int>(ENGINE_NATIVE_RUNTIME_ERROR)},
        {static_cast<int>(ENGINE_SCRIPT_LOAD_FAILED), EXIT_STARTUP_FAILED,
         static_cast<int>(ENGINE_SCRIPT_LOAD_FAILED)},
        {static_cast<int>(ENGINE_SCRIPT_RUNTIME_ERROR), EXIT_SCRIPT_ERROR,
         static_cast<int>(ENGINE_SCRIPT_RUNTIME_ERROR)},
        {static_cast<int>(ENGINE_STUCK), EXIT_STUCK, static_cast<int>(ENGINE_STUCK)},
    };
    for (const Case &entry : cases) {
        SessionGate gate;
        Delivered delivered;
        g_statusEntryValue = entry.status;
        EngineController controller(gate, makeCallbacks(delivered), &statusEntry);
        CHECK(controller.prepare(validRequest(), "{}") == OK);
        CHECK(controller.attachSurface(1, reinterpret_cast<void *>(0x100), 640, 480));
        CHECK(controller.start());
        CHECK(controller.waitForExit(2000));
        CHECK(controller.destroy(2000));
        CHECK(delivered.errors.size() == 1);
        if (!delivered.errors.empty())
            CHECK(delivered.errors[0] == entry.error);
        CHECK(delivered.exitReasons.size() == 1);
        if (!delivered.exitReasons.empty())
            CHECK(delivered.exitReasons[0] == static_cast<int>(entry.reason));
    }
}

std::atomic<int> g_terminalEntryCalls{0};

void testDestroyTimeoutDoesNotJoin()
{
    SessionGate gate;
    Delivered delivered;
    FakeEngine fake;
    fake.emitFirstFrame = false;
    fake.allowPublish = true;
    g_fake = &fake;
    // Entry waits forever for exitRequested; destroy() requests exit, but this
    // entry ignores the control table and never returns until released.
    struct BlockingEntry {
        static int run(const EngineRunRequest &, const EngineCallbacks &,
                       EngineControlChannel &)
        {
            g_terminalEntryCalls.fetch_add(1);
            for (;;)
                std::this_thread::sleep_for(std::chrono::milliseconds(1000));
        }
    };
    g_terminalEntryCalls.store(0);
    EngineController *controller = new EngineController(gate, makeCallbacks(delivered),
                                                       &BlockingEntry::run);
    CHECK(controller->prepare(validRequest(), "{}") == OK);
    CHECK(controller->attachSurface(1, reinterpret_cast<void *>(0x200), 640, 480));
    CHECK(controller->start());
    for (int i = 0; i < 400 && g_terminalEntryCalls.load() == 0; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    CHECK(g_terminalEntryCalls.load() == 1);
    CHECK(!controller->destroy(50));
    CHECK(!controller->workerJoined());
    // Intentionally leak controller: the worker still references it, exactly
    // like the JNI timeout path that terminates the process instead.
}

int terminalGuardEntry(const EngineRunRequest &, const EngineCallbacks &,
                       EngineControlChannel &)
{
    g_terminalEntryCalls.fetch_add(1);
    return 0;
}

void testTerminalGateRejectsCallingThreadEntry()
{
    // Failed gate before SDLMain enters the engine: runOnCallingThread must
    // not start game code.
    {
        SessionGate gate;
        Delivered delivered;
        EngineController controller(gate, makeCallbacks(delivered), &terminalGuardEntry);
        CHECK(controller.prepare(validRequest(), "{}") == OK);
        CHECK(controller.attachSurface(1, reinterpret_cast<void *>(0xa000), 640, 480));
        CHECK(gate.notifyError(gate.sessionId(), 1, ENGINE_GL_INIT_FAILED, "GL_INIT") ==
              CallbackResult::Accepted);
        CHECK(gate.state() == HostState::Failed);
        g_terminalEntryCalls.store(0);
        CHECK(controller.runOnCallingThread() == static_cast<int>(ENGINE_ABORTED));
        CHECK(g_terminalEntryCalls.load() == 0);
        CHECK(controller.destroy(1000));
    }
    // Exiting gate (user exit requested before the entry ran).
    {
        SessionGate gate;
        Delivered delivered;
        EngineController controller(gate, makeCallbacks(delivered), &terminalGuardEntry);
        CHECK(controller.prepare(validRequest(), "{}") == OK);
        CHECK(controller.attachSurface(1, reinterpret_cast<void *>(0xa100), 640, 480));
        CHECK(controller.markStarted());
        CHECK(controller.requestExit());
        CHECK(gate.state() == HostState::Exiting);
        g_terminalEntryCalls.store(0);
        CHECK(controller.runOnCallingThread() == static_cast<int>(ENGINE_ABORTED));
        CHECK(g_terminalEntryCalls.load() == 0);
        CHECK(controller.destroy(1000));
    }
}

int noopCallingEntry(const EngineRunRequest &, const EngineCallbacks &,
                     EngineControlChannel &)
{
    return 0;
}

void testCallingThreadNormalPath()
{
    SessionGate gate;
    Delivered delivered;
    EngineController controller(gate, makeCallbacks(delivered), &noopCallingEntry);
    CHECK(controller.prepare(validRequest(), "{}") == OK);
    CHECK(controller.attachSurface(1, reinterpret_cast<void *>(0xa200), 640, 480));
    CHECK(controller.markStarted());
    CHECK(controller.runOnCallingThread() == 0);
    CHECK(controller.waitForExit(1000));
    CHECK(controller.destroy(1000));
    CHECK(delivered.exitReasons.size() == 1);
    if (!delivered.exitReasons.empty())
        CHECK(delivered.exitReasons[0] == static_cast<int>(EXIT_NORMAL));
}

void testDestructorDoesNotTerminateLiveWorker()
{
    // A worker that ignores exit would leave std::thread joinable; the
    // destructor's last-resort guard must detach instead of calling
    // std::terminate. (The production JNI path leaks the controller on timeout.)
    struct StuckEntry {
        static int run(const EngineRunRequest &, const EngineCallbacks &,
                       EngineControlChannel &)
        {
            g_terminalEntryCalls.fetch_add(1);
            for (;;)
                std::this_thread::sleep_for(std::chrono::milliseconds(1000));
        }
    };
    SessionGate gate;
    Delivered delivered;
    g_terminalEntryCalls.store(0);
    EngineController *controller = new EngineController(gate, makeCallbacks(delivered),
                                                       &StuckEntry::run);
    CHECK(controller->prepare(validRequest(), "{}") == OK);
    CHECK(controller->attachSurface(1, reinterpret_cast<void *>(0xa300), 640, 480));
    CHECK(controller->start());
    for (int i = 0; i < 400 && g_terminalEntryCalls.load() == 0; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    CHECK(g_terminalEntryCalls.load() == 1);
    CHECK(!controller->destroy(20));
    delete controller;
    CHECK(true);
}

} // namespace

int main()
{
    char templ[] = "/tmp/mkxp_engine_bridge_XXXXXX";
    char *created = ::mkdtemp(templ);
    if (created == nullptr) {
        std::fprintf(stderr, "mkdtemp failed\n");
        return 2;
    }
    tempRoot = created;
    makeDir("game");
    makeDir("overlay");
    makeDir("runtime");

    testNormalLifecycle();
    testStaleGenerationAndError();
    testMessageBoxAndPendingPause();
    testDestroyDropsLateCallbacks();
    testSynthesizedExit();
    testChannelLatches();
    testStartRequiresSurfaceAndFailedExit();
    testEntryStatusMapping();
    testDestroyTimeoutDoesNotJoin();
    testTerminalGateRejectsCallingThreadEntry();
    testCallingThreadNormalPath();
    testDestructorDoesNotTerminateLiveWorker();

    std::string cleanup = "rm -rf '" + tempRoot + "'";
    (void)std::system(cleanup.c_str());

    if (g_failures != 0) {
        std::fprintf(stderr, "%d check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("mkxp_engine_bridge_test: all checks passed\n");
    return 0;
}
