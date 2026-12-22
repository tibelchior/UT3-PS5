// The first controller of the console's initial user, polled from your own loop.
#pragma once
#include <cstdint>

namespace ps5pad {

enum : uint32_t {
    L3 = 0x2, R3 = 0x4, OPTIONS = 0x8, UP = 0x10, RIGHT = 0x20, DOWN = 0x40, LEFT = 0x80,
    L1 = 0x400, R1 = 0x800, TRIANGLE = 0x1000, CIRCLE = 0x2000, CROSS = 0x4000, SQUARE = 0x8000,
    TOUCHPAD = 0x100000,
};

struct State {
    uint32_t buttons = 0;
    float left_x = 0, left_y = 0, right_x = 0, right_y = 0;   // -1..1, down is positive, dead zone removed
    float l2 = 0, r2 = 0;                                     // 0..1
    bool connected = false;
};

// The latest state. Call once a frame; the controller is opened on the first calls.
State read();

}  // namespace ps5pad
