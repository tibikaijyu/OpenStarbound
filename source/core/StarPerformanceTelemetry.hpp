#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>

namespace Star::PerformanceTelemetry {

// A process-local steady-clock timestamp in nanoseconds.
using Time = std::int64_t;

struct RenderCounters {
  std::uint64_t textureUploadBytes = 0;
  std::uint64_t textureUploadRedefinitions = 0;
  std::uint64_t atlasSubimageCalls = 0;
  std::uint64_t rendererDrawCalls = 0;
  std::uint64_t textureSubimageUpdates = 0;
};

struct VisualEventCounters {
  std::uint64_t worldPreparations = 0;
  std::uint64_t entityParticles = 0;
  std::uint64_t entityAudio = 0;
};

struct Frame {
  std::uint64_t id = 0;
  std::uint64_t tickId = 0;
  int updateCount = 0;
  Time begin = 0;
  Time update = 0;
  Time render = 0;
  Time submit = 0;
  Time swapBegin = 0;
  Time swapReturn = 0;
  double targetUpdateHz = 0;
  unsigned targetRenderFps = 0;
  Time overdueTickNs = 0;
  std::uint64_t skippedRenderSlots = 0;
  std::uint64_t gpuQueueSkips = 0;
  unsigned imguiDrawLists = 0;
  int swapInterval = 0;
  bool swapIntervalKnown = false;
  RenderCounters renderCounters;
  VisualEventCounters visualEvents;
};

extern std::atomic<bool> collecting;

inline bool enabled() {
  return collecting.load(std::memory_order_relaxed);
}

bool start(std::filesystem::path const& directory) noexcept;
bool finish() noexcept;
Time now() noexcept;
void recordFrame(Frame const& frame);
void recordGpuTime(std::uint64_t frameId, std::uint64_t durationNs);
void recordSpan(char const* name, Time begin, Time end);
void recordWorldTick(std::uint64_t tickId, Time begin, Time cost, double debtMs, int fidelity);
void recordTcpTransfer(std::uint64_t& connectionId, bool sent, std::size_t bytes, std::size_t bufferedBytes);
RenderCounters& renderCounters();
VisualEventCounters& visualEventCounters();

// Names are string literals retained through the end of capture.
class Scope {
public:
  explicit Scope(char const* name) : m_name(name), m_active(enabled()) {
    if (m_active)
      m_begin = now();
  }

  ~Scope() {
    if (m_active)
      recordSpan(m_name, m_begin, now());
  }

  Scope(Scope const&) = delete;
  Scope& operator=(Scope const&) = delete;

private:
  char const* m_name;
  bool m_active;
  Time m_begin = 0;
};

}
