// Host-side regression test for the JNI callback lifetime in nativeDestroy().
//
// Includes android/platform/mkxp_jni.cpp with a minimal JNI stub so the real
// nativeSetCallback/nativeDestroy/delivery code runs against a fake JNIEnv.
// Verifies:
//  - the callback global ref stays valid while nativeDestroy waits in
//    EngineController::destroy(5000), so error/exit callbacks reach Java;
//  - a concurrent nativeSetCallback during the wait replaces the ref safely;
//  - nativeDestroy releases and clears the callback only after destroy()
//    returns, deleting each global ref exactly once.

#include "../platform/mkxp_jni.cpp"

#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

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

struct FakeRef : _jobject {
    int id = 0;
};

struct FakeJNIEnv : JNIEnv {
    std::mutex mutex;
    std::set<jobject> globals;
    std::map<std::string, jmethodID> methods;
    std::vector<std::string> events;
    int globalCreates = 0;
    int globalDeletes = 0;
    int doubleDeletes = 0;
    int callbackCalls = 0;
    int callbackCallsWithLiveGlobal = 0;
    jmethodID lastMethod = nullptr;
    int lastMethodTag = 0;

    jobject NewGlobalRef(jobject obj) override
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (obj == nullptr)
            return nullptr;
        ++globalCreates;
        globals.insert(obj);
        return obj;
    }

    void DeleteGlobalRef(jobject ref) override
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (ref == nullptr)
            return;
        auto it = globals.find(ref);
        if (it == globals.end()) {
            ++doubleDeletes;
            return;
        }
        globals.erase(it);
        ++globalDeletes;
        FakeRef *fake = static_cast<FakeRef *>(ref);
        events.push_back("delete:" + std::to_string(fake->id));
    }

    jobject NewLocalRef(jobject ref) override
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (ref == nullptr || globals.find(ref) == globals.end())
            return nullptr;
        return ref;
    }

    void DeleteLocalRef(jobject) override {}

    jclass GetObjectClass(jobject) override
    {
        static FakeRef cls;
        cls.id = 9000;
        return &cls;
    }

    jmethodID GetMethodID(jclass, const char *name, const char *) override
    {
        std::lock_guard<std::mutex> lock(mutex);
        auto it = methods.find(name);
        if (it != methods.end())
            return it->second;
        jmethodID id = reinterpret_cast<jmethodID>(static_cast<intptr_t>(methods.size() + 1));
        methods[name] = id;
        return id;
    }

    jboolean ExceptionCheck() override { return JNI_FALSE; }
    void ExceptionClear() override {}

    void CallVoidMethod(jobject obj, jmethodID method, ...) override
    {
        std::lock_guard<std::mutex> lock(mutex);
        ++callbackCalls;
        lastMethod = method;
        FakeRef *fake = static_cast<FakeRef *>(obj);
        if (obj != nullptr && globals.find(obj) != globals.end()) {
            ++callbackCallsWithLiveGlobal;
            events.push_back("call:" + std::to_string(fake->id));
        } else {
            events.push_back("call-invalid");
        }
    }

    jint CallIntMethod(jobject, jmethodID, ...) override { return 0; }

    jstring NewString(const jchar *, jsize) override
    {
        static FakeRef str;
        str.id = 8000;
        return &str;
    }

    jsize GetStringLength(jstring) override { return 0; }
    const jchar *GetStringChars(jstring, jboolean *) override { return nullptr; }
    void ReleaseStringChars(jstring, const jchar *) override {}
    jsize GetArrayLength(jobjectArray) override { return 0; }
    jobject GetObjectArrayElement(jobjectArray, jsize) override { return nullptr; }
};

struct FakeJavaVM : JavaVM {
    explicit FakeJavaVM(JNIEnv *env) : env_(env) {}
    jint GetEnv(void **env, jint) override
    {
        *env = env_;
        return JNI_OK;
    }
    jint AttachCurrentThread(JNIEnv **env, void *) override
    {
        *env = env_;
        return JNI_OK;
    }
    jint DetachCurrentThread() override { return JNI_OK; }

    JNIEnv *env_;
};

FakeJNIEnv *g_env = nullptr;

struct FakeState {
    std::mutex mutex;
    std::condition_variable cv;
    bool published = false;
    bool exitRequested = false;
    bool callbackRetainedDuringWait = false;
    std::function<void()> duringWait;
};

FakeState *g_state = nullptr;

void fakeRequestExit(void *ctx)
{
    FakeState *state = static_cast<FakeState *>(ctx);
    std::lock_guard<std::mutex> lock(state->mutex);
    state->exitRequested = true;
    state->cv.notify_all();
}

bool fakeSendKey(void *, int, bool) { return true; }
bool fakeSendTouch(void *, int, float, float) { return true; }
bool fakeSendMouseButton(void *, int, bool) { return true; }
bool fakeSendMouseMove(void *, float, float) { return true; }
void fakeSetSurface(void *, void *, uint64_t, int, int) {}
void fakeRequestPause(void *) {}
void fakeRequestResume(void *) {}

int fakeEntry(const mkxp_host::EngineRunRequest &request,
              const mkxp_host::EngineCallbacks &callbacks,
              mkxp_host::EngineControlChannel &control)
{
    FakeState *state = g_state;
    mkxp_host::EngineControl table;
    table.context = state;
    table.requestPause = fakeRequestPause;
    table.requestResume = fakeRequestResume;
    table.requestExit = fakeRequestExit;
    table.sendKey = fakeSendKey;
    table.sendTouch = fakeSendTouch;
    table.sendMouseButton = fakeSendMouseButton;
    table.sendMouseMove = fakeSendMouseMove;
    table.setSurface = fakeSetSurface;
    control.publish(state, table);

    {
        std::unique_lock<std::mutex> lock(state->mutex);
        if (control.takePendingExit())
            state->exitRequested = true;
        state->published = true;
        state->cv.notify_all();
        state->cv.wait(lock, [state] { return state->exitRequested; });
    }
    if (state->duringWait)
        state->duringWait();
    callbacks.onError(request.launch.sessionId, 0, mkxp_host::ENGINE_STUCK,
                      "ENGINE_STUCK");
    return 0;
}

std::string tempRoot;

std::string makeDir(const std::string &relative)
{
    const std::string path = tempRoot + "/" + relative;
    ::mkdir(path.c_str(), 0755);
    return path;
}

mkxp_host::LaunchRequest validRequest()
{
    mkxp_host::LaunchRequest request;
    request.sessionId = "jni-lifetime-session-0123456789";
    request.gameRoot = makeDir("game");
    request.overlayRoot = makeDir("overlay");
    request.runtimeRoot = makeDir("runtime");
    request.rgssMode = mkxp_host::RGSS3;
    request.managedConfigJson = "{}";
    request.windowTitle = "JNI Lifetime Test";
    request.width = 640;
    request.height = 480;
    return request;
}

void testDestroyKeepsCallbackDuringWaitAndHandlesConcurrentSetter()
{
    FakeJNIEnv env;
    g_env = &env;
    FakeJavaVM vm(&env);
    CHECK(JNI_OnLoad(&vm, nullptr) == JNI_VERSION_1_6);

    FakeRef cb1;
    cb1.id = 1;
    FakeRef cb2;
    cb2.id = 2;
    Java_com_core_mkxp_NativeMkxp_nativeSetCallback(&env, nullptr, &cb1);
    {
        std::lock_guard<std::mutex> lock(env.mutex);
        CHECK(env.globals.size() == 1);
        CHECK(env.globals.count(&cb1) == 1);
    }

    FakeState state;
    g_state = &state;
    state.duringWait = [&env, &state, &cb1, &cb2]() {
        {
            std::lock_guard<std::mutex> lock(g_runtime.mutex);
            state.callbackRetainedDuringWait =
                g_runtime.callbacks.ref == &cb1 && g_runtime.callbacks.onError != nullptr;
        }
        // Simulate a concurrent nativeSetCallback while nativeDestroy is
        // blocked in controller->destroy(5000). The new global ref must be
        // used by a callback delivered during the wait and released exactly
        // once afterwards. deliverError is called directly here to isolate
        // the JNI lifetime from SessionGate terminal-state filtering.
        Java_com_core_mkxp_NativeMkxp_nativeSetCallback(&env, nullptr, &cb2);
        deliverError("jni-lifetime-session-0123456789", 0, mkxp_host::ENGINE_STUCK,
                     "ENGINE_STUCK");
    };

    std::shared_ptr<Session> session(new Session());
    session->controller.reset(new mkxp_host::EngineController(
        session->gate, makeEngineCallbacks(), fakeEntry));
    CHECK(session->controller->prepare(validRequest(), "{}") == mkxp_host::OK);
    CHECK(session->controller->attachSurface(1, reinterpret_cast<void *>(0x1000), 640, 480));
    CHECK(session->controller->start());
    {
        std::unique_lock<std::mutex> lock(state.mutex);
        CHECK(state.cv.wait_for(lock, std::chrono::milliseconds(2000),
                                [&state] { return state.published; }));
    }
    {
        std::lock_guard<std::mutex> lock(g_runtime.mutex);
        g_runtime.session = session;
    }

    const jboolean joined = Java_com_core_mkxp_NativeMkxp_nativeDestroy(&env, nullptr);
    CHECK(joined == JNI_TRUE);
    CHECK(state.callbackRetainedDuringWait);

    {
        std::lock_guard<std::mutex> lock(env.mutex);
        CHECK(env.doubleDeletes == 0);
        CHECK(env.callbackCalls == 1);
        CHECK(env.callbackCallsWithLiveGlobal == 1);
        CHECK(env.globalDeletes == 2);
        CHECK(env.globals.empty());
        // cb1 was deleted by nativeSetCallback; the error callback arrived
        // while cb2 was still installed; cb2 was deleted after destroy().
        CHECK(env.events.size() == 3);
        CHECK(env.events[0] == "delete:1");
        CHECK(env.events[1] == "call:2");
        CHECK(env.events[2] == "delete:2");
    }
    {
        std::lock_guard<std::mutex> lock(g_runtime.mutex);
        CHECK(g_runtime.session == nullptr);
        CHECK(g_runtime.callbacks.ref == nullptr);
        CHECK(g_runtime.callbacks.onError == nullptr);
    }
}

void testEmptyDestroyStillReleasesCallback()
{
    FakeJNIEnv env;
    g_env = &env;
    FakeJavaVM vm(&env);
    CHECK(JNI_OnLoad(&vm, nullptr) == JNI_VERSION_1_6);

    FakeRef cb;
    cb.id = 3;
    Java_com_core_mkxp_NativeMkxp_nativeSetCallback(&env, nullptr, &cb);
    const jboolean joined = Java_com_core_mkxp_NativeMkxp_nativeDestroy(&env, nullptr);
    CHECK(joined == JNI_TRUE);
    {
        std::lock_guard<std::mutex> lock(env.mutex);
        CHECK(env.doubleDeletes == 0);
        CHECK(env.globalDeletes == 1);
        CHECK(env.globals.empty());
    }
    {
        std::lock_guard<std::mutex> lock(g_runtime.mutex);
        CHECK(g_runtime.callbacks.ref == nullptr);
    }
}

} // namespace

int main()
{
    char tmpl[] = "/tmp/mkxp-jni-test-XXXXXX";
    char *root = ::mkdtemp(tmpl);
    if (root == nullptr) {
        std::fprintf(stderr, "mkdtemp failed\n");
        return 2;
    }
    tempRoot = root;
    testDestroyKeepsCallbackDuringWaitAndHandlesConcurrentSetter();
    testEmptyDestroyStillReleasesCallback();
    std::string cleanup = "rm -rf '" + tempRoot + "'";
    (void)std::system(cleanup.c_str());
    if (g_failures != 0) {
        std::fprintf(stderr, "%d check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("mkxp_jni_callback_test: OK\n");
    return 0;
}
