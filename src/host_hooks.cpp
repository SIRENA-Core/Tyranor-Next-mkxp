/*
 * host_hooks.cpp
 *
 * Thread-safe storage for the Android host sink. Callbacks are copied under the
 * lock and invoked after releasing it, so a sink may uninstall itself safely.
 */

#include "host_hooks.h"

#include <mutex>

namespace {

struct HookState {
    std::mutex mutex;
    bool installed = false;
    mkxp_host_hooks::Sink sink = {};
};

HookState &state()
{
    static HookState instance;
    return instance;
}

} // namespace

namespace mkxp_host_hooks {

void install(const Sink *sink)
{
    HookState &s = state();
    std::lock_guard<std::mutex> lock(s.mutex);
    if (sink == nullptr) {
        s.installed = false;
        s.sink = Sink();
        return;
    }
    s.sink = *sink;
    s.installed = true;
}

void uninstall()
{
    install(nullptr);
}

bool hasMessageBox()
{
    HookState &s = state();
    std::lock_guard<std::mutex> lock(s.mutex);
    return s.installed && s.sink.message_box != nullptr;
}

int showMessageBox(const char *title, const char *body, int flags)
{
    Sink copy;
    {
        HookState &s = state();
        std::lock_guard<std::mutex> lock(s.mutex);
        if (!s.installed || s.sink.message_box == nullptr)
            return -1;
        copy = s.sink;
    }
    return copy.message_box(copy.user, title, body, flags);
}

void notifyFramePresented(void *window)
{
    Sink copy;
    {
        HookState &s = state();
        std::lock_guard<std::mutex> lock(s.mutex);
        if (!s.installed || s.sink.frame_presented == nullptr)
            return;
        copy = s.sink;
    }
    copy.frame_presented(copy.user, window);
}

void notifyScriptError(int code, const char *stage)
{
    Sink copy;
    {
        HookState &s = state();
        std::lock_guard<std::mutex> lock(s.mutex);
        if (!s.installed || s.sink.script_error == nullptr)
            return;
        copy = s.sink;
    }
    copy.script_error(copy.user, code, stage);
}

bool allowProcessLaunch()
{
    Sink copy;
    {
        HookState &s = state();
        std::lock_guard<std::mutex> lock(s.mutex);
        if (!s.installed || s.sink.allow_process_launch == nullptr)
            return true;
        copy = s.sink;
    }
    return copy.allow_process_launch(copy.user);
}

bool allowMountPath(const char *path)
{
    Sink copy;
    {
        HookState &s = state();
        std::lock_guard<std::mutex> lock(s.mutex);
        if (!s.installed || s.sink.allow_mount_path == nullptr)
            return true;
        copy = s.sink;
    }
    return copy.allow_mount_path(copy.user, path);
}

} // namespace mkxp_host_hooks
