// PS5 presenter for glesvk: puts the default framebuffer on the console's display (VK_KHR_display).
#pragma once
#ifdef __cplusplus
extern "C" {
#endif

// Opens Vulkan and the display and installs the present callbacks. Call it first thing in main, before other
// system libraries are started. mode_height picks the display mode (1080, 1440, 2160); 0 = the smallest mode
// that holds your frame. The splash screen is dismissed after the first frame. Returns 0 on failure.
int glesvk_ps5_open(int mode_height);

// A picture laid over every frame, at the display's resolution. The function is called once a frame and returns
// B8G8R8A8 pixels (w * h, rows top down) with their place on the display, or null for nothing. At most
// GLESVK_PS5_OVERLAY_BYTES.
#define GLESVK_PS5_OVERLAY_BYTES (1024 * 320 * 4)
typedef const unsigned* (*glesvk_ps5_OverlayFn)(int display_w, int display_h, int* x, int* y, int* w, int* h);
void glesvk_ps5_set_overlay(glesvk_ps5_OverlayFn fn);

#ifdef __cplusplus
}
#endif
