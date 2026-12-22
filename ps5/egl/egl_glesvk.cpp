// EGL on glesvk. The D3D9-on-GLES host asks for one ES 3.2 context and a window (or pbuffer) surface and swaps;
// glesvk has exactly one context and one window, so every call is a thin acknowledgement and eglSwapBuffers
// presents. Only the calls d3d9_gl.c / d3d9_shader.c use.
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include "glesvk.h"

namespace {
int g_w = 1920, g_h = 1080;
void *g_current = nullptr;
int g_next = 1;
bool g_have_window = false;
}  // namespace

extern "C" {
EGLDisplay eglGetDisplay(EGLNativeDisplayType) { return reinterpret_cast<EGLDisplay>(1); }
EGLBoolean eglInitialize(EGLDisplay, EGLint *major, EGLint *minor) {
    if (major) *major = 1;
    if (minor) *minor = 5;
    return glesvk_Init() ? EGL_TRUE : EGL_FALSE;
}
EGLBoolean eglChooseConfig(EGLDisplay, const EGLint *, EGLConfig *configs, EGLint size, EGLint *num) {
    if (configs && size > 0) configs[0] = reinterpret_cast<EGLConfig>(1);
    if (num) *num = 1;
    return EGL_TRUE;
}
EGLContext eglCreateContext(EGLDisplay, EGLConfig, EGLContext, const EGLint *) {
    return reinterpret_cast<EGLContext>(static_cast<intptr_t>(1000 + g_next++));
}
EGLSurface eglCreateWindowSurface(EGLDisplay, EGLConfig, EGLNativeWindowType, const EGLint *) {
    g_have_window = true;
    g_w = 1920; g_h = 1080;
    glesvk_SetWindowSize(g_w, g_h);
    return reinterpret_cast<EGLSurface>(static_cast<intptr_t>(2000 + g_next++));
}
EGLSurface eglCreatePbufferSurface(EGLDisplay, EGLConfig, const EGLint *attrs) {
    if (g_have_window) return reinterpret_cast<EGLSurface>(static_cast<intptr_t>(3000 + g_next++));   // the host's 16x16 helper: keep the window size
    for (; attrs && *attrs != EGL_NONE; attrs += 2) {
        if (attrs[0] == EGL_WIDTH) g_w = attrs[1];
        if (attrs[0] == EGL_HEIGHT) g_h = attrs[1];
    }
    glesvk_SetWindowSize(g_w, g_h);
    return reinterpret_cast<EGLSurface>(static_cast<intptr_t>(3000 + g_next++));
}
EGLBoolean eglDestroySurface(EGLDisplay, EGLSurface) { return EGL_TRUE; }
EGLBoolean eglQuerySurface(EGLDisplay, EGLSurface, EGLint attribute, EGLint *value) {
    if (attribute == EGL_WIDTH) *value = g_w;
    else if (attribute == EGL_HEIGHT) *value = g_h;
    else return EGL_FALSE;
    return EGL_TRUE;
}
EGLBoolean eglMakeCurrent(EGLDisplay, EGLSurface, EGLSurface, EGLContext ctx) {
    g_current = ctx;
    return EGL_TRUE;
}
EGLContext eglGetCurrentContext(void) { return g_current ? reinterpret_cast<EGLContext>(g_current) : EGL_NO_CONTEXT; }
EGLBoolean eglSwapInterval(EGLDisplay, EGLint) { return EGL_TRUE; }
EGLBoolean eglSwapBuffers(EGLDisplay, EGLSurface) {
    glesvk_SwapBuffers();
    return EGL_TRUE;
}
EGLint eglGetError(void) { return EGL_SUCCESS; }
__eglMustCastToProperFunctionPointerType eglGetProcAddress(const char *name) {
    return reinterpret_cast<__eglMustCastToProperFunctionPointerType>(glesvk_GetProcAddress(name));
}
}
