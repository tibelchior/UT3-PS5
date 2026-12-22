/* Minimal JNI declarations so the Android host files compile off-Android (the Java entry points are never called). */
#ifndef UT3_JNI_STUB_H
#define UT3_JNI_STUB_H
#include <stdint.h>
typedef int32_t jint; typedef uint8_t jboolean; typedef int64_t jlong; typedef float jfloat;
typedef void *jclass, *jobject, *jstring, *jarray, *jobjectArray, *jintArray, *jbyteArray, *jfloatArray;
typedef struct JNINativeInterface_ *JNIEnv;
#define JNIEXPORT __attribute__((visibility("default")))
#define JNICALL
#endif
