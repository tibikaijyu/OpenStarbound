#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace Star {

// Both clocks use the same monotonic nanosecond time base. Only the render
// clock may skip elapsed slots. Simulation advances once per completed update.
class FixedFrameClock {
public:
  using Time = std::int64_t;

  FixedFrameClock(Time now, double updateHz, unsigned renderHz)
    : m_tickStart(now), m_renderStart(now),
      m_tickPeriod(NanosecondsPerSecond / updateHz),
      m_renderPeriod(NanosecondsPerSecond / renderHz) {}

  bool tickDue(Time now) const { return now >= tickDeadline(); }
  bool exactlyOneTickDue(Time now) const { return tickDue(now) && now < tickDeadline(1); }
  bool frameDue(Time now) const { return now >= renderDeadline(); }

  void finishTick() { ++m_tickIndex; }

  // Call at the start of a due frame. Skip missed presentation slots without
  // changing when the next simulation update is due.
  std::uint64_t beginFrame(Time now) {
    auto skipped = advanceToCurrentRenderSlot(now);
    ++m_renderIndex;
    return skipped;
  }

  // Shift the due slot and the following render deadlines. Keep accounting for
  // slots already missed before a long tick or a blocked swap.
  std::uint64_t deferFrame(Time now, Time target) {
    auto skipped = advanceToCurrentRenderSlot(now);
    m_renderStart += std::max<Time>(0, target - renderDeadline());
    return skipped;
  }

  void setRenderRate(Time now, unsigned renderHz, bool alignTickPhase = false) {
    double period = NanosecondsPerSecond / renderHz;
    bool aligned = false;
    if (alignTickPhase) {
      double framesPerTick = m_tickPeriod / period;
      auto integral = std::round(framesPerTick);
      aligned = integral >= 2 && std::abs(framesPerTick - integral) < 1e-9;
    }
    if (period != m_renderPeriod || aligned != m_renderPhaseAligned) {
      m_renderPeriod = period;
      m_renderPhaseAligned = aligned;
      resetRenderSchedule(now);
    }
  }

  bool renderPhaseAligned() const { return m_renderPhaseAligned; }

  void excludeSuspendedTime(Time suspendedAt, Time resumedAt) {
    m_tickStart += resumedAt - suspendedAt;
    resetRenderSchedule(resumedAt);
  }

  Time nextDeadline() const { return std::min(tickDeadline(), renderDeadline()); }

  Time overdueTickNs(Time now) const { return std::max<Time>(0, now - tickDeadline()); }

  float interpolation(Time now) const {
    return static_cast<float>(std::clamp(1.0 + (now - m_tickStart) / m_tickPeriod - m_tickIndex, 0.0, 1.0));
  }

private:
  static constexpr double NanosecondsPerSecond = 1'000'000'000;

  void resetRenderSchedule(Time now) {
    m_renderIndex = 0;
    if (!m_renderPhaseAligned) {
      m_renderStart = now;
      return;
    }

    // At an integer render/update ratio the half-period offset is the same
    // after each tick. Re-enter the phase without catching up elapsed frames.
    m_renderStart = m_tickStart + std::llround(m_renderPeriod / 2);
    if (now > m_renderStart)
      m_renderIndex = static_cast<std::uint64_t>(std::ceil((now - m_renderStart - 0.5) / m_renderPeriod));
  }

  std::uint64_t advanceToCurrentRenderSlot(Time now) {
    auto elapsedSlots = static_cast<std::uint64_t>(std::floor((now - m_renderStart + 0.5) / m_renderPeriod));
    auto skipped = std::max(m_renderIndex, elapsedSlots) - m_renderIndex;
    m_renderIndex += skipped;
    return skipped;
  }

  Time tickDeadline(std::uint64_t ticksAhead = 0) const {
    return m_tickStart + std::llround((m_tickIndex + ticksAhead) * m_tickPeriod);
  }
  Time renderDeadline() const { return m_renderStart + std::llround(m_renderIndex * m_renderPeriod); }

  Time m_tickStart;
  Time m_renderStart;
  double m_tickPeriod;
  double m_renderPeriod;
  std::uint64_t m_tickIndex = 0;
  std::uint64_t m_renderIndex = 0;
  bool m_renderPhaseAligned = false;
};

}
