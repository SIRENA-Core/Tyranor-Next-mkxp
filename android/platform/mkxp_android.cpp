/*
 * mkxp_android.cpp
 *
 * Android native entry for libmkxp-z.so. SDLActivity's single SDLMain thread
 * calls the exported SDL_main symbol. A prepared host session (nativeCreate)
 * runs the managed engine entry (mkxp_android_run_engine); otherwise the
 * legacy M0 probe path (--mkxp-game=...) is preserved. No JNI_OnLoad lives
 * here: the main library has exactly one JNI_OnLoad in mkxp_jni.cpp.
 */

#include <cstring>

extern "C" int mkxp_legacy_main(int argc, char *argv[]);
extern "C" int mkxp_jni_run_prepared_sdl_main(int *handled);

extern "C" __attribute__((visibility("default"))) int SDL_main(int argc, char *argv[])
{
    int handled = 0;
    const int status = mkxp_jni_run_prepared_sdl_main(&handled);
    if (handled)
        return status;

    /* A MkxpActivity launch without a prepared session must not fall back to
     * the desktop/M0 configuration reader. */
    for (int i = 1; i < argc; ++i) {
        if (argv[i] != nullptr && std::strcmp(argv[i], "--mkxp-host") == 0)
            return 1;
    }
    return mkxp_legacy_main(argc, argv);
}
