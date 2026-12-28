#ifndef TYRANOR_STUB_ANDROID_NATIVE_WINDOW_JNI_H
#define TYRANOR_STUB_ANDROID_NATIVE_WINDOW_JNI_H

#include <jni.h>

#include "android/native_window.h"

inline ANativeWindow *ANativeWindow_fromSurface(JNIEnv *, jobject)
{
    return nullptr;
}

#endif // TYRANOR_STUB_ANDROID_NATIVE_WINDOW_JNI_H
