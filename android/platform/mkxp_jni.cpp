/*
 * mkxp_jni.cpp
 *
 * JNI surface for com.core.mkxp.NativeMkxp.
 *
 * Threading:
 *  - Java calls nativeCreate/Start/AttachSurface/DetachSurface/Pause/Resume/
 *    RequestExit/Destroy/input on its main thread.
 *  - The engine itself runs on SDLActivity's single SDLMain thread via the
 *    exported SDL_main entry (mkxp_android.cpp), which calls
 *    mkxp_jni_run_prepared_sdl_main(). This file never spawns a second engine
 *    worker thread.
 *  - Engine callbacks arrive on the SDL/RGSS threads; they attach to the JVM
 *    for the duration of the callback. onMessageBox blocks the native thread
 *    while the Java host shows SdlMessageBox (KrDialogStyle) on the UI thread;
 *    the host calls SdlMessageBox.close()/MkxpMessageBox.destroy() on the UI
 *    thread before nativeDestroy() so a pending dialog releases the native
 *    thread.
 *
 * No raw paths, script content, exception text or credentials are logged here.
 */

#include <jni.h>
#include <android/log.h>
#include <android/native_window.h>
#include <android/native_window_jni.h>

#include "mkxp_engine_bridge.h"
#include "mkxp_host_contract.h"
#include "mkxp_managed_config.h"
#include "mkxp_utf8.h"

#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace {

const char *const TAG = "MkxpHost";
const jsize kMaxArrayItems = 32;

JavaVM *g_vm = nullptr;

struct JniCallbacks {
    jobject ref = nullptr;
    jmethodID onFirstFrame = nullptr;
    jmethodID onError = nullptr;
    jmethodID onExit = nullptr;
    jmethodID onMessageBox = nullptr;
};

struct Session {
    mkxp_host::SessionGate gate;
    std::unique_ptr<mkxp_host::EngineController> controller;
};

struct RuntimeState {
    std::mutex mutex;
    std::shared_ptr<Session> session;
    JniCallbacks callbacks;
    ANativeWindow *nativeWindow = nullptr;
};

RuntimeState g_runtime;

class EnvScope {
public:
    EnvScope()
    {
        if (g_vm == nullptr)
            return;
        jint status = g_vm->GetEnv(reinterpret_cast<void **>(&env_), JNI_VERSION_1_6);
        if (status == JNI_EDETACHED) {
            if (g_vm->AttachCurrentThread(&env_, nullptr) == JNI_OK) {
                attached_ = true;
                ok_ = true;
            }
        } else if (status == JNI_OK) {
            ok_ = true;
        }
    }

    ~EnvScope()
    {
        if (attached_ && g_vm != nullptr)
            g_vm->DetachCurrentThread();
    }

    JNIEnv *env() const { return ok_ ? env_ : nullptr; }

private:
    JNIEnv *env_ = nullptr;
    bool attached_ = false;
    bool ok_ = false;
};

void clearPendingException(JNIEnv *env, const char *what)
{
    if (env != nullptr && env->ExceptionCheck()) {
        env->ExceptionClear();
        __android_log_print(ANDROID_LOG_WARN, TAG, "%s; cleared", what);
    }
}

bool jstringToStd(JNIEnv *env, jstring value, std::string *out)
{
    if (env == nullptr || value == nullptr || out == nullptr)
        return false;
    const jsize length = env->GetStringLength(value);
    if (length < 0) {
        clearPendingException(env, "GetStringLength failed");
        return false;
    }
    const jchar *chars = env->GetStringChars(value, nullptr);
    if (chars == nullptr) {
        /* GetStringChars can fail with a pending OutOfMemoryError; clear it
         * so the JNI caller returns a typed error instead of propagating an
         * exception with a half-built request. */
        clearPendingException(env, "GetStringChars failed");
        return false;
    }
    const bool ok = mkxp_host::utf16ToUtf8(
        reinterpret_cast<const uint16_t *>(chars), static_cast<size_t>(length), out);
    env->ReleaseStringChars(value, chars);
    return ok;
}

bool jstringArrayToStd(JNIEnv *env, jobjectArray array, std::vector<std::string> *out)
{
    if (env == nullptr || out == nullptr)
        return false;
    out->clear();
    if (array == nullptr)
        return true;
    const jsize count = env->GetArrayLength(array);
    if (count < 0 || count > kMaxArrayItems) {
        clearPendingException(env, "GetArrayLength failed");
        return false;
    }
    out->reserve(static_cast<size_t>(count));
    for (jsize i = 0; i < count; ++i) {
        jstring item = static_cast<jstring>(env->GetObjectArrayElement(array, i));
        if (item == nullptr) {
            clearPendingException(env, "GetObjectArrayElement failed");
            return false;
        }
        std::string value;
        const bool ok = jstringToStd(env, item, &value);
        env->DeleteLocalRef(item);
        if (!ok)
            return false;
        out->push_back(value);
    }
    return true;
}

jstring newJavaString(JNIEnv *env, const std::string &value)
{
    std::vector<uint16_t> units;
    if (!mkxp_host::utf8ToUtf16(value, &units)) {
        units.clear();
        units.push_back(0xfffd);
    }
    std::vector<jchar> chars(units.begin(), units.end());
    jchar dummy = 0;
    return env->NewString(chars.empty() ? &dummy : chars.data(),
                          static_cast<jsize>(chars.size()));
}

void clearJniException(JNIEnv *env)
{
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        __android_log_print(ANDROID_LOG_WARN, TAG, "callback threw; cleared");
    }
}

void deliverFirstFrame(const std::string &session, uint64_t generation)
{
    EnvScope scope;
    JNIEnv *env = scope.env();
    if (env == nullptr)
        return;
    jobject callback = nullptr;
    jmethodID method = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_runtime.mutex);
        if (g_runtime.callbacks.ref != nullptr && g_runtime.callbacks.onFirstFrame != nullptr) {
            callback = env->NewLocalRef(g_runtime.callbacks.ref);
            method = g_runtime.callbacks.onFirstFrame;
        }
    }
    if (callback == nullptr || method == nullptr)
        return;
    jstring jSession = newJavaString(env, session);
    env->CallVoidMethod(callback, method, jSession, static_cast<jlong>(generation));
    env->DeleteLocalRef(jSession);
    env->DeleteLocalRef(callback);
    clearJniException(env);
}

void deliverError(const std::string &session, uint64_t generation, mkxp_host::ErrorCode code,
                  const char *stage)
{
    EnvScope scope;
    JNIEnv *env = scope.env();
    if (env == nullptr)
        return;
    jobject callback = nullptr;
    jmethodID method = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_runtime.mutex);
        if (g_runtime.callbacks.ref != nullptr && g_runtime.callbacks.onError != nullptr) {
            callback = env->NewLocalRef(g_runtime.callbacks.ref);
            method = g_runtime.callbacks.onError;
        }
    }
    if (callback == nullptr || method == nullptr)
        return;
    jstring jSession = newJavaString(env, session);
    jstring jStage = newJavaString(env, stage != nullptr ? stage : "");
    env->CallVoidMethod(callback, method, jSession, static_cast<jlong>(generation),
                        static_cast<jint>(code), jStage);
    env->DeleteLocalRef(jSession);
    env->DeleteLocalRef(jStage);
    env->DeleteLocalRef(callback);
    clearJniException(env);
}

void deliverExit(const std::string &session, uint64_t generation, mkxp_host::ExitReason reason,
                 int exitCode)
{
    EnvScope scope;
    JNIEnv *env = scope.env();
    if (env == nullptr)
        return;
    jobject callback = nullptr;
    jmethodID method = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_runtime.mutex);
        if (g_runtime.callbacks.ref != nullptr && g_runtime.callbacks.onExit != nullptr) {
            callback = env->NewLocalRef(g_runtime.callbacks.ref);
            method = g_runtime.callbacks.onExit;
        }
    }
    if (callback == nullptr || method == nullptr)
        return;
    jstring jSession = newJavaString(env, session);
    env->CallVoidMethod(callback, method, jSession, static_cast<jlong>(generation),
                        static_cast<jint>(reason), static_cast<jint>(exitCode));
    env->DeleteLocalRef(jSession);
    env->DeleteLocalRef(callback);
    clearJniException(env);
}

int deliverMessageBox(const std::string &session, const char *title, const char *message,
                      int flags)
{
    EnvScope scope;
    JNIEnv *env = scope.env();
    if (env == nullptr)
        return -1;
    jobject callback = nullptr;
    jmethodID method = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_runtime.mutex);
        if (g_runtime.callbacks.ref != nullptr && g_runtime.callbacks.onMessageBox != nullptr) {
            callback = env->NewLocalRef(g_runtime.callbacks.ref);
            method = g_runtime.callbacks.onMessageBox;
        }
    }
    if (callback == nullptr || method == nullptr)
        return -1;
    jstring jSession = newJavaString(env, session);
    jstring jTitle = newJavaString(env, title != nullptr ? title : "");
    jstring jMessage = newJavaString(env, message != nullptr ? message : "");
    const jint result = env->CallIntMethod(callback, method, jSession, jTitle, jMessage,
                                           static_cast<jint>(flags));
    env->DeleteLocalRef(jSession);
    env->DeleteLocalRef(jTitle);
    env->DeleteLocalRef(jMessage);
    env->DeleteLocalRef(callback);
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        __android_log_print(ANDROID_LOG_WARN, TAG, "message box callback threw; cleared");
        return -1;
    }
    return static_cast<int>(result);
}

mkxp_host::EngineCallbacks makeEngineCallbacks()
{
    mkxp_host::EngineCallbacks callbacks;
    callbacks.onFirstFrame = [](const std::string &session, uint64_t generation) -> bool {
        deliverFirstFrame(session, generation);
        return true;
    };
    callbacks.onError = [](const std::string &session, uint64_t generation,
                           mkxp_host::ErrorCode code, const char *stage) {
        deliverError(session, generation, code, stage);
    };
    callbacks.onExit = [](const std::string &session, uint64_t generation,
                          mkxp_host::ExitReason reason, int exitCode) {
        deliverExit(session, generation, reason, exitCode);
    };
    callbacks.onMessageBox = [](const std::string &session, const char *title,
                                const char *message, int flags) {
        return deliverMessageBox(session, title, message, flags);
    };
    return callbacks;
}

std::shared_ptr<Session> currentSession()
{
    std::lock_guard<std::mutex> lock(g_runtime.mutex);
    return g_runtime.session;
}

} // namespace

extern "C" JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM *vm, void *)
{
    g_vm = vm;
    return JNI_VERSION_1_6;
}

/*
 * Entry called by libmkxp-z.so's SDL_main when SDLActivity starts its single
 * SDLMain thread. Sets *handled to 1 only when a host session was prepared by
 * nativeCreate(); otherwise SDL_main falls back to the legacy M0 entry.
 */
extern "C" int mkxp_jni_run_prepared_sdl_main(int *handled)
{
    if (handled != nullptr)
        *handled = 0;
    std::shared_ptr<Session> session = currentSession();
    if (!session || !session->controller)
        return 0;
    if (handled != nullptr)
        *handled = 1;
    return session->controller->runOnCallingThread();
}

extern "C" JNIEXPORT jint JNICALL
Java_com_core_mkxp_NativeMkxp_nativeCreate(
    JNIEnv *env, jclass, jstring jSessionId, jstring jGameRoot, jstring jOverlayRoot,
    jstring jRuntimeRoot, jobjectArray jRtpRoots, jobjectArray jFontRoots,
    jobjectArray jPreloadScripts, jobjectArray jRubyLoadpaths, jint jRgssMode,
    jstring jManagedConfigJson, jstring jWindowTitle, jint jWidth, jint jHeight)
{
    mkxp_host::LaunchRequest request;
    std::string managedJson;
    if (!jstringToStd(env, jSessionId, &request.sessionId) ||
        !jstringToStd(env, jGameRoot, &request.gameRoot) ||
        !jstringToStd(env, jOverlayRoot, &request.overlayRoot) ||
        !jstringToStd(env, jRuntimeRoot, &request.runtimeRoot) ||
        !jstringToStd(env, jManagedConfigJson, &managedJson) ||
        !jstringToStd(env, jWindowTitle, &request.windowTitle) ||
        !jstringArrayToStd(env, jRtpRoots, &request.rtpRoots) ||
        !jstringArrayToStd(env, jFontRoots, &request.fontRoots) ||
        !jstringArrayToStd(env, jPreloadScripts, &request.preloadScripts) ||
        !jstringArrayToStd(env, jRubyLoadpaths, &request.rubyLoadpaths)) {
        return static_cast<jint>(mkxp_host::INVALID_ARGUMENT);
    }
    request.rgssMode = static_cast<int>(jRgssMode);
    request.width = static_cast<int>(jWidth);
    request.height = static_cast<int>(jHeight);

    const mkxp_host::ManagedConfigResult config =
        mkxp_host::sanitizeManagedConfig(managedJson);
    if (config.error != mkxp_host::OK)
        return static_cast<jint>(config.error);
    request.managedConfigJson = config.sanitizedJson;

    {
        std::lock_guard<std::mutex> lock(g_runtime.mutex);
        if (g_runtime.session != nullptr)
            return static_cast<jint>(mkxp_host::SESSION_CONFLICT);
    }

    std::shared_ptr<Session> session(new Session());
    session->controller.reset(new mkxp_host::EngineController(
        session->gate, makeEngineCallbacks()));
    std::string detail;
    const mkxp_host::ErrorCode error =
        session->controller->prepare(request, config.sanitizedJson, &detail);
    if (error != mkxp_host::OK)
        return static_cast<jint>(error);

    {
        std::lock_guard<std::mutex> lock(g_runtime.mutex);
        if (g_runtime.session != nullptr)
            return static_cast<jint>(mkxp_host::SESSION_CONFLICT);
        g_runtime.session = session;
    }
    __android_log_print(ANDROID_LOG_INFO, TAG, "nativeCreate ok rgss=%d", request.rgssMode);
    return static_cast<jint>(mkxp_host::OK);
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_core_mkxp_NativeMkxp_nativeStart(JNIEnv *, jclass)
{
    std::shared_ptr<Session> session = currentSession();
    if (!session || !session->controller)
        return JNI_FALSE;
    return session->controller->markStarted() ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT void JNICALL
Java_com_core_mkxp_NativeMkxp_nativeSetCallback(JNIEnv *env, jclass, jobject callback)
{
    jobject newRef = nullptr;
    jmethodID firstFrame = nullptr;
    jmethodID errorMethod = nullptr;
    jmethodID exitMethod = nullptr;
    jmethodID messageBox = nullptr;
    if (callback != nullptr) {
        newRef = env->NewGlobalRef(callback);
        if (newRef == nullptr) {
            clearPendingException(env, "NewGlobalRef failed");
            __android_log_print(ANDROID_LOG_ERROR, TAG, "callback global ref failed");
            return;
        }
        jclass cls = env->GetObjectClass(callback);
        if (cls == nullptr) {
            clearPendingException(env, "GetObjectClass failed");
            __android_log_print(ANDROID_LOG_ERROR, TAG, "callback contract mismatch");
            env->DeleteGlobalRef(newRef);
            return;
        }
        auto lookup = [&](const char *name, const char *signature) -> jmethodID {
            jmethodID method = env->GetMethodID(cls, name, signature);
            if (env->ExceptionCheck() || method == nullptr) {
                clearPendingException(env, "GetMethodID failed");
                return nullptr;
            }
            return method;
        };
        firstFrame = lookup("onFirstFrame", "(Ljava/lang/String;J)V");
        if (firstFrame != nullptr)
            errorMethod = lookup("onError", "(Ljava/lang/String;JILjava/lang/String;)V");
        if (errorMethod != nullptr)
            exitMethod = lookup("onExit", "(Ljava/lang/String;JII)V");
        if (exitMethod != nullptr)
            messageBox = lookup("onMessageBox",
                                "(Ljava/lang/String;Ljava/lang/String;"
                                "Ljava/lang/String;I)I");
        env->DeleteLocalRef(cls);
        if (firstFrame == nullptr || errorMethod == nullptr || exitMethod == nullptr ||
            messageBox == nullptr) {
            __android_log_print(ANDROID_LOG_ERROR, TAG, "callback contract mismatch");
            env->DeleteGlobalRef(newRef);
            return;
        }
    }

    jobject oldRef = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_runtime.mutex);
        oldRef = g_runtime.callbacks.ref;
        g_runtime.callbacks.ref = newRef;
        g_runtime.callbacks.onFirstFrame = firstFrame;
        g_runtime.callbacks.onError = errorMethod;
        g_runtime.callbacks.onExit = exitMethod;
        g_runtime.callbacks.onMessageBox = messageBox;
    }
    if (oldRef != nullptr)
        env->DeleteGlobalRef(oldRef);
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_core_mkxp_NativeMkxp_nativeAttachSurface(JNIEnv *env, jclass, jobject surface,
                                                  jlong generation, jint width, jint height)
{
    if (surface == nullptr || generation <= 0)
        return JNI_FALSE;
    std::shared_ptr<Session> session = currentSession();
    if (!session || !session->controller)
        return JNI_FALSE;
    ANativeWindow *window = ANativeWindow_fromSurface(env, surface);
    if (window == nullptr)
        return JNI_FALSE;
    ANativeWindow *previous = nullptr;
    const bool accepted = session->controller->attachSurface(
        static_cast<uint64_t>(generation), window, width, height);
    if (accepted) {
        std::lock_guard<std::mutex> lock(g_runtime.mutex);
        previous = g_runtime.nativeWindow;
        g_runtime.nativeWindow = window;
    } else {
        ANativeWindow_release(window);
        return JNI_FALSE;
    }
    if (previous != nullptr)
        ANativeWindow_release(previous);
    return JNI_TRUE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_core_mkxp_NativeMkxp_nativeDetachSurface(JNIEnv *, jclass, jlong generation)
{
    std::shared_ptr<Session> session = currentSession();
    if (!session || !session->controller)
        return JNI_FALSE;
    ANativeWindow *previous = nullptr;
    const bool accepted =
        session->controller->detachSurface(static_cast<uint64_t>(generation));
    if (accepted) {
        std::lock_guard<std::mutex> lock(g_runtime.mutex);
        previous = g_runtime.nativeWindow;
        g_runtime.nativeWindow = nullptr;
    }
    if (previous != nullptr)
        ANativeWindow_release(previous);
    return accepted ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_core_mkxp_NativeMkxp_nativePause(JNIEnv *, jclass)
{
    std::shared_ptr<Session> session = currentSession();
    if (!session || !session->controller)
        return JNI_FALSE;
    return session->controller->pause() ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_core_mkxp_NativeMkxp_nativeResume(JNIEnv *, jclass)
{
    std::shared_ptr<Session> session = currentSession();
    if (!session || !session->controller)
        return JNI_FALSE;
    return session->controller->resume() ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_core_mkxp_NativeMkxp_nativeRequestExit(JNIEnv *, jclass)
{
    std::shared_ptr<Session> session = currentSession();
    if (!session || !session->controller)
        return JNI_FALSE;
    return session->controller->requestExit() ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_core_mkxp_NativeMkxp_nativeSendKey(JNIEnv *, jclass, jint scancode, jboolean down)
{
    std::shared_ptr<Session> session = currentSession();
    if (!session || !session->controller)
        return JNI_FALSE;
    return session->controller->sendKey(static_cast<int>(scancode), down == JNI_TRUE)
               ? JNI_TRUE
               : JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_core_mkxp_NativeMkxp_nativeSendTouch(JNIEnv *, jclass, jint phase, jfloat x, jfloat y)
{
    std::shared_ptr<Session> session = currentSession();
    if (!session || !session->controller)
        return JNI_FALSE;
    return session->controller->sendTouch(static_cast<int>(phase), x, y) ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_core_mkxp_NativeMkxp_nativeSendMouseButton(JNIEnv *, jclass, jint button, jboolean down)
{
    std::shared_ptr<Session> session = currentSession();
    if (!session || !session->controller)
        return JNI_FALSE;
    return session->controller->sendMouseButton(static_cast<int>(button), down == JNI_TRUE)
               ? JNI_TRUE
               : JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_core_mkxp_NativeMkxp_nativeSendMouseMove(JNIEnv *, jclass, jfloat x, jfloat y)
{
    std::shared_ptr<Session> session = currentSession();
    if (!session || !session->controller)
        return JNI_FALSE;
    return session->controller->sendMouseMove(x, y) ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_core_mkxp_NativeMkxp_nativeDestroy(JNIEnv *env, jclass)
{
    std::shared_ptr<Session> session;
    ANativeWindow *window = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_runtime.mutex);
        session = g_runtime.session;
        g_runtime.session.reset();
        window = g_runtime.nativeWindow;
        g_runtime.nativeWindow = nullptr;
        /* Keep callbacks installed while destroy() waits: error/stuck exit
         * callbacks emitted by the worker during the join window must still
         * reach Java. They are released below after destroy() returns. */
    }
    if (window != nullptr)
        ANativeWindow_release(window);

    bool joined = true;
    bool hadSession = session && session->controller;
    if (!hadSession) {
        __android_log_print(ANDROID_LOG_INFO, TAG, "nativeDestroy empty");
    } else {
        joined = session->controller->destroy(5000);
        if (joined) {
            __android_log_print(ANDROID_LOG_INFO, TAG, "nativeDestroy joined");
        } else {
            /*
             * The engine is still alive (stuck RGSS script or blocked native call).
             * Keep the session and controller leaked because the SDL thread still
             * references them; the Activity terminates the process instead of
             * detaching or destroying the live worker.
             */
            std::lock_guard<std::mutex> lock(g_runtime.mutex);
            if (!g_runtime.session)
                g_runtime.session = session;
            __android_log_print(ANDROID_LOG_WARN, TAG, "nativeDestroy timeout; keeping live engine");
        }
    }

    /* Release the callback global ref only after destroy() has returned. The
     * swap under g_runtime.mutex serializes with nativeSetCallback() and the
     * delivery helpers (which take a local ref under the same lock), so each
     * global ref is deleted exactly once and no in-flight delivery sees a
     * dangling ref. */
    jobject callbackRef = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_runtime.mutex);
        callbackRef = g_runtime.callbacks.ref;
        g_runtime.callbacks = JniCallbacks();
    }
    if (callbackRef != nullptr && env != nullptr)
        env->DeleteGlobalRef(callbackRef);

    if (!hadSession)
        return JNI_TRUE;
    return joined ? JNI_TRUE : JNI_FALSE;
}
