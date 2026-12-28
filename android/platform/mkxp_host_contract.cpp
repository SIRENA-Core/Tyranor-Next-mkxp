#include "mkxp_host_contract.h"

#include "mkxp_utf8.h"

#include <limits.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <set>

namespace mkxp_host {

namespace {

const size_t kMaxPathLength = 4096;
const size_t kMaxTitleLength = 512;
const size_t kMaxConfigLength = 64 * 1024;
const size_t kMaxRoots = 16;

bool hasNul(const std::string &value)
{
    return value.find('\0') != std::string::npos;
}

bool isValidSessionId(const std::string &value)
{
    if (value.empty() || value.size() > 128)
        return false;
    for (char c : value) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.';
        if (!ok)
            return false;
    }
    return true;
}

bool isDirectoryReadable(const std::string &path, bool writable)
{
    struct stat info;
    if (::stat(path.c_str(), &info) != 0)
        return false;
    if (!S_ISDIR(info.st_mode))
        return false;
    const int mode = R_OK | X_OK | (writable ? W_OK : 0);
    return ::access(path.c_str(), mode) == 0;
}

bool isRegularFileReadable(const std::string &path)
{
    struct stat info;
    if (::stat(path.c_str(), &info) != 0)
        return false;
    if (!S_ISREG(info.st_mode))
        return false;
    return ::access(path.c_str(), R_OK) == 0;
}

/*
 * Resolve symlinks and require that the canonical path is identical to the
 * normalized path supplied by Java. Java's MkxpLaunchSpec canonicalizes paths
 * before creating the session; rejecting a mismatch here prevents a symlink
 * swapped in after validation from escaping a managed root.
 */
bool isCanonicalPath(const std::string &path)
{
    char resolved[PATH_MAX];
    if (::realpath(path.c_str(), resolved) == nullptr)
        return false;
    return path == resolved;
}

bool isCanonicalDirectoryReadable(const std::string &path, bool writable)
{
    return isAbsoluteNormalizedPath(path) && isCanonicalPath(path) &&
           isDirectoryReadable(path, writable);
}

bool isCanonicalRegularFileReadable(const std::string &path)
{
    return isAbsoluteNormalizedPath(path) && isCanonicalPath(path) &&
           isRegularFileReadable(path);
}

bool isValidTitle(const std::string &title)
{
    if (title.size() > kMaxTitleLength)
        return false;
    if (!isValidUtf8(title))
        return false;
    for (unsigned char c : title) {
        if (c == 0 || c == '\r' || c == '\n' || (c < 0x20 && c != '\t'))
            return false;
    }
    return true;
}

bool validateRootList(const std::vector<std::string> &roots,
                      const std::string &forbiddenRootA,
                      const std::string &forbiddenRootB,
                      bool writable,
                      const char *detailToken,
                      std::string *detail)
{
    if (roots.size() > kMaxRoots) {
        if (detail)
            *detail = "too_many_roots";
        return false;
    }
    std::set<std::string> seen;
    for (const std::string &root : roots) {
        if (root == "/" || !isCanonicalDirectoryReadable(root, writable)) {
            if (detail)
                *detail = detailToken;
            return false;
        }
        if (seen.count(root) != 0) {
            if (detail)
                *detail = detailToken;
            return false;
        }
        seen.insert(root);
        if (!forbiddenRootA.empty() && isPathWithin(root, forbiddenRootA)) {
            if (detail)
                *detail = detailToken;
            return false;
        }
        if (!forbiddenRootB.empty() && isPathWithin(root, forbiddenRootB)) {
            if (detail)
                *detail = detailToken;
            return false;
        }
    }
    return true;
}

} // namespace

bool isAbsoluteNormalizedPath(const std::string &path)
{
    if (path.empty() || path.size() > kMaxPathLength)
        return false;
    if (hasNul(path))
        return false;
    if (path[0] != '/')
        return false;
    if (path.size() > 1 && path[path.size() - 1] == '/')
        return false;
    if (path.find("//") != std::string::npos)
        return false;
    size_t start = 1;
    while (start <= path.size()) {
        size_t end = path.find('/', start);
        if (end == std::string::npos)
            end = path.size();
        const std::string segment = path.substr(start, end - start);
        if (segment == "." || segment == "..")
            return false;
        if (end == path.size())
            break;
        start = end + 1;
    }
    return true;
}

bool isPathWithin(const std::string &path, const std::string &root)
{
    if (root.empty() || path.empty())
        return false;
    if (path == root)
        return true;
    if (root == "/")
        return path.size() > 1 && path[0] == '/';
    return path.size() > root.size() && path.compare(0, root.size(), root) == 0 &&
           path[root.size()] == '/';
}

ErrorCode validateLaunchRequest(const LaunchRequest &request, std::string *detail)
{
    if (detail)
        detail->clear();
    if (!isValidSessionId(request.sessionId)) {
        if (detail)
            *detail = "session_id";
        return INVALID_SESSION;
    }
    if (!isValidTitle(request.windowTitle)) {
        if (detail)
            *detail = "window_title";
        return INVALID_WINDOW;
    }
    if (request.width < 0 || request.width > 8192 ||
        request.height < 0 || request.height > 8192) {
        if (detail)
            *detail = "window_size";
        return INVALID_WINDOW;
    }
    if (request.rgssMode < RGSS1 || request.rgssMode > RGSS3) {
        if (detail)
            *detail = "rgss_mode";
        return UNSUPPORTED_RGSS_MODE;
    }
    if (request.managedConfigJson.size() > kMaxConfigLength) {
        if (detail)
            *detail = "config_size";
        return INVALID_CONFIG;
    }
    if (!isAbsoluteNormalizedPath(request.gameRoot) || request.gameRoot == "/" ||
        !isCanonicalDirectoryReadable(request.gameRoot, false)) {
        if (detail)
            *detail = "game_root";
        return INVALID_GAME_ROOT;
    }
    if (!isAbsoluteNormalizedPath(request.overlayRoot) || request.overlayRoot == "/" ||
        !isCanonicalDirectoryReadable(request.overlayRoot, true) ||
        isPathWithin(request.overlayRoot, request.gameRoot) ||
        isPathWithin(request.gameRoot, request.overlayRoot)) {
        if (detail)
            *detail = "overlay_root";
        return INVALID_OVERLAY_ROOT;
    }
    if (!isAbsoluteNormalizedPath(request.runtimeRoot) || request.runtimeRoot == "/" ||
        !isCanonicalDirectoryReadable(request.runtimeRoot, false) ||
        isPathWithin(request.runtimeRoot, request.gameRoot) ||
        isPathWithin(request.gameRoot, request.runtimeRoot) ||
        isPathWithin(request.runtimeRoot, request.overlayRoot) ||
        isPathWithin(request.overlayRoot, request.runtimeRoot)) {
        if (detail)
            *detail = "runtime_root";
        return INVALID_RUNTIME_ROOT;
    }
    if (!validateRootList(request.rtpRoots, request.gameRoot, request.overlayRoot,
                          false, "rtp_root", detail))
        return INVALID_RTP_ROOT;
    if (!validateRootList(request.fontRoots, request.gameRoot, request.overlayRoot,
                          false, "font_root", detail))
        return INVALID_FONT_ROOT;

    if (request.preloadScripts.size() > kMaxRoots) {
        if (detail)
            *detail = "too_many_preload";
        return INVALID_PRELOAD_SCRIPT;
    }
    for (const std::string &script : request.preloadScripts) {
        if (!isCanonicalRegularFileReadable(script) ||
            !isPathWithin(script, request.runtimeRoot)) {
            if (detail)
                *detail = "preload_script";
            return INVALID_PRELOAD_SCRIPT;
        }
    }
    if (request.rubyLoadpaths.size() > kMaxRoots) {
        if (detail)
            *detail = "too_many_loadpaths";
        return INVALID_RUBY_LOADPATH;
    }
    for (const std::string &path : request.rubyLoadpaths) {
        if (!isCanonicalDirectoryReadable(path, false) ||
            !isPathWithin(path, request.runtimeRoot)) {
            if (detail)
                *detail = "ruby_loadpath";
            return INVALID_RUBY_LOADPATH;
        }
    }
    return OK;
}

SessionGate::SessionGate() = default;

SessionGate::~SessionGate() = default;

void SessionGate::resetLocked()
{
    state_ = HostState::Idle;
    request_ = LaunchRequest();
    lastGeneration_ = 0;
    activeGeneration_ = 0;
    hasSurface_ = false;
    width_ = 0;
    height_ = 0;
    firstFrameDelivered_ = false;
    errorDelivered_ = false;
    exitDelivered_ = false;
    lastErrorCode_ = OK;
    lastExitReason_ = EXIT_NORMAL;
    lastExitCode_ = 0;
}

bool SessionGate::sessionMatchesLocked(const std::string &sessionId) const
{
    return state_ != HostState::Idle && state_ != HostState::Destroyed &&
           !request_.sessionId.empty() && request_.sessionId == sessionId;
}

bool SessionGate::terminalLocked() const
{
    return state_ == HostState::Destroyed || state_ == HostState::Exited ||
           state_ == HostState::Exiting || state_ == HostState::Failed;
}

ErrorCode SessionGate::prepare(const LaunchRequest &request, std::string *detail)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (state_ != HostState::Idle)
        return SESSION_CONFLICT;
    const ErrorCode error = validateLaunchRequest(request, detail);
    if (error != OK)
        return error;
    resetLocked();
    request_ = request;
    state_ = HostState::Prepared;
    return OK;
}

bool SessionGate::markStarted()
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (state_ != HostState::Prepared)
        return false;
    state_ = HostState::Running;
    return true;
}

bool SessionGate::attachSurface(uint64_t generation, int width, int height)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (state_ != HostState::Prepared && state_ != HostState::Running &&
        state_ != HostState::Paused)
        return false;
    if (generation == 0 || generation <= lastGeneration_)
        return false;
    if (width < 0 || width > 8192 || height < 0 || height > 8192)
        return false;
    lastGeneration_ = generation;
    activeGeneration_ = generation;
    hasSurface_ = true;
    width_ = width;
    height_ = height;
    return true;
}

bool SessionGate::detachSurface(uint64_t generation)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (!hasSurface_ || generation != activeGeneration_)
        return false;
    hasSurface_ = false;
    activeGeneration_ = 0;
    return true;
}

bool SessionGate::pause()
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (state_ == HostState::Paused)
        return true;
    if (state_ != HostState::Running)
        return false;
    state_ = HostState::Paused;
    return true;
}

bool SessionGate::resume()
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (state_ == HostState::Running)
        return true;
    if (state_ != HostState::Paused)
        return false;
    state_ = HostState::Running;
    return true;
}

bool SessionGate::beginExit()
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (state_ == HostState::Exiting)
        return true;
    if (state_ != HostState::Prepared && state_ != HostState::Running &&
        state_ != HostState::Paused && state_ != HostState::Failed)
        return false;
    state_ = HostState::Exiting;
    return true;
}

void SessionGate::markDestroyed()
{
    std::lock_guard<std::mutex> lock(mutex_);
    state_ = HostState::Destroyed;
    hasSurface_ = false;
    activeGeneration_ = 0;
    firstFrameDelivered_ = true;
    exitDelivered_ = true;
}

FirstFrameResult SessionGate::notifyFirstFrame(const std::string &sessionId,
                                               uint64_t generation, bool swapSucceeded)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (state_ == HostState::Destroyed || state_ == HostState::Idle)
        return FirstFrameResult::StaleSession;
    if (request_.sessionId != sessionId)
        return FirstFrameResult::StaleSession;
    if (terminalLocked())
        return FirstFrameResult::Terminal;
    if (!swapSucceeded)
        return FirstFrameResult::SwapFailed;
    if (firstFrameDelivered_)
        return FirstFrameResult::AlreadyDelivered;
    if (!hasSurface_)
        return FirstFrameResult::NoSurface;
    if (generation == 0 || generation != activeGeneration_)
        return FirstFrameResult::StaleGeneration;
    firstFrameDelivered_ = true;
    return FirstFrameResult::Accepted;
}

CallbackResult SessionGate::notifyError(const std::string &sessionId, uint64_t generation,
                                        ErrorCode code, const char *stage)
{
    (void)stage;
    std::lock_guard<std::mutex> lock(mutex_);
    if (!sessionMatchesLocked(sessionId))
        return CallbackResult::StaleSession;
    if (state_ == HostState::Exited || state_ == HostState::Exiting)
        return CallbackResult::Terminal;
    if (errorDelivered_)
        return CallbackResult::Duplicate;
    if (generation != 0 && hasSurface_ && generation != activeGeneration_)
        return CallbackResult::StaleGeneration;
    errorDelivered_ = true;
    lastErrorCode_ = static_cast<int>(code);
    if (state_ != HostState::Destroyed)
        state_ = HostState::Failed;
    return CallbackResult::Accepted;
}

CallbackResult SessionGate::notifyExit(const std::string &sessionId, uint64_t generation,
                                       ExitReason reason, int exitCode)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (!sessionMatchesLocked(sessionId))
        return CallbackResult::StaleSession;
    if (exitDelivered_ || state_ == HostState::Exited)
        return CallbackResult::Duplicate;
    if (generation != 0 && hasSurface_ && generation != activeGeneration_)
        return CallbackResult::StaleGeneration;
    exitDelivered_ = true;
    lastExitReason_ = reason;
    lastExitCode_ = exitCode;
    state_ = HostState::Exited;
    return CallbackResult::Accepted;
}

bool SessionGate::acceptMessageBox(const std::string &sessionId) const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return sessionMatchesLocked(sessionId) && state_ != HostState::Exited &&
           state_ != HostState::Exiting;
}

HostState SessionGate::state() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return state_;
}

std::string SessionGate::sessionId() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return request_.sessionId;
}

bool SessionGate::isCurrentSession(const std::string &sessionId) const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return sessionMatchesLocked(sessionId);
}

bool SessionGate::isDestroyed() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return state_ == HostState::Destroyed;
}

bool SessionGate::isTerminal() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return state_ == HostState::Destroyed || state_ == HostState::Exited ||
           state_ == HostState::Failed;
}

bool SessionGate::hasSurface() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return hasSurface_;
}

uint64_t SessionGate::activeSurfaceGeneration() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return hasSurface_ ? activeGeneration_ : 0;
}

uint64_t SessionGate::lastSurfaceGeneration() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return lastGeneration_;
}

bool SessionGate::firstFrameDelivered() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return firstFrameDelivered_;
}

bool SessionGate::errorDelivered() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return errorDelivered_;
}

bool SessionGate::exitDelivered() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return exitDelivered_;
}

int SessionGate::lastErrorCode() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return lastErrorCode_;
}

ExitReason SessionGate::lastExitReason() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return lastExitReason_;
}

int SessionGate::lastExitCode() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return lastExitCode_;
}

int SessionGate::surfaceWidth() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return width_;
}

int SessionGate::surfaceHeight() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return height_;
}

LaunchRequest SessionGate::launchRequest() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return request_;
}

} // namespace mkxp_host
