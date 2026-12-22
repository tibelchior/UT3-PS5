// Stands in for <android/native_window.h> in the console build of the DXVK bridge: the "native window" is an SDL window
// (DXVK's SDL3 window layer takes an SDL_Window* as the device window; the actual surface is the display plane).
#pragma once
struct SDL_Window;
typedef struct SDL_Window ANativeWindow;
extern "C" void ut3_ps5_window_size(int *width, int *height);
static inline void ANativeWindow_release(ANativeWindow *) {}
static inline int ANativeWindow_getWidth(ANativeWindow *) { int w = 1920, h = 1080; ut3_ps5_window_size(&w, &h); return w; }
static inline int ANativeWindow_getHeight(ANativeWindow *) { int w = 1920, h = 1080; ut3_ps5_window_size(&w, &h); return h; }
