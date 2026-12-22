// scePad, polled. No SDK header declares these calls; the declarations and the sample layout are the ones used by
// mihawk-99/PS5_VulkanTemplate and by titles that run on the console.
#include "ps5_pad.h"

#include <cmath>
#include <cstddef>
#include <cstdio>

extern "C" {
int sceUserServiceInitialize(const void *params);
int sceUserServiceGetInitialUser(int32_t *user_id);
int scePadInit(void);
int scePadOpen(int32_t user_id, int32_t port_type, int32_t index, const void *params);
int scePadGetHandle(int32_t user_id, int32_t port_type, int32_t index);
int scePadRead(int32_t handle, void *samples, int32_t capacity);
}

namespace ps5pad {
namespace {

struct Sample {
    uint32_t buttons;
    uint8_t left_x, left_y, right_x, right_y, l2, r2;
    uint8_t reserved[66];
    int32_t connected;
    uint64_t timestamp_us;
    uint8_t extension[16];
    uint8_t connected_count;
    uint8_t remaining[15];
};
static_assert(sizeof(Sample) == 120, "the console's pad samples are 120 bytes");
static_assert(offsetof(Sample, connected) == 0x4c, "connection state sits at 0x4c");
constexpr uint32_t kIntercepted = 0x80000000u;   // the system has taken the controller

float axis(uint8_t v) {
    const float a = (int(v) - 128) / 127.0f, dead = 0.15f;
    if (std::fabs(a) <= dead) return 0.0f;
    const float s = (std::fabs(a) - dead) / (1.0f - dead);
    return std::copysign(s > 1.0f ? 1.0f : s, a);
}

}  // namespace

State read() {
    static bool initialised = false, failed = false;
    static int32_t handle = -1;
    static unsigned calls = 0;
    static State last;
    if (failed) return State{};
    if (!initialised) {
        initialised = true;
        (void)sceUserServiceInitialize(nullptr);
        if (scePadInit() < 0) {
            std::fputs("scePadInit failed\n", stderr);
            failed = true;
            return State{};
        }
    }
    if (handle < 0) {
        if (calls++ % 60 != 0) return State{};   // retry about once a second
        int32_t user = -1;
        if (sceUserServiceGetInitialUser(&user) < 0) return State{};
        handle = scePadOpen(user, 0, 0, nullptr);
        if (handle < 0) handle = scePadGetHandle(user, 0, 0);
        if (handle < 0) return State{};
        std::fprintf(stderr, "controller opened for user %d\n", int(user));
    }
    static Sample samples[16];
    const int count = scePadRead(handle, samples, 16);
    if (count <= 0) return last;   // nothing new since the last call
    const Sample &s = samples[count - 1];
    State out;
    out.connected = s.connected != 0 && !(s.buttons & kIntercepted);
    if (out.connected) {
        out.buttons = s.buttons;
        out.left_x = axis(s.left_x), out.left_y = axis(s.left_y);
        out.right_x = axis(s.right_x), out.right_y = axis(s.right_y);
        out.l2 = s.l2 / 255.0f, out.r2 = s.r2 / 255.0f;
    }
    return last = out;
}

}  // namespace ps5pad
