#include "StarPerformanceTelemetry.hpp"

#include <chrono>
#include <fstream>
#include <locale>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>

namespace Star::PerformanceTelemetry {

std::atomic<bool> collecting{false};

namespace {

constexpr std::size_t FrameLimit = 262144;
constexpr std::size_t SpanLimit = 1048576;
constexpr std::size_t WorldTickLimit = 524288;
constexpr std::size_t TransferLimit = 524288;

struct CapturedFrame {
  Frame frame;
  std::optional<std::uint64_t> gpuNs;
};

struct Span {
  char const* name;
  std::uint64_t thread;
  Time begin;
  Time end;
};

struct WorldTick {
  std::uint64_t thread;
  std::uint64_t tickId;
  Time begin;
  Time cost;
  double debtMs;
  int fidelity;
};

struct Transfer {
  std::uint64_t connectionId;
  Time time;
  std::size_t bytes;
  std::size_t bufferedBytes;
  bool sent;
};

struct Capture {
  std::filesystem::path directory;
  std::vector<CapturedFrame> frames;
  std::vector<Span> spans;
  std::vector<WorldTick> worldTicks;
  std::vector<Transfer> transfers;
  std::uint64_t droppedFrames = 0;
  std::uint64_t droppedSpans = 0;
  std::uint64_t droppedWorldTicks = 0;
  std::uint64_t droppedTransfers = 0;
};

std::mutex captureMutex;
std::unique_ptr<Capture> capture;
std::atomic<std::uint64_t> nextThread{0};
std::uint64_t nextConnection = 0;

std::uint64_t threadId() {
  static thread_local auto id = nextThread.fetch_add(1, std::memory_order_relaxed);
  return id;
}

std::ofstream output(std::filesystem::path const& file) {
  std::ofstream stream(file, std::ios::binary);
  stream.exceptions(std::ios::badbit | std::ios::failbit);
  stream.imbue(std::locale::classic());
  return stream;
}

}

Time now() noexcept {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(
      std::chrono::steady_clock::now().time_since_epoch()).count();
}

RenderCounters& renderCounters() {
  static thread_local RenderCounters counters;
  return counters;
}

VisualEventCounters& visualEventCounters() {
  static thread_local VisualEventCounters counters;
  return counters;
}

bool start(std::filesystem::path const& directory) noexcept {
  try {
    std::lock_guard<std::mutex> lock(captureMutex);
    if (capture || std::filesystem::exists(directory))
      return false;
    auto result = std::make_unique<Capture>();
    result->directory = directory;
    result->frames.reserve(FrameLimit);
    result->spans.reserve(SpanLimit);
    result->worldTicks.reserve(WorldTickLimit);
    result->transfers.reserve(TransferLimit);
    if (!std::filesystem::create_directories(directory))
      return false;
    capture = std::move(result);
    collecting.store(true, std::memory_order_relaxed);
    return true;
  } catch (std::exception const&) {
    return false;
  }
}

void recordFrame(Frame const& frame) {
  std::lock_guard<std::mutex> lock(captureMutex);
  if (!capture)
    return;
  if (capture->frames.size() == FrameLimit)
    ++capture->droppedFrames;
  else
    capture->frames.push_back({frame, {}});
}

void recordGpuTime(std::uint64_t frameId, std::uint64_t durationNs) {
  std::lock_guard<std::mutex> lock(captureMutex);
  if (capture && frameId < capture->frames.size() && capture->frames[frameId].frame.id == frameId)
    capture->frames[frameId].gpuNs = durationNs;
}

void recordSpan(char const* name, Time begin, Time end) {
  std::lock_guard<std::mutex> lock(captureMutex);
  if (!capture)
    return;
  if (capture->spans.size() == SpanLimit)
    ++capture->droppedSpans;
  else
    capture->spans.push_back({name, threadId(), begin, end});
}

void recordWorldTick(std::uint64_t tickId, Time begin, Time cost, double debtMs, int fidelity) {
  std::lock_guard<std::mutex> lock(captureMutex);
  if (!capture)
    return;
  if (capture->worldTicks.size() == WorldTickLimit)
    ++capture->droppedWorldTicks;
  else
    capture->worldTicks.push_back({threadId(), tickId, begin, cost, debtMs, fidelity});
}

void recordTcpTransfer(std::uint64_t& connectionId, bool sent, std::size_t bytes, std::size_t bufferedBytes) {
  auto time = now();
  std::lock_guard<std::mutex> lock(captureMutex);
  if (!capture)
    return;
  if (capture->transfers.size() == TransferLimit) {
    ++capture->droppedTransfers;
    return;
  }
  if (connectionId == 0)
    connectionId = ++nextConnection;
  capture->transfers.push_back({connectionId, time, bytes, bufferedBytes, sent});
}

bool finish() noexcept {
  try {
    std::unique_ptr<Capture> result;
    {
      std::lock_guard<std::mutex> lock(captureMutex);
      collecting.store(false, std::memory_order_relaxed);
      result = std::move(capture);
    }
    if (!result)
      return true;

    auto frames = output(result->directory / "frames.csv");
    frames << "frame_id,tick_id,update_count,begin_ns,update_ns,render_ns,submit_ns,swap_return_ns,target_update_hz,swap_interval,gpu_ns,"
              "texture_upload_bytes,texture_upload_redefinitions,atlas_subimage_calls,renderer_draw_calls,texture_subimage_updates,"
              "target_render_fps,overdue_tick_ns,skipped_render_slots,gpu_queue_skips,imgui_draw_lists,"
              "world_preparations,entity_particles,entity_audio,swap_begin_ns\n";
    for (auto const& sample : result->frames) {
      auto const& f = sample.frame;
      frames << f.id << ',' << f.tickId << ',' << f.updateCount << ',' << f.begin << ',' << f.update << ','
             << f.render << ',' << f.submit << ',' << f.swapReturn << ',' << f.targetUpdateHz << ',';
      if (f.swapIntervalKnown)
        frames << f.swapInterval;
      frames << ',';
      if (sample.gpuNs)
        frames << *sample.gpuNs;
      auto const& counters = f.renderCounters;
      frames << ',' << counters.textureUploadBytes << ',' << counters.textureUploadRedefinitions
             << ',' << counters.atlasSubimageCalls << ',' << counters.rendererDrawCalls
             << ',' << counters.textureSubimageUpdates << ',' << f.targetRenderFps
             << ',' << f.overdueTickNs << ',' << f.skippedRenderSlots << ',' << f.gpuQueueSkips
             << ',' << f.imguiDrawLists << ',' << f.visualEvents.worldPreparations
             << ',' << f.visualEvents.entityParticles << ',' << f.visualEvents.entityAudio << ',' << f.swapBegin << '\n';
    }
    frames.close();

    auto spans = output(result->directory / "spans.csv");
    spans << "name,thread,begin_ns,end_ns\n";
    for (auto const& s : result->spans)
      spans << s.name << ',' << s.thread << ',' << s.begin << ',' << s.end << '\n';
    spans.close();

    auto worlds = output(result->directory / "worlds.csv");
    worlds << "world_session_id,tick_id,begin_ns,cost_ns,debt_ms,fidelity\n";
    for (auto const& tick : result->worldTicks)
      worlds << tick.thread << ',' << tick.tickId << ',' << tick.begin << ',' << tick.cost
             << ',' << tick.debtMs << ',' << tick.fidelity << '\n';
    worlds.close();

    auto connections = output(result->directory / "connections.csv");
    connections << "connection_id,time_ns,direction,wire_bytes,buffered_bytes\n";
    for (auto const& transfer : result->transfers)
      connections << transfer.connectionId << ',' << transfer.time << ',' << (transfer.sent ? "tx" : "rx")
                  << ',' << transfer.bytes << ',' << transfer.bufferedBytes << '\n';
    connections.close();

    auto meta = output(result->directory / "capture.json");
    meta << "{\"schema\":1,\"clock_domain\":\"process_steady_clock\",\"time_unit\":\"ns\","
         << "\"frames\":" << result->frames.size() << ",\"spans\":" << result->spans.size()
         << ",\"dropped_frames\":" << result->droppedFrames << ",\"dropped_spans\":" << result->droppedSpans
         << ",\"world_ticks\":" << result->worldTicks.size() << ",\"dropped_world_ticks\":" << result->droppedWorldTicks
         << ",\"tcp_transfers\":" << result->transfers.size() << ",\"dropped_tcp_transfers\":" << result->droppedTransfers
         << ",\"display_interval_ms\":null,\"display_reason\":\"no_display_events_in_engine_capture\""
         << ",\"gpu_missing_reason\":\"timer_query_unsupported_busy_or_not_ready_before_shutdown\"}\n";
    meta.close();
    return true;
  } catch (std::exception const&) {
    return false;
  }
}

}
