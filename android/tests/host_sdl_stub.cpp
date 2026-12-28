/*
 * host_sdl_stub.cpp
 *
 * Host-side SDL/AL implementation for linking src/eventthread.cpp in JVM-less
 * native tests. It implements real mutexes/condition variables/atomics with
 * pthreads and a thread-safe event queue whose SDL_PushEvent invokes the SDL
 * event filter on the calling thread, matching SDL2's observable threading
 * semantics that the pause/resume race depends on.
 */

#include "host_sdl_stub.h"

#include <SDL.h>
#include <alc.h>

#include <pthread.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <thread>

struct SDL_mutex {
    pthread_mutex_t mutex;
};

struct SDL_cond {
    pthread_cond_t cond;
};

struct SDL_Thread {
    std::thread thread;
    int result = 0;
};

namespace {

std::mutex g_eventMutex;
std::condition_variable g_eventCv;
std::deque<SDL_Event> g_events;

std::mutex g_filterMutex;
SDL_EventFilter g_filter = nullptr;
void *g_filterUserdata = nullptr;
std::atomic<int> g_filterCalls{0};

std::atomic<int> g_audioPauseCalls{0};
std::atomic<int> g_audioResumeCalls{0};
std::atomic<int> g_condWaitDelayMs{0};

Uint32 g_nextUserEvent = 0x8000;

struct TimespecDeadline {
    struct timespec ts;
};

void makeDeadline(TimespecDeadline *out, Uint32 ms)
{
    struct timespec now;
    clock_gettime(CLOCK_REALTIME, &now);
    uint64_t nsec = static_cast<uint64_t>(now.tv_nsec) +
                    static_cast<uint64_t>(ms) * 1000000ULL;
    out->ts.tv_sec = now.tv_sec + static_cast<time_t>(nsec / 1000000000ULL);
    out->ts.tv_nsec = static_cast<long>(nsec % 1000000000ULL);
}

void stubDevicePause(ALCdevice *)
{
    g_audioPauseCalls.fetch_add(1);
}

void stubDeviceResume(ALCdevice *)
{
    g_audioResumeCalls.fetch_add(1);
}

} // namespace

extern "C" void hostSdlResetState(void)
{
    {
        std::lock_guard<std::mutex> lock(g_eventMutex);
        g_events.clear();
    }
    {
        std::lock_guard<std::mutex> lock(g_filterMutex);
        g_filter = nullptr;
        g_filterUserdata = nullptr;
    }
    g_filterCalls.store(0);
    g_audioPauseCalls.store(0);
    g_audioResumeCalls.store(0);
    g_condWaitDelayMs.store(0);
    g_nextUserEvent = 0x8000;
}

extern "C" int hostSdlFilterInstalled(void)
{
    std::lock_guard<std::mutex> lock(g_filterMutex);
    return g_filter != nullptr ? 1 : 0;
}

extern "C" int hostSdlFilterCalls(void)
{
    return g_filterCalls.load();
}

extern "C" int hostSdlAudioPauseCount(void)
{
    return g_audioPauseCalls.load();
}

extern "C" int hostSdlAudioResumeCount(void)
{
    return g_audioResumeCalls.load();
}

extern "C" void hostSdlResetAudioCounts(void)
{
    g_audioPauseCalls.store(0);
    g_audioResumeCalls.store(0);
}

extern "C" void hostSdlSetCondWaitDelayMs(int ms)
{
    g_condWaitDelayMs.store(ms < 0 ? 0 : ms);
}

extern "C" {

Uint32 SDL_RegisterEvents(int numevents)
{
    Uint32 base = g_nextUserEvent;
    g_nextUserEvent += static_cast<Uint32>(numevents);
    return base;
}

void SDL_SetEventFilter(SDL_EventFilter filter, void *userdata)
{
    std::lock_guard<std::mutex> lock(g_filterMutex);
    g_filter = filter;
    g_filterUserdata = userdata;
}

int SDL_PushEvent(SDL_Event *event)
{
    if (event == nullptr)
        return 0;
    event->common.timestamp = SDL_GetTicks();
    {
        std::lock_guard<std::mutex> lock(g_filterMutex);
        if (g_filter != nullptr) {
            g_filterCalls.fetch_add(1);
            if (!g_filter(g_filterUserdata, event))
                return 0;
        }
    }
    {
        std::lock_guard<std::mutex> lock(g_eventMutex);
        g_events.push_back(*event);
    }
    g_eventCv.notify_all();
    return 1;
}

int SDL_WaitEvent(SDL_Event *event)
{
    if (event == nullptr)
        return 0;
    std::unique_lock<std::mutex> lock(g_eventMutex);
    g_eventCv.wait(lock, [] { return !g_events.empty(); });
    *event = g_events.front();
    g_events.pop_front();
    return 1;
}

int SDL_PollEvent(SDL_Event *event)
{
    if (event == nullptr)
        return 0;
    std::lock_guard<std::mutex> lock(g_eventMutex);
    if (g_events.empty())
        return 0;
    *event = g_events.front();
    g_events.pop_front();
    return 1;
}

Uint32 SDL_GetTicks(void)
{
    static const auto start = std::chrono::steady_clock::now();
    const auto now = std::chrono::steady_clock::now();
    return static_cast<Uint32>(
        std::chrono::duration_cast<std::chrono::milliseconds>(now - start).count());
}

void SDL_Delay(Uint32 ms)
{
    std::this_thread::sleep_for(std::chrono::milliseconds(ms));
}

SDL_mutex *SDL_CreateMutex(void)
{
    SDL_mutex *m = new SDL_mutex();
    pthread_mutex_init(&m->mutex, nullptr);
    return m;
}

void SDL_DestroyMutex(SDL_mutex *mutex)
{
    if (mutex == nullptr)
        return;
    pthread_mutex_destroy(&mutex->mutex);
    delete mutex;
}

int SDL_LockMutex(SDL_mutex *mutex)
{
    return mutex != nullptr ? pthread_mutex_lock(&mutex->mutex) : -1;
}

int SDL_UnlockMutex(SDL_mutex *mutex)
{
    return mutex != nullptr ? pthread_mutex_unlock(&mutex->mutex) : -1;
}

SDL_cond *SDL_CreateCond(void)
{
    SDL_cond *c = new SDL_cond();
    pthread_cond_init(&c->cond, nullptr);
    return c;
}

void SDL_DestroyCond(SDL_cond *cond)
{
    if (cond == nullptr)
        return;
    pthread_cond_destroy(&cond->cond);
    delete cond;
}

int SDL_CondWait(SDL_cond *cond, SDL_mutex *mut)
{
    if (cond == nullptr || mut == nullptr)
        return -1;
    /* Optional test window: keep the caller's mutex held briefly before
     * sleeping, widening the schedule between checking `locked` and blocking
     * so a lost-wakeup regression is caught deterministically. */
    const int delayMs = g_condWaitDelayMs.load();
    if (delayMs > 0)
        SDL_Delay(static_cast<Uint32>(delayMs));
    return pthread_cond_wait(&cond->cond, &mut->mutex);
}

int SDL_CondWaitTimeout(SDL_cond *cond, SDL_mutex *mut, Uint32 ms)
{
    if (cond == nullptr || mut == nullptr)
        return -1;
    TimespecDeadline deadline;
    makeDeadline(&deadline, ms);
    return pthread_cond_timedwait(&cond->cond, &mut->mutex, &deadline.ts) == 0 ? 0 : -1;
}

int SDL_CondSignal(SDL_cond *cond)
{
    return cond != nullptr ? pthread_cond_signal(&cond->cond) : -1;
}

int SDL_CondBroadcast(SDL_cond *cond)
{
    return cond != nullptr ? pthread_cond_broadcast(&cond->cond) : -1;
}

int SDL_AtomicSet(SDL_atomic_t *a, int v)
{
    return __atomic_exchange_n(&a->value, v, __ATOMIC_SEQ_CST);
}

int SDL_AtomicGet(SDL_atomic_t *a)
{
    return __atomic_load_n(&a->value, __ATOMIC_SEQ_CST);
}

int SDL_AtomicAdd(SDL_atomic_t *a, int v)
{
    return __atomic_fetch_add(&a->value, v, __ATOMIC_SEQ_CST);
}

SDL_Thread *SDL_CreateThread(int (*fn)(void *), const char *, void *data)
{
    if (fn == nullptr)
        return nullptr;
    SDL_Thread *t = new SDL_Thread();
    t->thread = std::thread([t, fn, data] { t->result = fn(data); });
    return t;
}

void SDL_WaitThread(SDL_Thread *thread, int *status)
{
    if (thread == nullptr)
        return;
    if (thread->thread.joinable())
        thread->thread.join();
    if (status != nullptr)
        *status = thread->result;
    delete thread;
}

SDL_TimerID SDL_AddTimer(Uint32, Uint32 (*)(Uint32, void *), void *)
{
    return 0;
}

SDL_bool SDL_RemoveTimer(SDL_TimerID)
{
    return SDL_FALSE;
}

void SDL_StartTextInput(void) {}
void SDL_StopTextInput(void) {}
int SDL_SetTextInputRect(const SDL_Rect *) { return 0; }
int SDL_JoystickUpdate(void) { return 0; }
int SDL_NumJoysticks(void) { return 0; }
SDL_bool SDL_IsGameController(int) { return SDL_FALSE; }
SDL_GameController *SDL_GameControllerOpen(int) { return nullptr; }
void SDL_GameControllerClose(SDL_GameController *) {}
SDL_bool SDL_GameControllerGetAttached(SDL_GameController *) { return SDL_FALSE; }
int SDL_GameControllerAddMappingsFromRW(SDL_RWops *, int) { return 0; }

SDL_RWops *SDL_RWFromConstMem(const void *, int)
{
    static int dummy = 0;
    return reinterpret_cast<SDL_RWops *>(&dummy);
}

SDL_RWops *SDL_RWFromFile(const char *, const char *) { return nullptr; }
SDL_RWops *SDL_RWFromFP(FILE *, SDL_bool) { return nullptr; }
int SDL_RWclose(SDL_RWops *) { return 0; }
size_t SDL_RWread(SDL_RWops *, void *, size_t, size_t) { return 0; }
long SDL_RWsize(SDL_RWops *) { return 0; }

int SDL_Init(Uint32) { return 0; }
void SDL_Quit(void) {}
const char *SDL_GetError(void) { return ""; }
SDL_bool SDL_SetHint(const char *, const char *) { return SDL_TRUE; }
SDL_Window *SDL_CreateWindow(const char *, int, int, int, int, Uint32)
{
    static int dummy = 0;
    return reinterpret_cast<SDL_Window *>(&dummy);
}
void SDL_DestroyWindow(SDL_Window *) {}
void SDL_GetWindowSize(SDL_Window *, int *w, int *h)
{
    if (w) *w = 640;
    if (h) *h = 480;
}
void SDL_GetDrawableSize(SDL_Window *, int *w, int *h)
{
    if (w) *w = 640;
    if (h) *h = 480;
}
int SDL_GetDisplayMode(int, int, SDL_DisplayMode *mode)
{
    if (mode) {
        mode->format = 0;
        mode->w = 640;
        mode->h = 480;
        mode->refresh_rate = 60;
        mode->driverdata = nullptr;
    }
    return 0;
}
int SDL_GetDesktopDisplayMode(int, SDL_DisplayMode *mode)
{
    return SDL_GetDisplayMode(0, 0, mode);
}
int SDL_GetWindowDisplayIndex(SDL_Window *) { return 0; }
void SDL_SetWindowSize(SDL_Window *, int, int) {}
void SDL_SetWindowPosition(SDL_Window *, int, int) {}
void SDL_SetWindowTitle(SDL_Window *, const char *) {}
int SDL_SetWindowFullscreen(SDL_Window *, Uint32) { return 0; }
int SDL_ShowCursor(int) { return 0; }
SDL_Keycode SDL_GetKeyFromScancode(SDL_Scancode) { return 0; }
int SDL_ShowSimpleMessageBox(Uint32, const char *, const char *, SDL_Window *) { return 0; }

SDL_GLContext SDL_GL_CreateContext(SDL_Window *) { return nullptr; }
void SDL_GL_DeleteContext(SDL_GLContext) {}
void SDL_GL_GetDrawableSize(SDL_Window *w, int *dw, int *dh)
{
    SDL_GetDrawableSize(w, dw, dh);
}
int SDL_GL_SetSwapInterval(int) { return 0; }
int SDL_GL_SetAttribute(int, int) { return 0; }
void SDL_GL_SwapWindow(SDL_Window *) {}
int SDL_GL_SwapWindowWithResult(SDL_Window *) { return 0; }

/* AL / ALC subset used by eventthread.cpp */
ALCdevice *alcOpenDevice(const char *) { return reinterpret_cast<ALCdevice *>(0x1); }
ALCboolean alcCloseDevice(ALCdevice *) { return ALC_TRUE; }
const char *alcGetString(ALCdevice *, ALCenum param)
{
    if (param == ALC_EXTENSIONS)
        return "ALC_SOFT_pause_device";
    return "";
}
ALCproc alcGetProcAddress(ALCdevice *, const char *funcname)
{
    if (funcname == nullptr)
        return nullptr;
    if (std::string(funcname) == "alcDevicePauseSOFT")
        return reinterpret_cast<ALCproc>(&stubDevicePause);
    if (std::string(funcname) == "alcDeviceResumeSOFT")
        return reinterpret_cast<ALCproc>(&stubDeviceResume);
    return nullptr;
}

} // extern "C"
