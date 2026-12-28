/*
 * Minimal host-side JNI stub for the mkxp_jni callback lifetime test.
 * Only the types and methods used by android/platform/mkxp_jni.cpp are
 * declared here; the test provides a fake JNIEnv/JavaVM implementation.
 */
#ifndef TYRANOR_STUB_JNI_H
#define TYRANOR_STUB_JNI_H

#include <cstddef>
#include <cstdint>

typedef int8_t jbyte;
typedef int16_t jshort;
typedef int32_t jint;
typedef int64_t jlong;
typedef float jfloat;
typedef double jdouble;
typedef uint16_t jchar;
typedef unsigned char jboolean;
typedef int32_t jsize;

#define JNI_TRUE 1
#define JNI_FALSE 0
#define JNI_OK 0
#define JNI_EDETACHED (-2)
#define JNI_VERSION_1_6 0x00010006
#define JNIEXPORT
#define JNICALL

struct _jobject {
    int dummy;
};
typedef _jobject *jobject;
typedef _jobject *jclass;
typedef _jobject *jstring;
typedef _jobject *jobjectArray;
typedef _jobject *jthrowable;
typedef void *jmethodID;
typedef void *jfieldID;

struct JNIEnv;

struct JavaVM {
    virtual ~JavaVM() {}
    virtual jint GetEnv(void **env, jint version) = 0;
    virtual jint AttachCurrentThread(JNIEnv **env, void *args) = 0;
    virtual jint DetachCurrentThread() = 0;
};

struct JNIEnv {
    virtual ~JNIEnv() {}
    virtual jobject NewGlobalRef(jobject obj) = 0;
    virtual void DeleteGlobalRef(jobject ref) = 0;
    virtual jobject NewLocalRef(jobject ref) = 0;
    virtual void DeleteLocalRef(jobject ref) = 0;
    virtual jclass GetObjectClass(jobject obj) = 0;
    virtual jmethodID GetMethodID(jclass cls, const char *name, const char *sig) = 0;
    virtual jboolean ExceptionCheck() = 0;
    virtual void ExceptionClear() = 0;
    virtual void CallVoidMethod(jobject obj, jmethodID method, ...) = 0;
    virtual jint CallIntMethod(jobject obj, jmethodID method, ...) = 0;
    virtual jstring NewString(const jchar *chars, jsize len) = 0;
    virtual jsize GetStringLength(jstring value) = 0;
    virtual const jchar *GetStringChars(jstring value, jboolean *isCopy) = 0;
    virtual void ReleaseStringChars(jstring value, const jchar *chars) = 0;
    virtual jsize GetArrayLength(jobjectArray array) = 0;
    virtual jobject GetObjectArrayElement(jobjectArray array, jsize index) = 0;
};

#endif // TYRANOR_STUB_JNI_H
