// A subset of OpenGL ES 3.0 on Vulkan (see docs/functions.md). The gl* entry points are the usual C ones from
// <GLES3/gl3.h>; this header is the platform side: setup, the default framebuffer and its presentation.
// One context, used from one thread. Environment: GLESVK_PIPELINE_CACHE=<file>, GLESVK_STATS=1, GLESVK_LOG=1.
#pragma once
#ifdef __cplusplus
extern "C" {
#endif

// Creates the Vulkan instance and device on first use. Returns 0 on failure (the reason goes to stderr).
int glesvk_Init(void);

// The Vulkan objects the shim runs on (VkInstance, VkPhysicalDevice, VkDevice, VkQueue, queue family), for a presenter that
// shares them. The console allows one instance with display access.
int glesvk_GetVulkan(void** Instance, void** Phys, void** Device, void** Queue, unsigned* Family);

// Size of the default framebuffer (framebuffer 0), in pixels. Recreates it when it changes.
void glesvk_SetWindowSize(int Width, int Height);

// Finishes the frame and hands its pixels to the present callback (rows top down, RGBA8).
void glesvk_SwapBuffers(void);

typedef void (*glesvk_PresentFn)(const void* Rgba, int Width, int Height, int StrideBytes, void* User);
void glesvk_SetPresentCallback(glesvk_PresentFn Fn, void* User);

// Presenters on the shim's own device take the finished frame as a VkImage (RGBA8, in TRANSFER_SRC_OPTIMAL, rows bottom up,
// already submitted on the shim's queue) and return 1 once they queued it. Returning 0 falls back to the pixel callback.
typedef int (*glesvk_PresentImageFn)(void* VkImageHandle, int Width, int Height, void* User);
void glesvk_SetPresentImageCallback(glesvk_PresentImageFn Fn, void* User);

// Remembers your window handle (SDL_GL_GetCurrentWindow replacement, see glesvk_sdl.h).
void  glesvk_SetWindow(void* Window);
void* glesvk_GetWindow(void);

// What SDL_GL_ExtensionSupported and SDL_GL_GetProcAddress would have answered.
int   glesvk_ExtensionSupported(const char* Name);
void* glesvk_GetProcAddress(const char* Name);

#ifdef __cplusplus
}
#endif
