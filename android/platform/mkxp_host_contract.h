/*
 * mkxp_host_contract.h
 *
 * Native host contract between the Android host (com.core.mkxp) and the
 * mkxp-z engine fork. Pure C++14 with no SDL/Ruby/JNI dependency so the
 * validation and callback-filtering state machine can be compiled and tested
 * on the build host as well as for arm64-v8a Android API 26.
 *
 * Contract summary:
 *  - Java passes one canonical game root (read-only lower), one private
 *    per-game overlay root (writable upper), one managed runtime root,
 *    managed RTP/font roots, RGSS mode, session id, window title and a
 *    whitelisted managed configuration JSON string.
 *  - Every native callback carries the session id and surface generation.
 *    A first-frame callback is accepted only for the current session, the
 *    currently attached surface generation, before any terminal state and
 *    exactly once per session. Paused/resumed and surface recreation never
 *    re-arm first-frame delivery.
 *  - Errors and exits are session-scoped; a callback carrying a non-zero
 *    generation is rejected as stale while a different surface generation
 *    is attached. Destroyed sessions reject every late callback.
 */

#ifndef MKXP_HOST_CONTRACT_H
#define MKXP_HOST_CONTRACT_H

#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace mkxp_host {

/* Stable numeric values shared with Java (MkxpErrorCode) and src/host_hooks.h. */
enum ErrorCode : int {
    OK = 0,
    INVALID_ARGUMENT = 1,
    INVALID_SESSION = 2,
    INVALID_GAME_ROOT = 3,
    INVALID_OVERLAY_ROOT = 4,
    INVALID_RUNTIME_ROOT = 5,
    INVALID_RTP_ROOT = 6,
    INVALID_FONT_ROOT = 7,
    INVALID_PRELOAD_SCRIPT = 8,
    INVALID_RUBY_LOADPATH = 9,
    UNSUPPORTED_RGSS_MODE = 10,
    INVALID_CONFIG = 11,
    INVALID_WINDOW = 12,
    SESSION_CONFLICT = 13,
    ALREADY_STARTED = 14,
    ENGINE_LIBRARY_UNAVAILABLE = 15,
    /* Host-only startup timeout code (Java gate); never emitted by native. */
    HOST_STARTUP_TIMEOUT = 16,

    ENGINE_SDL_INIT_FAILED = 20,
    ENGINE_WINDOW_CREATE_FAILED = 21,
    ENGINE_GL_INIT_FAILED = 22,
    ENGINE_AUDIO_INIT_FAILED = 23,
    ENGINE_RUBY_INIT_FAILED = 24,
    ENGINE_SCRIPT_LOAD_FAILED = 25,
    ENGINE_SCRIPT_RUNTIME_ERROR = 26,
    ENGINE_NATIVE_RUNTIME_ERROR = 27,
    ENGINE_STUCK = 28,
    ENGINE_ABORTED = 29,
};

enum ExitReason : int {
    EXIT_NORMAL = 0,
    EXIT_USER_REQUESTED = 1,
    EXIT_SCRIPT_ERROR = 2,
    EXIT_STARTUP_FAILED = 3,
    EXIT_DESTROYED = 4,
    EXIT_STUCK = 5,
};

enum RgssMode : int {
    RGSS1 = 1,
    RGSS2 = 2,
    RGSS3 = 3,
};

enum class HostState {
    Idle,
    Prepared,
    Running,
    Paused,
    Exiting,
    Failed,
    Exited,
    Destroyed,
};

enum class FirstFrameResult {
    Accepted,
    StaleSession,
    StaleGeneration,
    NoSurface,
    AlreadyDelivered,
    Terminal,
    SwapFailed,
};

enum class CallbackResult {
    Accepted,
    StaleSession,
    StaleGeneration,
    Duplicate,
    Terminal,
};

struct LaunchRequest {
    std::string sessionId;
    std::string gameRoot;
    std::string overlayRoot;
    std::string runtimeRoot;
    std::vector<std::string> rtpRoots;
    std::vector<std::string> fontRoots;
    std::vector<std::string> preloadScripts;
    std::vector<std::string> rubyLoadpaths;
    int rgssMode = 0;
    std::string managedConfigJson;
    std::string windowTitle;
    int width = 0;
    int height = 0;
};

/* Lexical checks (no filesystem access). */
bool isAbsoluteNormalizedPath(const std::string &path);
bool isPathWithin(const std::string &path, const std::string &root);

/*
 * Validates every host-managed path and scalar. `detail` receives a short
 * static reason token (never a raw path or script content) for logging.
 */
ErrorCode validateLaunchRequest(const LaunchRequest &request, std::string *detail = nullptr);

/*
 * Single-session callback filter and lifecycle state machine.
 * Thread-safe: native callbacks may arrive from the RGSS/event threads while
 * Java drives lifecycle calls from its main thread.
 */
class SessionGate {
public:
    SessionGate();
    ~SessionGate();

    SessionGate(const SessionGate &) = delete;
    SessionGate &operator=(const SessionGate &) = delete;

    ErrorCode prepare(const LaunchRequest &request, std::string *detail = nullptr);
    bool markStarted();
    bool attachSurface(uint64_t generation, int width, int height);
    bool detachSurface(uint64_t generation);
    bool pause();
    bool resume();
    bool beginExit();
    void markDestroyed();

    FirstFrameResult notifyFirstFrame(const std::string &sessionId, uint64_t generation,
                                      bool swapSucceeded = true);
    CallbackResult notifyError(const std::string &sessionId, uint64_t generation,
                               ErrorCode code, const char *stage);
    CallbackResult notifyExit(const std::string &sessionId, uint64_t generation,
                              ExitReason reason, int exitCode);
    bool acceptMessageBox(const std::string &sessionId) const;

    HostState state() const;
    std::string sessionId() const;
    bool isCurrentSession(const std::string &sessionId) const;
    bool isDestroyed() const;
    bool isTerminal() const;
    bool hasSurface() const;
    uint64_t activeSurfaceGeneration() const;
    uint64_t lastSurfaceGeneration() const;
    bool firstFrameDelivered() const;
    bool errorDelivered() const;
    bool exitDelivered() const;
    int lastErrorCode() const;
    ExitReason lastExitReason() const;
    int lastExitCode() const;
    int surfaceWidth() const;
    int surfaceHeight() const;
    LaunchRequest launchRequest() const;

private:
    bool sessionMatchesLocked(const std::string &sessionId) const;
    bool terminalLocked() const;
    void resetLocked();

    mutable std::mutex mutex_;
    HostState state_ = HostState::Idle;
    LaunchRequest request_;
    uint64_t lastGeneration_ = 0;
    uint64_t activeGeneration_ = 0;
    bool hasSurface_ = false;
    int width_ = 0;
    int height_ = 0;
    bool firstFrameDelivered_ = false;
    bool errorDelivered_ = false;
    bool exitDelivered_ = false;
    int lastErrorCode_ = OK;
    ExitReason lastExitReason_ = EXIT_NORMAL;
    int lastExitCode_ = 0;
};

} // namespace mkxp_host

#endif // MKXP_HOST_CONTRACT_H
