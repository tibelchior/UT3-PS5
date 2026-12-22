// The console side of the DXVK renderer: DXVK (static, from DiRT3-PS5's build) runs on the RADV driver linked into the title.
// Its SDL3 window layer asks SDL for three things SDL cannot give here, and takes them from this file (DiRT3-PS5's DXVK
// patches): the Vulkan library, the instance extensions, and the surface, which is the display's one plane.
// The "window" the game's device is created on is a dummy SDL window; the host layer's window hooks return it.
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <SDL3/SDL.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <cstdarg>
#include <pthread.h>

// The L3+R3 performance panel, drawn over DXVK's swapchain by a hook around the present (as DiRT3-PS5).
#define PERF_PANEL_IMPLEMENTATION
#include "perf_panel.h"

extern "C" {
int scePthreadSetprio(pthread_t thread, int priority);
int scePthreadGetprio(pthread_t thread, int *priority);
extern int sceSystemServiceHideSplashScreen(void);
int ut3_cache_status(char *text, size_t size);   // ut3_cache_build.cpp
void ut3_cache_poll(int in_menu);
int ut3_padmenu_in_menu(void);                   // the host layer
int void_loading_movie_playing(void);
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vk_icdGetInstanceProcAddr(VkInstance instance, const char *name);

void ut3_prof_frame(double frame_ms);   // ps5_main.cpp
int g_ut3_dxvk = 0;   // set by ps5_main.cpp when the DXVK renderer is chosen
}

namespace {
SDL_Window *g_window = nullptr;
int g_mode_height = 1080;     // the display mode to output (the "output" file in the data folder can name 1080, 1440 or 2160)
uint32_t g_out_w = 1920, g_out_h = 1080;

void say(const char *format, ...) {
    char text[512];
    va_list args;
    va_start(args, format);
    std::vsnprintf(text, sizeof text, format, args);
    va_end(args);
    std::fprintf(stderr, "[dxvk ps5] %s\n", text);
}
}  // namespace

extern "C" {

bool dirt3_ps5_vk_load_library(const char *) { return true; }

const char *const *dirt3_ps5_vk_instance_extensions(uint32_t *count) {
    static const char *const extensions[] = {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_DISPLAY_EXTENSION_NAME};
    *count = 2;
    return extensions;
}

bool dirt3_ps5_vk_create_surface(void *, VkInstance instance, const VkAllocationCallbacks *allocator, VkSurfaceKHR *surface) {
#define LOAD(name) const auto name = reinterpret_cast<PFN_##name>(vk_icdGetInstanceProcAddr(instance, #name))
    LOAD(vkEnumeratePhysicalDevices);
    LOAD(vkGetPhysicalDeviceDisplayPropertiesKHR);
    LOAD(vkGetDisplayModePropertiesKHR);
    LOAD(vkCreateDisplayPlaneSurfaceKHR);
#undef LOAD
    if (!vkEnumeratePhysicalDevices || !vkGetPhysicalDeviceDisplayPropertiesKHR || !vkGetDisplayModePropertiesKHR ||
        !vkCreateDisplayPlaneSurfaceKHR) {
        say("the driver has no VK_KHR_display commands");
        return false;
    }
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    uint32_t count = 1;
    VkResult r = vkEnumeratePhysicalDevices(instance, &count, &physical);
    if ((r != VK_SUCCESS && r != VK_INCOMPLETE) || count < 1) { say("no physical device (%d)", int(r)); return false; }
    VkDisplayPropertiesKHR display{};
    count = 1;
    r = vkGetPhysicalDeviceDisplayPropertiesKHR(physical, &count, &display);
    if ((r != VK_SUCCESS && r != VK_INCOMPLETE) || count < 1) { say("no display (%d)", int(r)); return false; }
    VkDisplayModePropertiesKHR modes[16];
    count = 16;
    r = vkGetDisplayModePropertiesKHR(physical, display.display, &count, modes);
    if ((r != VK_SUCCESS && r != VK_INCOMPLETE) || count < 1) { say("the display has no modes (%d)", int(r)); return false; }
    uint32_t best = 0;
    bool have = false;
    for (uint32_t i = 0; i < count; ++i) {
        const auto &v = modes[i].parameters.visibleRegion;
        say("display mode %u: %ux%u at %.3f Hz", i, v.width, v.height, modes[i].parameters.refreshRate / 1000.0);
        if (int(v.height) == g_mode_height && (!have || modes[i].parameters.refreshRate > modes[best].parameters.refreshRate)) { best = i; have = true; }
    }
    VkDisplaySurfaceCreateInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_DISPLAY_SURFACE_CREATE_INFO_KHR;
    info.displayMode = modes[best].displayMode;
    info.transform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    info.globalAlpha = 1.0f;
    info.alphaMode = VK_DISPLAY_PLANE_ALPHA_OPAQUE_BIT_KHR;
    info.imageExtent = modes[best].parameters.visibleRegion;
    r = vkCreateDisplayPlaneSurfaceKHR(instance, &info, allocator, surface);
    if (r == VK_SUCCESS) {
        g_out_w = info.imageExtent.width;
        g_out_h = info.imageExtent.height;
        if (g_window) SDL_SetWindowSize(g_window, int(g_out_w), int(g_out_h));
    }
    say("surface %ux%u: %s (%d)", info.imageExtent.width, info.imageExtent.height, r == VK_SUCCESS ? "created" : "FAILED", int(r));
    return r == VK_SUCCESS;
}

void ut3_ps5_window_size(int *width, int *height) {
    *width = int(g_out_w);
    *height = int(g_out_h);
}

// The window the device is created on (the bridge's ut3_dxvk_native_window and the host's window hooks).
void *ut3_ps5_sdl_window(void) {
    if (g_window) return g_window;
    if (const char *h = std::getenv("UT3_OUTPUT_HEIGHT")) g_mode_height = std::atoi(h);
    if (g_mode_height != 1080 && g_mode_height != 1440 && g_mode_height != 2160) g_mode_height = 1080;
    g_out_h = uint32_t(g_mode_height);
    g_out_w = g_out_h * 16 / 9;
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
    {
        std::string drivers;
        for (int i = 0; i < SDL_GetNumVideoDrivers(); ++i) { drivers += SDL_GetVideoDriver(i); drivers += ' '; }
        say("SDL %d.%d.%d, video drivers: %s", SDL_VERSIONNUM_MAJOR(SDL_GetVersion()), SDL_VERSIONNUM_MINOR(SDL_GetVersion()),
            SDL_VERSIONNUM_MICRO(SDL_GetVersion()), drivers.c_str());
    }
    if (!SDL_Init(SDL_INIT_VIDEO)) say("SDL_Init(video) failed: %s", SDL_GetError());
    else say("SDL video driver: %s", SDL_GetCurrentVideoDriver() ? SDL_GetCurrentVideoDriver() : "(none)");
    g_window = SDL_CreateWindow("UT3", int(g_out_w), int(g_out_h), 0);
    if (!g_window) say("SDL_CreateWindow failed: %s", SDL_GetError());
    else say("window %dx%d", int(g_out_w), int(g_out_h));
    return g_window;
}

// DiRT3-PS5's DXVK patches call a few hooks of its own (statistics panel, on-screen keyboard, thread profile): UT3 uses the panel and the thread names.
bool dirt3_ps5_hud_enabled() { return false; }   // DXVK's own HUD; the panel below replaces it
bool dirt3_ps5_keyboard_active() { return false; }
int dirt3_ps5_keyboard_state(char *, int, int *, int *) { return 0; }

// Each DXVK thread says its name as it starts. The console runs threads of equal priority until they sleep, so the
// shader threads (busy for minutes with the game's 3,800 shaders) kept the ones that feed the GPU waiting. They go below.
void dirt3_ps5_profile_thread(const char *name) {
    const bool background = false;   // the shader conversion and the cache writer: the cache build in the menu needs them fast
    const bool shader = !std::strncmp(name, "dxvk-shader", 11);
    int before = -1, after = -1;
    scePthreadGetprio(pthread_self(), &before);
    int rc = 0;
    if (background || shader) rc = scePthreadSetprio(pthread_self(), background ? 760 : 740);   // 256 (first) .. 767 (last), normal 700
    scePthreadGetprio(pthread_self(), &after);
    say("thread %s: priority %d -> %d (%d)", name, before, after, rc);
}

// ---- The pipeline cache, kept in a file ----
// DXVK compiles with no VkPipelineCache, so everything the driver compiled was lost at the end of each run (the RADV disk
// cache does not hold pipeline libraries on this console). Here every vkCreate*Pipelines that names no cache gets ours,
// loaded from <data>/dxvk-cache/ut3.pipeline-cache at device creation and saved by the cache build in the menu (ut3_pc_save).
namespace pc {
VkDevice device = VK_NULL_HANDLE;
VkPipelineCache cache = VK_NULL_HANDLE;
PFN_vkCreateGraphicsPipelines real_graphics = nullptr;
PFN_vkCreateComputePipelines real_compute = nullptr;
PFN_vkGetPipelineCacheData get_data = nullptr;
PFN_vkDestroyPipelineCache destroy = nullptr;
pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
size_t last_saved = 0;
const uint32_t kMagic = 0x50335455u;   // "UT3P"

uint64_t mix(const uint8_t *p, size_t n) {
    uint64_t h = 1469598103934665603ull;
    size_t i = 0;
    for (; i + 8 <= n; i += 8) { uint64_t w; std::memcpy(&w, p + i, 8); h = (h ^ w) * 1099511628211ull; h ^= h >> 29; }
    for (; i < n; ++i) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}
const char *path() { return std::getenv("UT3_PIPELINE_CACHE"); }

VKAPI_ATTR VkResult VKAPI_CALL graphics(VkDevice d, VkPipelineCache c, uint32_t n, const VkGraphicsPipelineCreateInfo *info,
                                        const VkAllocationCallbacks *a, VkPipeline *out) {
    return real_graphics(d, c ? c : __atomic_load_n(&cache, __ATOMIC_ACQUIRE), n, info, a, out);
}
VKAPI_ATTR VkResult VKAPI_CALL compute(VkDevice d, VkPipelineCache c, uint32_t n, const VkComputePipelineCreateInfo *info,
                                       const VkAllocationCallbacks *a, VkPipeline *out) {
    return real_compute(d, c ? c : __atomic_load_n(&cache, __ATOMIC_ACQUIRE), n, info, a, out);
}
}  // namespace pc

extern "C" PFN_vkVoidFunction ut3_pc_wrapper(const char *name) {
    if (!pc::cache) return nullptr;
    if (!std::strcmp(name, "vkCreateGraphicsPipelines")) return reinterpret_cast<PFN_vkVoidFunction>(pc::graphics);
    if (!std::strcmp(name, "vkCreateComputePipelines")) return reinterpret_cast<PFN_vkVoidFunction>(pc::compute);
    return nullptr;
}

// The saved cache (113 MiB) is read while the game starts, and handed to the driver on a thread: creating a cache with
// that much data took 2.7 s of the game thread. Until it is in, compiles use a new empty cache, which is merged in.
namespace pc {
struct Head { uint32_t magic, version; uint64_t size, hash; };
std::vector<uint8_t> pre;
bool pre_ok = false;
pthread_t pre_thread, load_thread;
bool pre_started = false, load_started = false;
VkPipelineCache spare = VK_NULL_HANDLE;
PFN_vkCreatePipelineCache create_cache = nullptr;
PFN_vkMergePipelineCaches merge_caches = nullptr;

void *read_file(void *) {
    const char *file = path();
    const double t0 = pp_now_ms();
    std::vector<uint8_t> blob;
    if (FILE *f = std::fopen(file, "rb")) {
        Head head;
        if (std::fread(&head, sizeof head, 1, f) == 1 && head.magic == kMagic && head.size > 0 && head.size < (3ull << 30)) {
            blob.resize(size_t(head.size));
            if (std::fread(blob.data(), 1, blob.size(), f) != blob.size() || mix(blob.data(), blob.size()) != head.hash) {
                say("pipeline cache: %s is damaged, starting empty", file);
                blob.clear();
            }
        } else {
            say("pipeline cache: %s is not a cache file, starting empty", file);
        }
        std::fclose(f);
    }
    pre.swap(blob);
    pre_ok = !pre.empty();
    say("pipeline cache: %zu MiB read in %.0f ms", pre.size() >> 20, pp_now_ms() - t0);
    return nullptr;
}

void *hand_over(void *) {
    if (pre_started) pthread_join(pre_thread, nullptr);
    if (pre_ok) {
        const double t0 = pp_now_ms();
        VkPipelineCacheCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
        info.initialDataSize = pre.size();
        info.pInitialData = pre.data();
        VkPipelineCache loaded = VK_NULL_HANDLE;
        const VkResult r = create_cache(device, &info, nullptr, &loaded);
        if (r == VK_SUCCESS) {
            VkPipelineCache fresh = __atomic_load_n(&cache, __ATOMIC_ACQUIRE);
            if (merge_caches) merge_caches(device, loaded, 1, &fresh);
            last_saved = pre.size();
            spare = fresh;
            __atomic_store_n(&cache, loaded, __ATOMIC_RELEASE);
            say("pipeline cache: %zu MiB handed to the driver in %.0f ms", pre.size() >> 20, pp_now_ms() - t0);
        } else {
            say("pipeline cache: the driver refused the saved data (%d), starting empty", int(r));
        }
    }
    std::vector<uint8_t>().swap(pre);
    return nullptr;
}
}  // namespace pc

extern "C" void ut3_pc_prefetch(void) {
    const char *file = pc::path();
    if (!file || !*file || pc::pre_started) return;
    pc::pre_started = pthread_create(&pc::pre_thread, nullptr, pc::read_file, nullptr) == 0;
}

extern "C" void ut3_pc_created(VkDevice device, PFN_vkGetDeviceProcAddr get) {
    const char *file = pc::path();
    if (!file || !*file || !get) return;
    pc::create_cache = reinterpret_cast<PFN_vkCreatePipelineCache>(get(device, "vkCreatePipelineCache"));
    pc::merge_caches = reinterpret_cast<PFN_vkMergePipelineCaches>(get(device, "vkMergePipelineCaches"));
    pc::real_graphics = reinterpret_cast<PFN_vkCreateGraphicsPipelines>(get(device, "vkCreateGraphicsPipelines"));
    pc::real_compute = reinterpret_cast<PFN_vkCreateComputePipelines>(get(device, "vkCreateComputePipelines"));
    pc::get_data = reinterpret_cast<PFN_vkGetPipelineCacheData>(get(device, "vkGetPipelineCacheData"));
    pc::destroy = reinterpret_cast<PFN_vkDestroyPipelineCache>(get(device, "vkDestroyPipelineCache"));
    if (!pc::create_cache || !pc::real_graphics || !pc::real_compute || !pc::get_data || !pc::destroy) { say("pipeline cache: the driver lacks the commands"); return; }
    VkPipelineCacheCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
    VkPipelineCache fresh = VK_NULL_HANDLE;
    if (pc::create_cache(device, &info, nullptr, &fresh) != VK_SUCCESS) { say("pipeline cache: not created"); return; }
    pc::device = device;
    pc::cache = fresh;
    pc::load_started = pthread_create(&pc::load_thread, nullptr, pc::hand_over, nullptr) == 0;
    say("pipeline cache: %s, loading in the background", file);
}

extern "C" void ut3_pc_destroying(VkDevice device) {
    if (pc::load_started) { pthread_join(pc::load_thread, nullptr); pc::load_started = false; }
    pthread_mutex_lock(&pc::lock);
    if (device == pc::device && pc::cache) {
        pc::destroy(device, pc::cache, nullptr);
        if (pc::spare) pc::destroy(device, pc::spare, nullptr);
        pc::cache = VK_NULL_HANDLE;
        pc::spare = VK_NULL_HANDLE;
        pc::device = VK_NULL_HANDLE;
    }
    pthread_mutex_unlock(&pc::lock);
}

// From the cache build (any thread): writes the cache to its file when it grew. Written beside it and renamed, so a quit
// in the middle leaves the earlier file whole.
extern "C" void ut3_pc_save(const char *why) {
    const char *file = pc::path();
    pthread_mutex_lock(&pc::lock);
    if (pc::cache && file && *file) {
        size_t size = 0;
        if (pc::get_data(pc::device, pc::cache, &size, nullptr) == VK_SUCCESS && size && size != pc::last_saved) {
            const double t0 = pp_now_ms();
            std::vector<uint8_t> blob(size);
            size_t got = size;
            const VkResult r = pc::get_data(pc::device, pc::cache, &got, blob.data());
            if ((r == VK_SUCCESS || r == VK_INCOMPLETE) && got) {
                struct { uint32_t magic, version; uint64_t size, hash; } head = {pc::kMagic, 1, got, pc::mix(blob.data(), got)};
                const std::string tmp = std::string(file) + ".tmp";
                bool ok = false;
                if (FILE *f = std::fopen(tmp.c_str(), "wb")) {
                    ok = std::fwrite(&head, sizeof head, 1, f) == 1 && std::fwrite(blob.data(), 1, got, f) == got;
                    ok = std::fclose(f) == 0 && ok;
                }
                if (ok) ok = std::rename(tmp.c_str(), file) == 0;
                if (ok) pc::last_saved = size;
                say("pipeline cache: %s, %zu MiB (%s) in %.0f ms", ok ? "saved" : "NOT saved", got >> 20, why, pp_now_ms() - t0);
            }
        }
    }
    pthread_mutex_unlock(&pc::lock);
}

PFN_vkVoidFunction ut3_panel_lookup(VkInstance instance, const char *name) {
    static const bool hooked = [] {
        pp_hook_install(vk_icdGetInstanceProcAddr, 0);   // 0: the game's Present counts the frames (void_android_frame_presented)
        return true;
    }();
    (void)hooked;
    return pp_hook_lookup(instance, name);
}

// L3+R3, from the pad thread: not 0 while both are held.
int ut3_panel_pad(int l3, int r3) { return pp_pad(l3, r3); }

// From DXVK's swapchain blitter, once per present: how long its GPU queue has been idle so far (microseconds) and the sizes.
void dirt3_ps5_panel_present(uint64_t idle_us, uint32_t render_w, uint32_t render_h, uint32_t shown_w, uint32_t shown_h, uint32_t display_h) {
    static double last_ms = 0;
    static uint64_t last_idle = 0;
    const double now = pp_now_ms();
    if (last_ms > 0 && idle_us >= last_idle) {
        const double busy = (now - last_ms) - double(idle_us - last_idle) / 1000.0;
        pp_gpu_ms(busy > 0 ? busy : 0);
    }
    last_ms = now;
    last_idle = idle_us;
    if (pp_visible() && shown_h) {
        char text[64];
        std::snprintf(text, sizeof text, "DXVK %ux%u on %up", render_w, render_h, display_h);
        pp_set_video(text);
        ut3_cache_status(text, sizeof text);   // the cache build's percent (ut3_cache_build.cpp)
        pp_set_note(text);
    }
}

void *ut3_dxvk_native_window(void) { return ut3_ps5_sdl_window(); }

// Display modes. SDL's dummy video driver has a 1024x768 desktop and NO fullscreen modes, so DXVK's GetAdapterModeCount
// returned 0 and the game stopped on check(InitializedMode) in D3D9Device.cpp (an uncaught C++ throw(1)). These three
// replace SDL's (title.sh links with --wrap): the render size first, as the Android port reports it, then the other sizes.
namespace {
int env_size(const char *name, int fallback) {
    const char *v = std::getenv(name);
    const int n = v ? std::atoi(v) : 0;
    return n >= 64 && n <= 8192 ? n : fallback;
}
SDL_DisplayMode make_mode(int w, int h) {
    SDL_DisplayMode m{};
    m.displayID = SDL_GetPrimaryDisplay();
    m.format = SDL_PIXELFORMAT_XRGB8888;
    m.w = w;
    m.h = h;
    m.pixel_density = 1.0f;
    m.refresh_rate = 60.0f;
    m.refresh_rate_numerator = 60;
    m.refresh_rate_denominator = 1;
    return m;
}
SDL_DisplayMode render_mode() { return make_mode(env_size("UT3_RENDER_WIDTH", 1920), env_size("UT3_RENDER_HEIGHT", 1080)); }
}  // namespace

const SDL_DisplayMode *__wrap_SDL_GetDesktopDisplayMode(SDL_DisplayID) {
    static const SDL_DisplayMode mode = render_mode();
    return &mode;
}
const SDL_DisplayMode *__wrap_SDL_GetCurrentDisplayMode(SDL_DisplayID id) { return __wrap_SDL_GetDesktopDisplayMode(id); }

// One block, freed by the caller with SDL_free (as SDL's own does): the pointers, then the modes.
SDL_DisplayMode **__wrap_SDL_GetFullscreenDisplayModes(SDL_DisplayID, int *count) {
    // The screen is 1080p, 1440p or 4K (the output file); the game draws at any of these and the presenter scales it
    static const int sizes[][2] = {{1280, 720}, {1600, 900}, {1920, 1080}, {2560, 1440}, {3200, 1800}, {3840, 2160}, {4480, 2520}, {5120, 2880}};
    SDL_DisplayMode list[16];
    int n = 0;
    list[n++] = render_mode();
    for (const auto &s : sizes)
        if (s[0] != list[0].w || s[1] != list[0].h) list[n++] = make_mode(s[0], s[1]);
    if (count) *count = 0;
    const size_t head = (size_t(n) + 1) * sizeof(SDL_DisplayMode *);
    auto **out = static_cast<SDL_DisplayMode **>(SDL_malloc(head + size_t(n) * sizeof(SDL_DisplayMode)));
    if (!out) return nullptr;
    auto *modes = reinterpret_cast<SDL_DisplayMode *>(reinterpret_cast<char *>(out) + head);
    for (int i = 0; i < n; ++i) {
        modes[i] = list[i];
        out[i] = &modes[i];
    }
    out[n] = nullptr;
    if (count) *count = n;
    static bool logged = false;
    if (!logged) { logged = true; say("%d display modes, render size %dx%d", n, list[0].w, list[0].h); }
    return out;
}
// The dummy driver has no thread rules, and nothing pumps SDL's main-thread queue: never marshal a window call to it.
bool __wrap_SDL_IsMainThread(void) { return true; }

// Host hooks (weak in the host layer): the window is always there; the first presented frame brings up the picture.
void *void_android_window(void) { return g_ut3_dxvk ? ut3_ps5_sdl_window() : reinterpret_cast<void *>(1); }
void *void_android_window_current(uint32_t *serial, int) {
    *serial = 1;
    return g_ut3_dxvk ? ut3_ps5_sdl_window() : reinterpret_cast<void *>(1);
}
int void_android_render_ready(void) { return 1; }
void void_android_frame_presented(void) {
    pp_frame();
    {
        static double last = 0;
        const double t = pp_now_ms();
        if (last > 0) ut3_prof_frame(t - last);
        else ut3_prof_frame(0);
        last = t;
    }
    ut3_cache_poll(ut3_padmenu_in_menu() && !void_loading_movie_playing());   // starts the cache build once the main menu is up
    static bool first = true;
    if (first) {
        first = false;
        std::fputs("[dxvk ps5] first frame presented\n", stderr);
        sceSystemServiceHideSplashScreen();
    }
}

}  // extern "C"
