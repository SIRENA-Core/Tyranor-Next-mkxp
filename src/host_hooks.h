/*
 * host_hooks.h
 *
 * Tyranor Android host hook layer (minimal upstream modification).
 *
 * Upstream code calls these hooks at a few unavoidable boundaries:
 *  - real game frame presented (Graphics::swapGLBufferImpl, never the initial clear);
 *  - typed script/runtime failures (binding-mri.cpp);
 *  - blocking host message boxes (EventThread REQUEST_MESSAGEBOX);
 *  - capability policy for System.launch / System.mount.
 *
 * Desktop builds never install a sink; every helper falls back to the original
 * upstream behaviour (no-op frame hook, SDL message box, allowed capabilities).
 */

#ifndef MKXP_HOST_HOOKS_H
#define MKXP_HOST_HOOKS_H

namespace mkxp_host_hooks {

/*
 * Numeric values are part of the native/JNI contract and MUST match
 * mkxp_host::ErrorCode in android/platform/mkxp_host_contract.h.
 */
enum ScriptErrorCode : int {
    SCRIPT_ERROR_RUBY_INIT = 24,
    SCRIPT_ERROR_SCRIPT_LOAD = 25,
    SCRIPT_ERROR_SCRIPT_RUNTIME = 26,
    SCRIPT_ERROR_NATIVE_RUNTIME = 27,
};

/* Stable startup/runtime error codes shared with mkxp_host::ErrorCode. */
enum StartupErrorCode : int {
    STARTUP_ERROR_GL_INIT = 22,
    STARTUP_ERROR_AUDIO_INIT = 23,
    STARTUP_ERROR_NATIVE_RUNTIME = 27,
};

struct Sink {
    void *user;
    /* Called on the RGSS thread after a real game frame was presented. */
    void (*frame_presented)(void *user, void *window);
    /* Called on the failing thread with a stable code; never receives script text. */
    void (*script_error)(void *user, int code, const char *stage);
    /* Blocking host message box; returns the selected button id (0 = OK, -1 dismissed). */
    int (*message_box)(void *user, const char *title, const char *body, int flags);
    /* Capability policy; null callback means allowed (desktop behaviour). */
    bool (*allow_process_launch)(void *user);
    bool (*allow_mount_path)(void *user, const char *path);
};

void install(const Sink *sink);
void uninstall();

bool hasMessageBox();
int showMessageBox(const char *title, const char *body, int flags);
void notifyFramePresented(void *window);
void notifyScriptError(int code, const char *stage);
bool allowProcessLaunch();
bool allowMountPath(const char *path);

} // namespace mkxp_host_hooks

#endif // MKXP_HOST_HOOKS_H
