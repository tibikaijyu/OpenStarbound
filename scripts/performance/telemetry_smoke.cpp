#include "StarPerformanceTelemetry.hpp"

#include <cassert>
#include <filesystem>
#include <thread>

using namespace Star::PerformanceTelemetry;

int main(int argc, char** argv) {
  assert(argc == 2);
  auto output = std::filesystem::u8path(argv[1]);
  assert(!enabled());
  { Scope disabled("disabled"); }
  assert(finish() && !std::filesystem::exists(output));
  assert(start(output) && enabled());
  assert(!start(output));

  auto begin = now();
  for (std::uint64_t id = 0; id <= 100; ++id) {
    auto timestamp = begin + static_cast<Time>(id) * 10'000'000;
    if (id == 100)
      timestamp += 50'000'000;
    Frame frame;
    frame.id = id;
    frame.tickId = id + 1;
    frame.updateCount = 1;
    frame.begin = timestamp;
    frame.update = timestamp + 100'000;
    frame.render = timestamp + 200'000;
    frame.submit = timestamp + 300'000;
    frame.swapBegin = timestamp + 350'000;
    frame.swapReturn = timestamp + 400'000;
    frame.targetUpdateHz = 60.0;
    frame.swapInterval = 1;
    frame.swapIntervalKnown = true;
    frame.renderCounters = {128, 1, 0, 2};
    recordFrame(frame);
  }
  recordGpuTime(2, 4'000'000);
  recordWorldTick(1, begin, 12'000'000, 7, 2);
  std::uint64_t connectionId = 0;
  recordTcpTransfer(connectionId, true, 128, 16);
  recordTcpTransfer(connectionId, false, 256, 0);
  auto writeSpans = [] {
    for (int i = 0; i < 50; ++i) {
      Scope span("cpu.synthetic");
    }
  };
  std::thread first(writeSpans);
  std::thread second(writeSpans);
  first.join();
  second.join();
  assert(finish() && !enabled());
  assert(!start(output));
}
