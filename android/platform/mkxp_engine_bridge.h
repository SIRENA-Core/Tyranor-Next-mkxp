/*
 * mkxp_engine_bridge.h
 *
 * Native engine controller used by the JNI layer and by host-side tests.
 * It owns the worker thread that runs mkxp_android_run_engine(), translates
 * lifecycle/input calls into the engine control channel, and filters every
 * engine callback through SessionGate before delivering it to Java.
 *
 * This file intentionally has no JNI or SDL dependency; the Android-specific
 * entry point (mkxp_android_run_engine) is declared here and implemented in
 * mkxp_engine_entry.cpp (which depends on the M0 SDL2/Ruby/OpenAL build).
 */

#ifndef MKXP_ENGINE_BRIDGE_H
#define MKXP_ENGINE_BRIDGE_H

#include "mkxp_host_contract.h"

#include <atomic>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

namespace mkxp_host {

struct EngineCallbacks {
    /* Returns true when the gate accepted the first frame. */
    std::function<bool(const std::string &, uint64_t)> onFirstFrame;
    std::function<void(const std::string &, uint64_t, ErrorCode, const char *)> onError;
    std::function<void(const std::string &, uint64_t, ExitReason, int)> onExit;
    std::function<int(const std::string &, const char *title, const char *message, int flags)> onMessageBox;
};

struct EngineRunRequest {
    LaunchRequest launch;
    std::string sanitizedConfigJson;
    void *nativeWindow = nullptr;
    uint64_t surfaceGeneration = 0;
    int width = 0;
    int height = 0;
};

struct EngineControl {
    void *context = nullptr;
    void (*requestPause)(void *context) = nullptr;
    void (*requestResume)(void *context) = nullptr;
    void (*requestExit)(void *context) = nullptr;
    bool (*sendKey)(void *context, int scancode, bool down) = nullptr;
    bool (*sendTouch)(void *context, int phase, float x, float y) = nullptr;
    bool (*sendMouseButton)(void *context, int button, bool down) = nullptr;
    bool (*sendMouseMove)(void *context, float x, float y) = nullptr;
    void (*setSurface)(void *context, void *nativeWindow, uint64_t generation,
                       int width, int height) = nullptr;
};

/*
 * Bidirectional control channel. Engine entry publishes its control table
 * once the SDL event thread exists and revokes it before destroying the
 * engine objects. Lifecycle/input calls made before publication are latched
 * (pause/exit/surface) and consumed by the engine entry.
 */
class EngineControlChannel {
public:
    void publish(void *context, const EngineControl &control);
    void revoke();
    bool hasControl() const;

    bool pause();
    bool resume();
    bool requestExit();
    bool sendKey(int scancode, bool down);
    bool sendTouch(int phase, float x, float y);
    bool sendMouseButton(int button, bool down);
    bool sendMouseMove(float x, float y);
    void setSurface(void *nativeWindow, uint64_t generation, int width, int height);

    bool takePendingPause();
    bool takePendingExit();
    bool takePendingSurface(void **nativeWindow, uint64_t *generation, int *width, int *height);

private:
    mutable std::mutex mutex_;
    bool hasControl_ = false;
    EngineControl control_ = {};
    bool pendingPause_ = false;
    bool pendingExit_ = false;
    bool pendingSurface_ = false;
    void *pendingWindow_ = nullptr;
    uint64_t pendingGeneration_ = 0;
    int pendingWidth_ = 0;
    int pendingHeight_ = 0;
};

/*
 * Engine entry implemented in mkxp_engine_entry.cpp.
 * Returns the process-style exit status (0 for a normal script end).
 * It must report typed errors/exits through callbacks before returning; the
 * controller synthesizes a missing exit callback as a safeguard.
 */
int mkxp_android_run_engine(const EngineRunRequest &request,
                            const EngineCallbacks &callbacks,
                            EngineControlChannel &control);

class EngineController {
public:
    using EngineEntry = int (*)(const EngineRunRequest &, const EngineCallbacks &,
                                EngineControlChannel &);

    explicit EngineController(SessionGate &gate, EngineCallbacks callbacks,
                              EngineEntry entry = nullptr);
    ~EngineController();

    EngineController(const EngineController &) = delete;
    EngineController &operator=(const EngineController &) = delete;

    ErrorCode prepare(const LaunchRequest &request, const std::string &sanitizedConfigJson,
                      std::string *detail = nullptr);
    /* Legacy worker-thread start used by host-side tests; requires a surface. */
    bool start();
    /*
     * SDLActivity start path: SDL_main runs the engine synchronously on the
     * SDLMain thread. markStarted() validates the prepared session + surface
     * and moves the gate to Running; runOnCallingThread() then executes the
     * entry and reports exit. Both are idempotent for the prepared session.
     */
    bool markStarted();
    int runOnCallingThread();
    bool attachSurface(uint64_t generation, void *nativeWindow, int width, int height);
    bool detachSurface(uint64_t generation);
    bool pause();
    bool resume();
    bool requestExit();
    bool sendKey(int scancode, bool down);
    bool sendTouch(int phase, float x, float y);
    bool sendMouseButton(int button, bool down);
    bool sendMouseMove(float x, float y);
    bool isWorkerRunning() const;
    bool waitForExit(int timeoutMs);

    /*
     * Marks the session destroyed (late callbacks are dropped), requests engine
     * exit and waits up to timeoutMs for the worker to finish. Returns true when
     * the worker thread was joined. On timeout the worker is intentionally left
     * alive (the host process is expected to terminate); the controller must not
     * be destroyed in that case.
     */
    bool destroy(int timeoutMs = 5000);
    bool workerJoined() const;

private:
    void workerMain();
    int runEntry();
    void synthesizeMissingExit(int entryStatus);
    EngineRunRequest currentRunRequest();

    SessionGate &gate_;
    EngineCallbacks callbacks_;
    EngineEntry entry_;
    EngineControlChannel control_;

    mutable std::mutex stateMutex_;
    std::condition_variable stateCv_;
    bool prepared_ = false;
    bool started_ = false;
    bool entryRunning_ = false;
    bool workerRunning_ = false;
    bool finished_ = false;
    bool joined_ = false;
    bool destroyed_ = false;
    bool entryConsumed_ = false;
    LaunchRequest request_;
    std::string sanitizedConfigJson_;
    void *currentWindow_ = nullptr;
    uint64_t currentGeneration_ = 0;
    int currentWidth_ = 0;
    int currentHeight_ = 0;
    std::thread worker_;
};

} // namespace mkxp_host

#endif // MKXP_ENGINE_BRIDGE_H
