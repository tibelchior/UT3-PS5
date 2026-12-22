// The cache build: once the main menu is up, every pixel and vertex shader the game ships (RefShaderCache-PC-D3D-SM3.upk,
// 27,892 of them) is handed to DXVK through the game's own D3D9 device, as if a level had asked for it. DXVK then
// - converts each to its IR and writes it to the shader cache (dxvk-cache/ut3.dxvk.*), and
// - compiles its pipeline library on the worker threads, which RADV keeps in its disk cache (radv-shader-cache),
// so that no shader is first compiled in the middle of a match (that was the hitching). A later start finds both caches
// filled and this takes a minute or so. The progress goes to the L3+R3 panel through ut3_cache_status().
// Compiled with DXVK's own flags (tools/container/dxvk.sh): it needs the D3D9 device class.
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>
#include <pthread.h>
#include <unistd.h>

#include "d3d9_device.h"
#include "../dxvk/dxvk_device.h"
#include "../util/log/log.h"
#include "../util/util_env.h"

using namespace dxvk;

extern "C" void ut3_pc_save(const char* why);

namespace {

enum Phase { Idle = 0, Reading, Creating, Compiling, Done, Off };

struct State {
  std::atomic<int>      phase{Idle};
  std::atomic<unsigned> total{0}, created{0}, failed{0};
  std::atomic<uint64_t> baseDone{0};            // pipeline worker tasks finished before the build began
  std::atomic<uint64_t> irWritten{0}, irWaiting{0}, irBase{0};
  std::atomic<uint64_t> outstanding{0}, done{0};
  std::atomic<void*>    device{nullptr};
  std::atomic<double>   startMs{0};
  char                  reason[96] = "";
} S;

double now_ms() {
  timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return double(t.tv_sec) * 1000.0 + double(t.tv_nsec) / 1e6;
}

D3D9DeviceEx* dxvk_device(void* api) {
  return static_cast<D3D9DeviceEx*>(static_cast<IDirect3DDevice9Ex*>(static_cast<IDirect3DDevice9*>(api)));
}

struct Blob { size_t offset; uint32_t length; bool pixel; };

// The shader blobs of the game's shader cache package: each is the D3D byte code (vs_3_0 / ps_3_0 ... END token), with its
// length in the dword before it.
bool find_blobs(const char* path, std::vector<uint8_t>& data, std::vector<Blob>& blobs) {
  FILE* f = std::fopen(path, "rb");
  if (!f)
    return false;

  std::fseek(f, 0, SEEK_END);
  long size = std::ftell(f);
  std::fseek(f, 0, SEEK_SET);

  if (size < 64) {
    std::fclose(f);
    return false;
  }

  data.resize(size_t(size));
  bool ok = std::fread(data.data(), 1, data.size(), f) == data.size();
  std::fclose(f);

  if (!ok)
    return false;

  auto rd = [&](size_t at) { uint32_t v; std::memcpy(&v, data.data() + at, 4); return v; };

  for (size_t i = 4; i + 8 < data.size(); i++) {
    if (data[i] != 0x00 || data[i + 1] != 0x03)
      continue;

    uint32_t version = rd(i);

    if (version != 0xFFFE0300u && version != 0xFFFF0300u)
      continue;

    uint32_t length = rd(i - 4);

    if (length < 16 || length > 400000 || (length & 3u) || i + length > data.size() || rd(i + length - 4) != 0x0000FFFFu)
      continue;

    blobs.push_back({ i, length, version == 0xFFFF0300u });
    i += length - 1;
  }

  return true;
}

void* build_thread(void*) {
  env::setThreadName("ut3-cache");

  auto* api = static_cast<IDirect3DDevice9*>(S.device.load());
  D3D9DeviceEx* device = dxvk_device(api);
  Rc<DxvkDevice> dxvk = device->GetDXVKDevice();

  const char* path = std::getenv("UT3_CACHE_UPK");
  std::string upk = path ? path : "/app0/game/UTGame/CookedPC/RefShaderCache-PC-D3D-SM3.upk";

  S.phase = Reading;
  S.startMs = now_ms();
  std::vector<uint8_t> data;
  std::vector<Blob> blobs;

  if (!find_blobs(upk.c_str(), data, blobs) || blobs.empty()) {
    std::snprintf(S.reason, sizeof S.reason, "no shader list in the game files");
    Logger::warn(str::format("UT3 cache build: cannot read ", upk));
    S.phase = Off;
    return nullptr;
  }

  S.total = unsigned(blobs.size());
  Logger::info(str::format("UT3 cache build: ", blobs.size(), " shaders in ", upk));

  DxvkStatCounters c0 = dxvk->getStatCounters();
  S.baseDone = c0.getCtr(DxvkStatCounter::PipeTasksDone);
  S.irBase = S.irWritten.load();
  S.phase = Creating;

  std::vector<uint32_t> code;
  double lastSave = now_ms();

  for (size_t i = 0; i < blobs.size(); i++) {
    // What the driver compiled so far goes to its file every few minutes: a quit in the middle loses little
    if (now_ms() - lastSave > 180000.0) {
      ut3_pc_save("while building");
      lastSave = now_ms();
    }

    // Keep a bounded number of compiles queued: the work then follows the progress, and the memory does not balloon
    for (;;) {
      DxvkStatCounters c = dxvk->getStatCounters();
      uint64_t total = c.getCtr(DxvkStatCounter::PipeTasksTotal), done = c.getCtr(DxvkStatCounter::PipeTasksDone);
      S.done = done - S.baseDone.load();
      S.outstanding = total > done ? total - done : 0;

      if (S.outstanding.load() < 1500)
        break;

      usleep(20000);
    }

    const Blob& b = blobs[i];
    code.resize(b.length / 4);
    std::memcpy(code.data(), data.data() + b.offset, b.length);

    HRESULT hr;

    if (b.pixel) {
      IDirect3DPixelShader9* shader = nullptr;
      hr = api->CreatePixelShader(reinterpret_cast<const DWORD*>(code.data()), &shader);
      if (SUCCEEDED(hr) && shader) shader->Release();
    } else {
      IDirect3DVertexShader9* shader = nullptr;
      hr = api->CreateVertexShader(reinterpret_cast<const DWORD*>(code.data()), &shader);
      if (SUCCEEDED(hr) && shader) shader->Release();
    }

    if (FAILED(hr) && S.failed++ < 5)
      Logger::warn(str::format("UT3 cache build: shader ", i, " refused (", std::hex, unsigned(hr), ")"));

    unsigned n = ++S.created;

    if (n % 2000 == 0)
      Logger::info(str::format("UT3 cache build: ", n, " of ", blobs.size(), " shaders handed over after ",
        unsigned((now_ms() - S.startMs.load()) / 1000.0), " s"));
  }

  data.clear();
  data.shrink_to_fit();
  S.phase = Compiling;

  // Until the compile queue and the cache writer are empty and stay so for a few seconds
  int quiet = 0;

  while (quiet < 4) {
    usleep(1000000);
    DxvkStatCounters c = dxvk->getStatCounters();
    uint64_t total = c.getCtr(DxvkStatCounter::PipeTasksTotal), done = c.getCtr(DxvkStatCounter::PipeTasksDone);
    S.done = done - S.baseDone.load();
    S.outstanding = total > done ? total - done : 0;
    quiet = (S.outstanding.load() == 0 && S.irWaiting.load() == 0) ? quiet + 1 : 0;
  }

  ut3_pc_save("build complete");
  S.phase = Done;
  Logger::info(str::format("UT3 cache build: complete, ", S.total.load(), " shaders, ",
    unsigned((now_ms() - S.startMs.load()) / 1000.0), " s"));
  return nullptr;
}

}  // namespace

extern "C" {

// From the bridge, when the game's device exists.
void ut3_cache_device(void* d3d9_device) {
  if (!d3d9_device || S.device.load())
    return;

  static_cast<IDirect3DDevice9*>(d3d9_device)->AddRef();
  S.device = d3d9_device;
}

// From the shader cache's writer, after each batch: shaders written so far, and queued.
void ut3_ps5_shaders(size_t written, size_t waiting) {
  S.irWritten = written;
  S.irWaiting = waiting;
}

// Every frame, from the game thread: in_menu is 1 while a menu with a pointer is open and no video plays.
void ut3_cache_poll(int in_menu) {
  static int armed = 0;

  if (S.phase.load() != Idle || !in_menu || !S.device.load())
    return;

  const char* off = std::getenv("UT3_CACHE_BUILD");

  if (off && !std::strcmp(off, "off")) {
    std::snprintf(S.reason, sizeof S.reason, "off (cachebuild.txt)");
    S.phase = Off;
    return;
  }

  // A few seconds of menu first: the front end is still loading its own shaders
  static double since = 0;

  if (!since)
    since = now_ms();

  if (now_ms() - since < 4000.0 || armed)
    return;

  armed = 1;
  S.phase = Reading;
  pthread_attr_t attr;
  pthread_attr_init(&attr);
  pthread_attr_setstacksize(&attr, 4u << 20);
  pthread_t thread;

  if (pthread_create(&thread, &attr, build_thread, nullptr) == 0) {
    pthread_detach(thread);
  } else {
    std::snprintf(S.reason, sizeof S.reason, "no thread");
    S.phase = Off;
  }
}

// For the panel: fills a one-line status, returns the percent (0-100), or -1 when there is nothing to say yet.
int ut3_cache_status(char* text, size_t size) {
  int phase = S.phase.load();

  if (phase == Idle) {
    std::snprintf(text, size, "shader cache: builds in the main menu");
    return -1;
  }

  if (phase == Off) {
    std::snprintf(text, size, "shader cache: %s", S.reason);
    return -1;
  }

  if (phase == Reading) {
    std::snprintf(text, size, "shader cache: reading the shader list");
    return 0;
  }

  if (phase == Done) {
    std::snprintf(text, size, "shader cache: 100%% (%u shaders)", S.total.load());
    return 100;
  }

  uint64_t total = S.total.load(), created = S.created.load(), done = S.done.load(), out = S.outstanding.load();
  uint64_t irDone = S.irWritten.load() - std::min(S.irWritten.load(), S.irBase.load()), irLeft = S.irWaiting.load();
  uint64_t remaining = total > created ? total - created : 0;
  uint64_t all = done + out + remaining + irDone + irLeft;
  int percent = all ? int((done + irDone) * 100 / all) : 0;

  if (percent > 99)
    percent = 99;

  std::snprintf(text, size, "shader cache: %d%% (%llu of %llu, %llu to save)", percent,
    (unsigned long long)std::min<uint64_t>(done, total), (unsigned long long)total, (unsigned long long)irLeft);
  return percent;
}

}
