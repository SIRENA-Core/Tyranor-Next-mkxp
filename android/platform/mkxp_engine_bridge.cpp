#include "mkxp_engine_bridge.h"

#include <chrono>
#include <utility>

namespace mkxp_host {

namespace {

ExitReason exitReasonForEntryStatus(int status)
{
    if (status == 0)
        return EXIT_NORMAL;
    if (status == static_cast<int>(ENGINE_SCRIPT_LOAD_FAILED) ||
        status == static_cast<int>(ENGINE_RUBY_INIT_FAILED))
        return EXIT_STARTUP_FAILED;
    if (status == static_cast<int>(ENGINE_SCRIPT_RUNTIME_ERROR))
        return EXIT_SCRIPT_ERROR;
    if (status == static_cast<int>(ENGINE_STUCK))
        return EXIT_STUCK;
    return EXIT_STARTUP_FAILED;
}

} // namespace

void EngineControlChannel::publish(void *context, const EngineControl &control)
{
    std::lock_guard<std::mutex> lock(mutex_);
    control_ = control;
    control_.context = context;
    hasControl_ = true;
}

void EngineControlChannel::revoke()
{
    std::lock_guard<std::mutex> lock(mutex_);
    hasControl_ = false;
    control_ = EngineControl();
}

bool EngineControlChannel::hasControl() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return hasControl_;
}

bool EngineControlChannel::pause()
{
    std::lock_guard<std::mutex> lock(mutex_);
    pendingPause_ = true;
    if (hasControl_ && control_.requestPause != nullptr) {
        control_.requestPause(control_.context);
        return true;
    }
    return false;
}

bool EngineControlChannel::resume()
{
    std::lock_guard<std::mutex> lock(mutex_);
    pendingPause_ = false;
    if (hasControl_ && control_.requestResume != nullptr) {
        control_.requestResume(control_.context);
        return true;
    }
    return false;
}

bool EngineControlChannel::requestExit()
{
    std::lock_guard<std::mutex> lock(mutex_);
    pendingExit_ = true;
    if (hasControl_ && control_.requestExit != nullptr) {
        control_.requestExit(control_.context);
        return true;
    }
    return false;
}

bool EngineControlChannel::sendKey(int scancode, bool down)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (!hasControl_ || control_.sendKey == nullptr)
        return false;
    return control_.sendKey(control_.context, scancode, down);
}

bool EngineControlChannel::sendTouch(int phase, float x, float y)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (!hasControl_ || control_.sendTouch == nullptr)
        return false;
    return control_.sendTouch(control_.context, phase, x, y);
}

bool EngineControlChannel::sendMouseButton(int button, bool down)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (!hasControl_ || control_.sendMouseButton == nullptr)
        return false;
    return control_.sendMouseButton(control_.context, button, down);
}

bool EngineControlChannel::sendMouseMove(float x, float y)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (!hasControl_ || control_.sendMouseMove == nullptr)
        return false;
    return control_.sendMouseMove(control_.context, x, y);
}

void EngineControlChannel::setSurface(void *nativeWindow, uint64_t generation,
                                      int width, int height)
{
    std::lock_guard<std::mutex> lock(mutex_);
    pendingSurface_ = true;
    pendingWindow_ = nativeWindow;
    pendingGeneration_ = generation;
    pendingWidth_ = width;
    pendingHeight_ = height;
    if (hasControl_ && control_.setSurface != nullptr)
        control_.setSurface(control_.context, nativeWindow, generation, width, height);
}

bool EngineControlChannel::takePendingPause()
{
    std::lock_guard<std::mutex> lock(mutex_);
    const bool value = pendingPause_;
    pendingPause_ = false;
    return value;
}

bool EngineControlChannel::takePendingExit()
{
    std::lock_guard<std::mutex> lock(mutex_);
    const bool value = pendingExit_;
    pendingExit_ = false;
    return value;
}

bool EngineControlChannel::takePendingSurface(void **nativeWindow, uint64_t *generation,
                                              int *width, int *height)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (!pendingSurface_)
        return false;
    pendingSurface_ = false;
    if (nativeWindow)
        *nativeWindow = pendingWindow_;
    if (generation)
        *generation = pendingGeneration_;
    if (width)
        *width = pendingWidth_;
    if (height)
        *height = pendingHeight_;
    return true;
}

EngineController::EngineController(SessionGate &gate, EngineCallbacks callbacks,
                                   EngineEntry entry)
    : gate_(gate), callbacks_(std::move(callbacks)), entry_(entry)
{
    if (entry_ == nullptr)
        entry_ = &mkxp_android_run_engine;
}

EngineController::~EngineController()
{
    // Never detach a live worker in normal operation: it still references this
    // object. Callers must use destroy() and keep the controller leaked on
    // timeout (the JNI layer and the Activity process-exit path do that).
    // Still guard the destructor so a misused/early-destroyed controller cannot
    // leave a joinable std::thread and trigger std::terminate:
    //  - finished/joined workers are joined;
    //  - a live worker gets a short cooperative shutdown window, then is
    //    detached as a last resort to avoid process abort.
    if (!worker_.joinable())
        return;
    bool canJoin = false;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        canJoin = joined_ || finished_;
    }
    if (!canJoin) {
        gate_.markDestroyed();
        control_.requestExit();
        std::unique_lock<std::mutex> lock(stateMutex_);
        stateCv_.wait_for(lock, std::chrono::milliseconds(200),
                          [this] { return finished_; });
        canJoin = finished_;
    }
    if (!canJoin) {
        worker_.detach();
        return;
    }
    try {
        worker_.join();
    } catch (...) {
        if (worker_.joinable())
            worker_.detach();
    }
}

ErrorCode EngineController::prepare(const LaunchRequest &request,
                                    const std::string &sanitizedConfigJson,
                                    std::string *detail)
{
    std::lock_guard<std::mutex> lock(stateMutex_);
    if (prepared_)
        return SESSION_CONFLICT;
    if (sanitizedConfigJson.size() > 64 * 1024)
        return INVALID_CONFIG;
    const ErrorCode error = gate_.prepare(request, detail);
    if (error != OK)
        return error;
    request_ = request;
    sanitizedConfigJson_ = sanitizedConfigJson;
    prepared_ = true;
    return OK;
}

EngineRunRequest EngineController::currentRunRequest()
{
    std::lock_guard<std::mutex> lock(stateMutex_);
    EngineRunRequest run;
    run.launch = request_;
    run.sanitizedConfigJson = sanitizedConfigJson_;
    run.nativeWindow = currentWindow_;
    run.surfaceGeneration = currentGeneration_;
    run.width = currentWidth_;
    run.height = currentHeight_;
    return run;
}

bool EngineController::start()
{
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        if (!prepared_ || started_ || finished_ || destroyed_)
            return false;
        if (!gate_.hasSurface())
            return false;
        if (!gate_.markStarted())
            return false;
        started_ = true;
        workerRunning_ = true;
    }
    try {
        worker_ = std::thread(&EngineController::workerMain, this);
    } catch (...) {
        std::lock_guard<std::mutex> lock(stateMutex_);
        started_ = false;
        workerRunning_ = false;
        finished_ = true;
        return false;
    }
    return true;
}

bool EngineController::markStarted()
{
    std::lock_guard<std::mutex> lock(stateMutex_);
    if (!prepared_ || destroyed_)
        return false;
    if (entryConsumed_)
        return true;
    if (!gate_.hasSurface())
        return false;
    const HostState state = gate_.state();
    if (state == HostState::Running || state == HostState::Paused) {
        started_ = true;
        return true;
    }
    if (state != HostState::Prepared)
        return false;
    if (!gate_.markStarted())
        return false;
    started_ = true;
    return true;
}

int EngineController::runOnCallingThread()
{
    bool noSurface = false;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        if (!prepared_ || finished_ || entryConsumed_)
            return static_cast<int>(ENGINE_ABORTED);
        entryConsumed_ = true;
        if (destroyed_) {
            finished_ = true;
            stateCv_.notify_all();
            return static_cast<int>(ENGINE_ABORTED);
        }
        /* Terminal gate guard: never start game code after the session gate
         * has already failed/exited/been destroyed or is exiting. */
        const HostState gateState = gate_.state();
        if (gateState != HostState::Prepared && gateState != HostState::Running &&
            gateState != HostState::Paused) {
            finished_ = true;
            stateCv_.notify_all();
            return static_cast<int>(ENGINE_ABORTED);
        }
        if (!gate_.hasSurface()) {
            noSurface = true;
            entryRunning_ = true;
        } else {
            if (gateState == HostState::Prepared && !gate_.markStarted()) {
                finished_ = true;
                stateCv_.notify_all();
                return static_cast<int>(ENGINE_ABORTED);
            }
            started_ = true;
            entryRunning_ = true;
        }
    }
    if (noSurface) {
        const int status = static_cast<int>(ENGINE_WINDOW_CREATE_FAILED);
        synthesizeMissingExit(status);
        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            entryRunning_ = false;
            finished_ = true;
        }
        stateCv_.notify_all();
        return status;
    }
    int status = static_cast<int>(ENGINE_NATIVE_RUNTIME_ERROR);
    try {
        status = runEntry();
    } catch (...) {
        status = static_cast<int>(ENGINE_NATIVE_RUNTIME_ERROR);
    }
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        entryRunning_ = false;
        finished_ = true;
    }
    stateCv_.notify_all();
    return status;
}

bool EngineController::attachSurface(uint64_t generation, void *nativeWindow,
                                     int width, int height)
{
    if (!gate_.attachSurface(generation, width, height))
        return false;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        currentWindow_ = nativeWindow;
        currentGeneration_ = generation;
        currentWidth_ = width;
        currentHeight_ = height;
    }
    control_.setSurface(nativeWindow, generation, width, height);
    return true;
}

bool EngineController::detachSurface(uint64_t generation)
{
    if (!gate_.detachSurface(generation))
        return false;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        currentWindow_ = nullptr;
        currentGeneration_ = 0;
    }
    control_.setSurface(nullptr, 0, 0, 0);
    return true;
}

bool EngineController::pause()
{
    const bool accepted = gate_.pause();
    if (accepted)
        control_.pause();
    return accepted;
}

bool EngineController::resume()
{
    const bool accepted = gate_.resume();
    if (accepted)
        control_.resume();
    return accepted;
}

bool EngineController::requestExit()
{
    const bool accepted = gate_.beginExit();
    if (accepted)
        control_.requestExit();
    return accepted;
}

bool EngineController::sendKey(int scancode, bool down)
{
    return control_.sendKey(scancode, down);
}

bool EngineController::sendTouch(int phase, float x, float y)
{
    return control_.sendTouch(phase, x, y);
}

bool EngineController::sendMouseButton(int button, bool down)
{
    return control_.sendMouseButton(button, down);
}

bool EngineController::sendMouseMove(float x, float y)
{
    return control_.sendMouseMove(x, y);
}

bool EngineController::isWorkerRunning() const
{
    std::lock_guard<std::mutex> lock(stateMutex_);
    return started_ && !finished_;
}

bool EngineController::waitForExit(int timeoutMs)
{
    std::unique_lock<std::mutex> lock(stateMutex_);
    if (!started_)
        return true;
    if (!stateCv_.wait_for(lock, std::chrono::milliseconds(timeoutMs),
                           [this] { return finished_; }))
        return false;
    return true;
}

bool EngineController::destroy(int timeoutMs)
{
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        destroyed_ = true;
    }
    gate_.markDestroyed();
    control_.requestExit();
    std::unique_lock<std::mutex> lock(stateMutex_);
    if (!entryRunning_ && !workerRunning_) {
        finished_ = true;
        joined_ = true;
        return true;
    }
    if (!stateCv_.wait_for(lock, std::chrono::milliseconds(timeoutMs),
                           [this] { return finished_; }))
        return false;
    const bool needJoin = worker_.joinable();
    lock.unlock();
    if (needJoin)
        worker_.join();
    std::lock_guard<std::mutex> relock(stateMutex_);
    joined_ = true;
    return true;
}

bool EngineController::workerJoined() const
{
    std::lock_guard<std::mutex> lock(stateMutex_);
    return joined_;
}

void EngineController::synthesizeMissingExit(int entryStatus)
{
    const std::string session = gate_.sessionId();
    if (!gate_.errorDelivered() && entryStatus != 0) {
        const ErrorCode code = static_cast<ErrorCode>(entryStatus);
        if (gate_.notifyError(session, 0, code, "ENGINE_ENTRY") == CallbackResult::Accepted) {
            if (callbacks_.onError) {
                try {
                    callbacks_.onError(session, 0, code, "ENGINE_ENTRY");
                } catch (...) {
                }
            }
        }
    }
    if (!gate_.exitDelivered()) {
        const ExitReason reason = exitReasonForEntryStatus(entryStatus);
        if (gate_.notifyExit(session, 0, reason, entryStatus) == CallbackResult::Accepted) {
            if (callbacks_.onExit) {
                try {
                    callbacks_.onExit(session, 0, reason, entryStatus);
                } catch (...) {
                }
            }
        }
    }
}

void EngineController::workerMain()
{
    try {
        (void)runEntry();
    } catch (...) {
        synthesizeMissingExit(static_cast<int>(ENGINE_NATIVE_RUNTIME_ERROR));
    }
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        workerRunning_ = false;
        finished_ = true;
    }
    stateCv_.notify_all();
}

int EngineController::runEntry()
{
    /* Terminal gate guard for worker starts that raced with destroy/exit. */
    const HostState gateState = gate_.state();
    if (gateState != HostState::Prepared && gateState != HostState::Running &&
        gateState != HostState::Paused) {
        const int status = static_cast<int>(ENGINE_ABORTED);
        synthesizeMissingExit(status);
        return status;
    }

    EngineCallbacks wrapped;
    wrapped.onFirstFrame = [this](const std::string &session, uint64_t generation) -> bool {
        if (gate_.notifyFirstFrame(session, generation) == FirstFrameResult::Accepted) {
            if (callbacks_.onFirstFrame) {
                try {
                    callbacks_.onFirstFrame(session, generation);
                } catch (...) {
                    return false;
                }
            }
            return true;
        }
        return false;
    };
    wrapped.onError = [this](const std::string &session, uint64_t generation,
                             ErrorCode code, const char *stage) {
        if (gate_.notifyError(session, generation, code, stage) == CallbackResult::Accepted) {
            if (callbacks_.onError) {
                try {
                    callbacks_.onError(session, generation, code, stage);
                } catch (...) {
                }
            }
        }
    };
    wrapped.onExit = [this](const std::string &session, uint64_t generation,
                            ExitReason reason, int code) {
        if (gate_.notifyExit(session, generation, reason, code) == CallbackResult::Accepted) {
            if (callbacks_.onExit) {
                try {
                    callbacks_.onExit(session, generation, reason, code);
                } catch (...) {
                }
            }
        }
    };
    wrapped.onMessageBox = [this](const std::string &session, const char *title,
                                  const char *message, int flags) -> int {
        if (!gate_.acceptMessageBox(session))
            return -1;
        if (!callbacks_.onMessageBox)
            return -1;
        try {
            return callbacks_.onMessageBox(session, title, message, flags);
        } catch (...) {
            return -1;
        }
    };

    const EngineRunRequest request = currentRunRequest();
    int status = 0;
    try {
        status = entry_(request, wrapped, control_);
    } catch (...) {
        status = static_cast<int>(ENGINE_NATIVE_RUNTIME_ERROR);
    }
    control_.revoke();
    synthesizeMissingExit(status);
    return status;
}

} // namespace mkxp_host
