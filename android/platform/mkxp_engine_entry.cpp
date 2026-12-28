/*
 * mkxp_engine_entry.cpp
 *
 * Android native entry for mkxp-z. This file depends on the M0 dependency set
 * (SDL2 Android backend, MRI Ruby, OpenAL, SDL_image/ttf/sound, GLES) and is
 * compiled into libmkxp-z.so once the M0 cross build exists.
 *
 * It preserves the upstream main loop (EventThread::process + rgssThreadFun)
 * and only replaces the desktop-only entry pieces:
 *  - managed Config (whitelisted JSON + host-owned roots, never game mkxp.json);
 *  - typed errors / exit / blocking host message box through host_hooks;
 *  - real game frame notification through host_hooks (initial GL clear excluded);
 *  - pause/resume/exit/input/surface control channel driven by JNI;
 *  - Android video/audio initialization without desktop backends.
 *
 * Surface binding note (M0 dependency): SDL_CreateWindow() on Android uses the
 * dedicated SDL2 Android Java backend (namespace org.libsdl.mkxp) to obtain the
 * Java Surface/EGL surface. nativeAttachSurface() carries the contract surface
 * generation and must be called by MkxpActivity after the SDL backend has
 * created the new EGL surface (and detach before destroying the old one).
 */

#include "mkxp_engine_bridge.h"

#include "config.h"
#include "eventthread.h"
#include "sharedstate.h"
#include "binding.h"
#include "filesystem/filesystem.h"
#include "input/keybindings.h"
#include "system/system.h"
#include "util/debugwriter.h"
#include "util/exception.h"
#include "util/json5pp.hpp"
#include "host_hooks.h"

#include <SDL.h>
#include <SDL_image.h>
#include <SDL_sound.h>
#include <SDL_ttf.h>
#include <alc.h>

#include <atomic>
#include <cstring>
#include <string>

extern int rgssThreadFun(void *userdata);

namespace mkxp_host {

static_assert(static_cast<int>(ENGINE_RUBY_INIT_FAILED) ==
                  mkxp_host_hooks::SCRIPT_ERROR_RUBY_INIT,
              "host_hooks error code mismatch");
static_assert(static_cast<int>(ENGINE_SCRIPT_LOAD_FAILED) ==
                  mkxp_host_hooks::SCRIPT_ERROR_SCRIPT_LOAD,
              "host_hooks error code mismatch");
static_assert(static_cast<int>(ENGINE_SCRIPT_RUNTIME_ERROR) ==
                  mkxp_host_hooks::SCRIPT_ERROR_SCRIPT_RUNTIME,
              "host_hooks error code mismatch");
static_assert(static_cast<int>(ENGINE_NATIVE_RUNTIME_ERROR) ==
                  mkxp_host_hooks::SCRIPT_ERROR_NATIVE_RUNTIME,
              "host_hooks error code mismatch");

namespace {

struct EngineContext {
    const EngineRunRequest *request = nullptr;
    EngineCallbacks callbacks;
    EngineControlChannel *channel = nullptr;

    std::atomic<uint64_t> surfaceGeneration{0};
    std::atomic<SDL_Window *> window{nullptr};
    std::atomic<EventThread *> eventThread{nullptr};
    std::atomic<bool> exitRequested{false};
    std::atomic<bool> paused{false};
    std::atomic<bool> firstFrame{false};
    std::atomic<bool> scriptError{false};
    std::atomic<int> lastError{OK};
    std::atomic<int> mouseX{0};
    std::atomic<int> mouseY{0};
};

void emitError(EngineContext &ctx, ErrorCode code, const char *stage)
{
    int expected = OK;
    ctx.lastError.compare_exchange_strong(expected, static_cast<int>(code));
    ctx.callbacks.onError(ctx.request->launch.sessionId, ctx.surfaceGeneration.load(), code,
                          stage);
}

void emitExit(EngineContext &ctx, ExitReason reason, int exitCode)
{
    ctx.callbacks.onExit(ctx.request->launch.sessionId, ctx.surfaceGeneration.load(), reason,
                         exitCode);
}

void hookFramePresented(void *user, void *window)
{
    EngineContext *ctx = static_cast<EngineContext *>(user);
    if (ctx == nullptr || window == nullptr)
        return;
    if (ctx->firstFrame.load())
        return;
    SDL_Window *current = ctx->window.load();
    if (current != nullptr && window != current)
        return;
    const uint64_t generation = ctx->surfaceGeneration.load();
    if (generation == 0)
        return;
    /* Mark the session ready only when the gate accepted this frame. A stale
     * generation is rejected by the gate and leaves firstFrame false so the
     * first frame on the current surface can still be accepted. */
    const bool accepted = ctx->callbacks.onFirstFrame(ctx->request->launch.sessionId, generation);
    if (accepted)
        ctx->firstFrame.store(true);
}

void hookScriptError(void *user, int code, const char *stage)
{
    EngineContext *ctx = static_cast<EngineContext *>(user);
    if (ctx == nullptr)
        return;
    ctx->scriptError.store(true);
    emitError(*ctx, static_cast<ErrorCode>(code), stage != nullptr ? stage : "SCRIPT");
}

int hookMessageBox(void *user, const char *title, const char *body, int flags)
{
    EngineContext *ctx = static_cast<EngineContext *>(user);
    if (ctx == nullptr)
        return -1;
    return ctx->callbacks.onMessageBox(ctx->request->launch.sessionId,
                                       title != nullptr ? title : "mkxp-z",
                                       body != nullptr ? body : "", flags);
}

bool hookAllowProcessLaunch(void *)
{
    return false;
}

bool hookAllowMountPath(void *, const char *)
{
    return false;
}

void controlRequestPause(void *user)
{
    EngineContext *ctx = static_cast<EngineContext *>(user);
    ctx->paused.store(true);
    if (EventThread *thread = ctx->eventThread.load())
        thread->requestPause();
}

void controlRequestResume(void *user)
{
    EngineContext *ctx = static_cast<EngineContext *>(user);
    ctx->paused.store(false);
    if (EventThread *thread = ctx->eventThread.load())
        thread->requestResume();
}

void controlRequestExit(void *user)
{
    EngineContext *ctx = static_cast<EngineContext *>(user);
    ctx->exitRequested.store(true);
    if (EventThread *thread = ctx->eventThread.load())
        thread->requestTerminate();
}

bool controlSendKey(void *user, int scancode, bool down)
{
    EngineContext *ctx = static_cast<EngineContext *>(user);
    if (ctx == nullptr || scancode < 0 || scancode >= SDL_NUM_SCANCODES)
        return false;
    SDL_Event event;
    std::memset(&event, 0, sizeof(event));
    event.type = down ? SDL_KEYDOWN : SDL_KEYUP;
    event.key.state = down ? SDL_PRESSED : SDL_RELEASED;
    event.key.keysym.scancode = static_cast<SDL_Scancode>(scancode);
    event.key.keysym.sym = SDL_GetKeyFromScancode(static_cast<SDL_Scancode>(scancode));
    event.key.repeat = 0;
    return SDL_PushEvent(&event) != 0;
}

bool controlSendTouch(void *user, int phase, float x, float y)
{
    EngineContext *ctx = static_cast<EngineContext *>(user);
    if (ctx == nullptr)
        return false;
    SDL_Event event;
    std::memset(&event, 0, sizeof(event));
    event.type = (phase == 0) ? SDL_FINGERDOWN
               : (phase == 1) ? SDL_FINGERMOTION
                              : SDL_FINGERUP;
    event.tfinger.timestamp = SDL_GetTicks();
    event.tfinger.touchId = 0;
    event.tfinger.fingerId = 0;
    event.tfinger.x = x;
    event.tfinger.y = y;
    event.tfinger.dx = 0.0f;
    event.tfinger.dy = 0.0f;
    event.tfinger.pressure = (phase == 2 || phase == 3) ? 0.0f : 1.0f;
    return SDL_PushEvent(&event) != 0;
}

bool controlSendMouseButton(void *user, int button, bool down)
{
    EngineContext *ctx = static_cast<EngineContext *>(user);
    if (ctx == nullptr)
        return false;
    Uint8 sdlButton = 0;
    if (button == 0)
        sdlButton = SDL_BUTTON_LEFT;
    else if (button == 1)
        sdlButton = SDL_BUTTON_RIGHT;
    else if (button == 2)
        sdlButton = SDL_BUTTON_MIDDLE;
    else
        return false;
    SDL_Event event;
    std::memset(&event, 0, sizeof(event));
    event.type = down ? SDL_MOUSEBUTTONDOWN : SDL_MOUSEBUTTONUP;
    event.button.button = sdlButton;
    event.button.state = down ? SDL_PRESSED : SDL_RELEASED;
    event.button.clicks = 1;
    event.button.x = ctx->mouseX.load();
    event.button.y = ctx->mouseY.load();
    return SDL_PushEvent(&event) != 0;
}

bool controlSendMouseMove(void *user, float x, float y)
{
    EngineContext *ctx = static_cast<EngineContext *>(user);
    if (ctx == nullptr)
        return false;
    const Sint32 px = static_cast<Sint32>(x);
    const Sint32 py = static_cast<Sint32>(y);
    ctx->mouseX.store(static_cast<int>(px));
    ctx->mouseY.store(static_cast<int>(py));
    SDL_Event event;
    std::memset(&event, 0, sizeof(event));
    event.type = SDL_MOUSEMOTION;
    event.motion.x = px;
    event.motion.y = py;
    return SDL_PushEvent(&event) != 0;
}

void controlSetSurface(void *user, void *nativeWindow, uint64_t generation, int width,
                       int height)
{
    (void)nativeWindow;
    (void)width;
    (void)height;
    EngineContext *ctx = static_cast<EngineContext *>(user);
    if (ctx != nullptr)
        ctx->surfaceGeneration.store(generation);
}

void publishControl(EngineContext &ctx, EngineControlChannel &channel)
{
    EngineControl control;
    control.context = &ctx;
    control.requestPause = controlRequestPause;
    control.requestResume = controlRequestResume;
    control.requestExit = controlRequestExit;
    control.sendKey = controlSendKey;
    control.sendTouch = controlSendTouch;
    control.sendMouseButton = controlSendMouseButton;
    control.sendMouseMove = controlSendMouseMove;
    control.setSurface = controlSetSurface;
    channel.publish(&ctx, control);
}

void cleanupSdl(SDL_Window *win, bool imgInit, bool ttfInit, bool soundInit, bool sdlInit)
{
    if (win != nullptr)
        SDL_DestroyWindow(win);
    if (soundInit)
        Sound_Quit();
    if (ttfInit)
        TTF_Quit();
    if (imgInit)
        IMG_Quit();
    if (sdlInit)
        SDL_Quit();
}

} // namespace

int mkxp_android_run_engine(const EngineRunRequest &request,
                            const EngineCallbacks &callbacks,
                            EngineControlChannel &control)
{
    EngineContext ctx;
    ctx.request = &request;
    ctx.callbacks = callbacks;
    ctx.channel = &control;
    ctx.surfaceGeneration.store(request.surfaceGeneration);

    /* Parse the already-sanitized managed configuration. */
    json5pp::value managedOptions;
    try {
        managedOptions = request.sanitizedConfigJson.empty()
                             ? json5pp::parse5("{}")
                             : json5pp::parse5(request.sanitizedConfigJson);
    } catch (const std::exception &) {
        emitError(ctx, INVALID_CONFIG, "CONFIG_PARSE");
        emitExit(ctx, EXIT_STARTUP_FAILED, static_cast<int>(INVALID_CONFIG));
        return static_cast<int>(INVALID_CONFIG);
    }

    Config conf;
    try {
        conf.readManaged(managedOptions, request.launch.gameRoot, request.launch.overlayRoot,
                         request.launch.rgssMode, request.launch.windowTitle,
                         request.launch.rtpRoots, request.launch.fontRoots,
                         request.launch.preloadScripts, request.launch.rubyLoadpaths);
    } catch (const Exception &) {
        emitError(ctx, INVALID_GAME_ROOT, "CONFIG");
        emitExit(ctx, EXIT_STARTUP_FAILED, static_cast<int>(INVALID_GAME_ROOT));
        return static_cast<int>(INVALID_GAME_ROOT);
    } catch (...) {
        emitError(ctx, INVALID_CONFIG, "CONFIG");
        emitExit(ctx, EXIT_STARTUP_FAILED, static_cast<int>(INVALID_CONFIG));
        return static_cast<int>(INVALID_CONFIG);
    }

    SDL_SetHint(SDL_HINT_VIDEO_MINIMIZE_ON_FOCUS_LOSS, "0");
    SDL_SetHint(SDL_HINT_ACCELEROMETER_AS_JOYSTICK, "0");
    SDL_SetHint(SDL_HINT_IME_SHOW_UI, "1");
    SDL_SetHint(SDL_HINT_OPENGL_ES_DRIVER, "1");
    /* Keep the event thread pumping while backgrounded so REQUEST_PAUSE,
     * SDL_QUIT and input events are still processed; background/resume
     * transitions arrive through SDL_APP_WILLENTERBACKGROUND/DIDENTERFOREGROUND
     * and our pause/resume gameplay handlers. */
    SDL_SetHint(SDL_HINT_ANDROID_BLOCK_ON_PAUSE, "0");

    mkxp_host_hooks::Sink sink = {
        &ctx,
        hookFramePresented,
        hookScriptError,
        hookMessageBox,
        hookAllowProcessLaunch,
        hookAllowMountPath,
    };
    mkxp_host_hooks::install(&sink);

    bool sdlTimerInit = false;
    bool videoInit = false;
    bool imgInit = false;
    bool ttfInit = false;
    bool soundInit = false;
    SDL_Window *win = nullptr;
    ALCdevice *alcDev = nullptr;
    EventThread *eventThread = nullptr;
    SDL_Thread *rgssThread = nullptr;
    RGSSThreadData *rtData = nullptr;

    auto failStartup = [&](ErrorCode code, const char *stage) -> int {
        emitError(ctx, code, stage);
        if (eventThread != nullptr) {
            control.revoke();
            ctx.eventThread.store(nullptr);
            eventThread = nullptr;
        }
        mkxp_host_hooks::uninstall();
        if (alcDev != nullptr) {
            alcCloseDevice(alcDev);
            alcDev = nullptr;
        }
        cleanupSdl(win, imgInit, ttfInit, soundInit, videoInit || sdlTimerInit);
        emitExit(ctx, EXIT_STARTUP_FAILED, static_cast<int>(code));
        return static_cast<int>(code);
    };

    if (SDL_Init(SDL_INIT_GAMECONTROLLER | SDL_INIT_TIMER) < 0)
        return failStartup(ENGINE_SDL_INIT_FAILED, "SDL_INIT");
    sdlTimerInit = true;

    if (SDL_Init(SDL_INIT_VIDEO) < 0)
        return failStartup(ENGINE_SDL_INIT_FAILED, "SDL_VIDEO");
    videoInit = true;

    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    Uint32 winFlags = SDL_WINDOW_OPENGL | SDL_WINDOW_INPUT_FOCUS | SDL_WINDOW_ALLOW_HIGHDPI;
    if (conf.fullscreen)
        winFlags |= SDL_WINDOW_FULLSCREEN_DESKTOP;
    /*
     * M0 dependency: on Android SDL_CreateWindow() obtains the Java Surface
     * from the dedicated SDL2 Android Java backend (org.libsdl.mkxp). The host
     * must have published the current surface before nativeStart.
     */
    win = SDL_CreateWindow(conf.windowTitle.c_str(), SDL_WINDOWPOS_UNDEFINED,
                           SDL_WINDOWPOS_UNDEFINED, conf.defScreenW, conf.defScreenH, winFlags);
    if (win == nullptr)
        return failStartup(ENGINE_WINDOW_CREATE_FAILED, "WINDOW_CREATE");

    if (!EventThread::allocUserEvents())
        return failStartup(ENGINE_SDL_INIT_FAILED, "SDL_USER_EVENTS");

    const int imgFlags = IMG_INIT_PNG | IMG_INIT_JPG;
    if (IMG_Init(imgFlags) != imgFlags)
        return failStartup(ENGINE_SDL_INIT_FAILED, "IMG_INIT");
    imgInit = true;
    if (TTF_Init() < 0)
        return failStartup(ENGINE_SDL_INIT_FAILED, "TTF_INIT");
    ttfInit = true;
    if (Sound_Init() == 0)
        return failStartup(ENGINE_SDL_INIT_FAILED, "SOUND_INIT");
    soundInit = true;

    alcDev = alcOpenDevice(nullptr);
    if (alcDev == nullptr)
        return failStartup(ENGINE_AUDIO_INIT_FAILED, "AUDIO_OPEN");

    SDL_DisplayMode mode;
    std::memset(&mode, 0, sizeof(mode));
    if (SDL_GetDisplayMode(0, 0, &mode) != 0)
        mode.refresh_rate = 0;
    if (mode.refresh_rate == 0)
        conf.syncToRefreshrate = false;

    EventThread eventThreadValue;
    eventThread = &eventThreadValue;
    ctx.eventThread.store(eventThread);

    /*
     * Upstream builds define MKXPZ_INIT_GL_LATER, so rgssThreadFun() creates
     * the GL context on the RGSS thread. Do not create a second context here.
     */
    RGSSThreadData threadData(eventThread, "mkxp-z", win, alcDev, mode.refresh_rate,
                              mkxp_sys::getScalingFactor(), conf, nullptr);
    rtData = &threadData;

    int winW = 0, winH = 0;
    SDL_GetWindowSize(win, &winW, &winH);
    rtData->windowSizeMsg.post(Vec2i(winW, winH));
    int drawableW = 0, drawableH = 0;
    SDL_GL_GetDrawableSize(win, &drawableW, &drawableH);
    rtData->drawableSizeMsg.post(Vec2i(drawableW, drawableH));
    rtData->bindingUpdateMsg.post(loadBindings(conf));

    ctx.window.store(win);
    publishControl(ctx, control);

    /* Consume surface state latched before publication. */
    {
        void *pendingWindow = nullptr;
        uint64_t pendingGeneration = 0;
        int pendingWidth = 0;
        int pendingHeight = 0;
        if (control.takePendingSurface(&pendingWindow, &pendingGeneration, &pendingWidth,
                                       &pendingHeight)) {
            (void)pendingWindow;
            (void)pendingWidth;
            (void)pendingHeight;
            ctx.surfaceGeneration.store(pendingGeneration);
        }
    }

    if (control.takePendingExit()) {
        ctx.exitRequested.store(true);
        control.revoke();
        ctx.eventThread.store(nullptr);
        mkxp_host_hooks::uninstall();
        alcCloseDevice(alcDev);
        cleanupSdl(win, imgInit, ttfInit, soundInit, videoInit || sdlTimerInit);
        emitExit(ctx, EXIT_USER_REQUESTED, 0);
        return 0;
    }
    if (control.takePendingPause())
        eventThread->requestPause();

    rgssThread = SDL_CreateThread(rgssThreadFun, "rgss", rtData);
    if (rgssThread == nullptr)
        return failStartup(ENGINE_NATIVE_RUNTIME_ERROR, "RGSS_THREAD");

    /* Upstream event loop; pause/resume/exit/input are SDL events. */
    eventThread->process(*rtData);

    /* Make sure a deferred pause does not keep the RGSS thread asleep while
     * exit is requested. EventThread::process() also resumes at loop exit. */
    rtData->syncPoint.resumeThreads();
    rtData->rqTerm.set();
    /* Wait ~3 s (well below Java's 5 s nativeDestroy timeout) for the RGSS
     * thread to acknowledge termination. If it is stuck in script/GL init,
     * report ENGINE_STUCK/EXIT_STUCK before the host gives up so Java can
     * record the diagnostic and exit reason. */
    constexpr int kExitAckWaitMs = 3000;
    constexpr int kExitAckPollMs = 10;
    static_assert(kExitAckWaitMs < 5000,
                  "ENGINE_STUCK must be reported before Java nativeDestroy 5s timeout");
    bool threadAcknowledged = false;
    for (int waited = 0; waited < kExitAckWaitMs; waited += kExitAckPollMs) {
        if (rtData->rqTermAck) {
            threadAcknowledged = true;
            break;
        }
        SDL_Delay(kExitAckPollMs);
    }
    if (threadAcknowledged)
        SDL_WaitThread(rgssThread, nullptr);

    if (!threadAcknowledged) {
        /*
         * The RGSS thread is still alive and may still touch the GL context,
         * EventThread, window, audio device, hooks and stack objects below.
         * Report STUCK first and then keep every resource alive until the
         * host terminates the process; never tear down objects still in use.
         */
        emitError(ctx, ENGINE_STUCK, "RGSS_STUCK");
        emitExit(ctx, EXIT_STUCK, static_cast<int>(ENGINE_STUCK));
        for (;;)
            SDL_Delay(1000);
    }

    const int startupCode = rtData->errorCode;
    const char *startupStage = rtData->errorStage != nullptr ? rtData->errorStage : "RGSS";
    int effectiveStartupCode = startupCode;
    if (effectiveStartupCode == 0 && rtData->glContext == nullptr)
        effectiveStartupCode = static_cast<int>(ENGINE_GL_INIT_FAILED);
    if (startupCode != 0) {
        emitError(ctx, static_cast<ErrorCode>(startupCode), startupStage);
    } else if (rtData->glContext == nullptr) {
        emitError(ctx, ENGINE_GL_INIT_FAILED, "GL_INIT");
    } else if (!rtData->rgssErrorMsg.empty()) {
        emitError(ctx, ENGINE_NATIVE_RUNTIME_ERROR, "RGSS_THREAD");
    }

    if (!rtData->rgssErrorMsg.empty()) {
        /* Startup failures are already surfaced by Java failStartup(); a
         * blocking teardown box would race with it and the terminal gate.
         * After a real game frame, use the managed host hook/title so the
         * box follows the host message-box lifecycle and terminal filtering. */
        if (ctx.firstFrame.load() && !ctx.exitRequested.load()) {
            const char *title = conf.windowTitle.empty() ? "mkxp-z" : conf.windowTitle.c_str();
            hookMessageBox(&ctx, title, rtData->rgssErrorMsg.c_str(), SDL_MESSAGEBOX_ERROR);
        }
    }

    /* The RGSS thread was acknowledged and joined; teardown is now safe. */
    control.revoke();
    ctx.eventThread.store(nullptr);

    if (rtData->glContext != nullptr)
        SDL_GL_DeleteContext(rtData->glContext);
    eventThread->cleanup();
    mkxp_host_hooks::uninstall();

    alcCloseDevice(alcDev);
    cleanupSdl(win, imgInit, ttfInit, soundInit, videoInit || sdlTimerInit);

    const bool hadError = ctx.lastError.load() != OK || ctx.scriptError.load();
    ExitReason reason = EXIT_NORMAL;
    int exitCode = 0;
    if (ctx.scriptError.load()) {
        reason = ctx.firstFrame.load() ? EXIT_SCRIPT_ERROR : EXIT_STARTUP_FAILED;
        exitCode = ctx.lastError.load() != OK ? ctx.lastError.load() : 1;
    } else if (effectiveStartupCode != 0) {
        reason = EXIT_STARTUP_FAILED;
        exitCode = effectiveStartupCode;
    } else if (ctx.exitRequested.load()) {
        reason = EXIT_USER_REQUESTED;
    } else if (hadError) {
        reason = ctx.firstFrame.load() ? EXIT_SCRIPT_ERROR : EXIT_STARTUP_FAILED;
        exitCode = ctx.lastError.load();
    }
    emitExit(ctx, reason, exitCode);
    return exitCode;
}

} // namespace mkxp_host
