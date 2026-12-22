// Sound out, on the console's main audio output (48 kHz, 16-bit stereo), each writer at the console's pace on a port of its own:
//   ut_ps5_audio_play  the game's sound: OpenAL Soft's Null backend (patched by UT2004-PS5) hands every mixed block here
//   void_audio_output  the videos' sound: the host layer's DirectSound mixer (dsound.c), 10 ms at a time
#include <cstdint>
#include <cstdio>
#include <cstring>
extern "C" {
int sceAudioOutInit(void);
int sceAudioOutOpen(int32_t user, int32_t type, int32_t index, uint32_t grain, uint32_t rate, uint32_t format);
int sceAudioOutOutput(int32_t port, const void *samples);
int sceKernelUsleep(uint32_t microseconds);
}
namespace {
constexpr int kGrain = 256;

// Used by one thread only.
struct Output {
    const char *name;
    int32_t port = -1;
    bool failed = false;
    int held = 0;                                // frames waiting for a whole block
    alignas(64) int16_t block[kGrain * 2];

    bool open() {
        if (port >= 0) return true;
        if (failed) return false;
        const int init = sceAudioOutInit();
        if (init < 0 && init != int(0x8026000e)) { std::fprintf(stderr, "[ps5-audio] init failed 0x%08x\n", unsigned(init)); failed = true; return false; }
        port = sceAudioOutOpen(0xff, 0, 0, kGrain, 48000, 1);
        if (port < 0) { std::fprintf(stderr, "[ps5-audio] %s: open failed 0x%08x\n", name, unsigned(port)); failed = true; return false; }
        std::fprintf(stderr, "[ps5-audio] %s: 48 kHz stereo, port %d\n", name, int(port));
        return true;
    }
    void play(const int16_t *src, int count) {
        while (count > 0) {
            const int n = count < kGrain - held ? count : kGrain - held;
            std::memcpy(block + held * 2, src, size_t(n) * 4);
            src += n * 2;
            count -= n;
            held += n;
            if (held < kGrain) return;
            held = 0;
            if (sceAudioOutOutput(port, block) < 0) sceKernelUsleep(5000);
        }
    }
};
Output g_game{"game sound"}, g_video{"video sound"};
}  // namespace

extern "C" void ut_ps5_audio_play(const void *frames, int count) {
    if (g_game.open()) g_game.play(static_cast<const int16_t *>(frames), count);
    else sceKernelUsleep(uint32_t(int64_t(count) * 1000000 / 48000));
}

// The mixer keeps its own time and runs on once a video has played: silence is not sent.
extern "C" void void_audio_output(const int16_t *frames, uint32_t count) {
    bool silent = true;
    for (uint32_t i = 0; i < count * 2 && silent; ++i) silent = frames[i] == 0;
    static int quiet = 0;
    quiet = silent ? quiet + 1 : 0;
    if (quiet > 50) { g_video.held = 0; return; }
    if (g_video.open()) g_video.play(frames, int(count));
}
