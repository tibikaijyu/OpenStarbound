#pragma once

#include "StarWorldRenderData.hpp"

namespace Star {

// Keep at most one completed light map. A world transition invalidates work
// already running as well as work that completed before the transition.
class WorldLightingResults {
public:
  uint64_t invalidate() {
    MutexLocker locker(m_mutex);
    m_ready.reset();
    return ++m_generation;
  }

  bool publish(WorldLightRenderData result) {
    MutexLocker locker(m_mutex);
    if (result.generation != m_generation)
      return false;
    m_ready = std::move(result);
    return true;
  }

  bool tryTake(WorldLightRenderData& output) {
    MutexLocker locker(m_mutex, false);
    if (!locker.tryLock() || !m_ready)
      return false;
    output = m_ready.take();
    return true;
  }

private:
  Mutex m_mutex;
  uint64_t m_generation = 0;
  Maybe<WorldLightRenderData> m_ready;
};

}
