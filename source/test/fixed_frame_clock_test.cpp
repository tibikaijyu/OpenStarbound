#include "gtest/gtest.h"
#include "StarFixedFrameClock.hpp"

using namespace Star;

TEST(FixedFrameClock, RenderCapsUseTheSameTickSchedule) {
  for (unsigned cap : {60u, 120u, 144u, 165u, 240u}) {
    FixedFrameClock clock(0, 60, cap);
    unsigned ticks = 0;
    unsigned frames = 0;
    unsigned renderOnlyFrames = 0;
    while (clock.nextDeadline() < 20'000'000'000) {
      auto now = clock.nextDeadline();
      bool tick = clock.tickDue(now);
      if (tick) {
        EXPECT_EQ(now, std::llround(1e9 * ticks / 60));
        ++ticks;
        clock.finishTick();
      }
      if (clock.frameDue(now)) {
        EXPECT_EQ(clock.beginFrame(now), 0u);
        ++frames;
        renderOnlyFrames += !tick;
      }
      EXPECT_GT(clock.nextDeadline(), now);
    }
    EXPECT_EQ(ticks, 1200u);
    EXPECT_EQ(frames, 20 * cap);
    EXPECT_EQ(renderOnlyFrames != 0, cap > 60);
  }
}

TEST(FixedFrameClock, TickPhaseAlignmentKeepsTheTickAndRenderRates) {
  for (unsigned cap : {120u, 180u, 240u}) {
    FixedFrameClock clock(0, 60, cap);
    clock.setRenderRate(0, cap, true);
    ASSERT_TRUE(clock.renderPhaseAligned());
    unsigned ticks = 0;
    unsigned frames = 0;
    while (clock.nextDeadline() < 1'000'000'000) {
      auto now = clock.nextDeadline();
      if (clock.tickDue(now)) {
        EXPECT_FALSE(clock.frameDue(now));
        EXPECT_EQ(now, std::llround(1e9 * ticks++ / 60));
        clock.finishTick();
      } else {
        auto idealDeadline = 1e9 * (frames + 0.5) / cap;
        EXPECT_NEAR(now, idealDeadline, 1);
        EXPECT_EQ(clock.beginFrame(now), 0u);
        ++frames;
      }
    }
    EXPECT_EQ(ticks, 60u);
    EXPECT_EQ(frames, cap);
  }
}

TEST(FixedFrameClock, TickPhaseAlignmentResumesAtTheNextSlotAfterChangingCaps) {
  FixedFrameClock clock(0, 60, 240);
  clock.setRenderRate(0, 240, true);
  clock.finishTick();
  EXPECT_EQ(clock.nextDeadline(), 2'083'333);
  clock.beginFrame(clock.nextDeadline());

  clock.setRenderRate(9'000'000, 30, true);
  EXPECT_FALSE(clock.renderPhaseAligned());
  EXPECT_EQ(clock.nextDeadline(), 9'000'000);
  clock.beginFrame(clock.nextDeadline());

  clock.setRenderRate(10'000'000, 240, true);
  EXPECT_EQ(clock.nextDeadline(), 10'416'666);
  EXPECT_FALSE(clock.tickDue(16'666'666));
  EXPECT_TRUE(clock.tickDue(16'666'667));

  clock.setRenderRate(11'000'000, 144, true);
  EXPECT_FALSE(clock.renderPhaseAligned());
  EXPECT_EQ(clock.nextDeadline(), 11'000'000);
}

TEST(FixedFrameClock, ResumedTickPhaseAlignmentDoesNotDisplaceTheSimulation) {
  FixedFrameClock clock(0, 60, 240);
  clock.setRenderRate(0, 240, true);
  clock.finishTick();
  clock.beginFrame(clock.nextDeadline());

  constexpr auto sleepStart = 12'000'000;
  constexpr auto wake = 1'000'000'000;
  clock.excludeSuspendedTime(sleepStart, wake);
  ASSERT_TRUE(clock.renderPhaseAligned());
  EXPECT_FALSE(clock.frameDue(wake));
  EXPECT_EQ(clock.nextDeadline(), 1'002'583'333);
  EXPECT_FALSE(clock.tickDue(1'004'666'666));
  EXPECT_TRUE(clock.tickDue(1'004'666'667));
}

TEST(FixedFrameClock, LongStallSkipsRenderSlotsWithoutDiscardingTicks) {
  FixedFrameClock clock(0, 60, 240);
  clock.finishTick();
  EXPECT_EQ(clock.beginFrame(0), 0u);
  constexpr auto stalledUntil = 105'000'000;
  EXPECT_EQ(clock.beginFrame(stalledUntil), 24u);

  // Simulate the application's bounded catch-up loop.
  for (int i = 0; i < 3; ++i) {
    EXPECT_TRUE(clock.tickDue(stalledUntil));
    clock.finishTick();
  }
  EXPECT_TRUE(clock.tickDue(stalledUntil));
  EXPECT_GT(clock.overdueTickNs(stalledUntil), 30'000'000);
  EXPECT_FLOAT_EQ(clock.interpolation(stalledUntil), 1.f);
  for (int i = 0; i < 3; ++i) {
    ASSERT_TRUE(clock.tickDue(stalledUntil));
    clock.finishTick();
  }
  EXPECT_FALSE(clock.tickDue(stalledUntil));
  EXPECT_FLOAT_EQ(clock.interpolation(stalledUntil), 0.3f);
}

TEST(FixedFrameClock, UnfocusedRenderCapDoesNotRescheduleSimulation) {
  FixedFrameClock clock(0, 60, 144);
  clock.finishTick();
  clock.beginFrame(0);
  clock.setRenderRate(2'000'000, 30);
  EXPECT_EQ(clock.beginFrame(2'000'000), 0u);
  EXPECT_FALSE(clock.frameDue(16'666'667));
  EXPECT_TRUE(clock.tickDue(16'666'667));
  clock.finishTick();
  EXPECT_EQ(clock.nextDeadline(), 33'333'333);
}

TEST(FixedFrameClock, RenderingBeforeTheLastDueTickKeepsItsDeadline) {
  FixedFrameClock clock(0, 60, 60);
  clock.finishTick();
  clock.beginFrame(0);

  EXPECT_FALSE(clock.exactlyOneTickDue(16'666'666));
  EXPECT_TRUE(clock.exactlyOneTickDue(16'666'667));
  constexpr auto now = 33'333'333;
  EXPECT_FALSE(clock.exactlyOneTickDue(now));
  clock.finishTick();
  ASSERT_TRUE(clock.exactlyOneTickDue(now));
  EXPECT_EQ(clock.beginFrame(now), 1u);
  EXPECT_EQ(clock.nextDeadline(), now);
  clock.finishTick();
  EXPECT_FALSE(clock.tickDue(now));
  EXPECT_EQ(clock.nextDeadline(), 50'000'000);
}

TEST(FixedFrameClock, DisplayPhaseDeferralPreservesTicksAndMissedSlots) {
  FixedFrameClock clock(0, 60, 60);
  clock.finishTick();
  EXPECT_EQ(clock.beginFrame(0), 0u);

  constexpr auto afterStall = 50'000'000;
  constexpr auto drawAfterBlank = 55'000'000;
  ASSERT_TRUE(clock.frameDue(afterStall));
  EXPECT_EQ(clock.deferFrame(afterStall, drawAfterBlank), 2u);
  EXPECT_FALSE(clock.frameDue(afterStall));

  EXPECT_EQ(clock.nextDeadline(), 16'666'667);
  clock.finishTick();
  EXPECT_EQ(clock.nextDeadline(), 33'333'333);
  clock.finishTick();
  EXPECT_EQ(clock.nextDeadline(), afterStall);
  clock.finishTick();

  EXPECT_EQ(clock.nextDeadline(), drawAfterBlank);
  EXPECT_EQ(clock.beginFrame(drawAfterBlank), 0u);
  EXPECT_EQ(clock.nextDeadline(), 66'666'667);
  clock.finishTick();
  EXPECT_EQ(clock.nextDeadline(), 71'666'667);
}

TEST(FixedFrameClock, DisplayPhaseDeferralLeavesTheLastCatchupTickRunnable) {
  FixedFrameClock clock(0, 60, 60);
  clock.finishTick();
  clock.beginFrame(0);

  constexpr auto now = 50'000'000;
  constexpr auto drawAfterBlank = 55'000'000;
  clock.finishTick();
  clock.finishTick();
  ASSERT_TRUE(clock.exactlyOneTickDue(now));
  ASSERT_TRUE(clock.frameDue(now));

  EXPECT_EQ(clock.deferFrame(now, drawAfterBlank), 2u);
  EXPECT_FALSE(clock.frameDue(now));
  ASSERT_EQ(clock.nextDeadline(), now);
  clock.finishTick();
  EXPECT_FALSE(clock.tickDue(drawAfterBlank));
  EXPECT_EQ(clock.nextDeadline(), drawAfterBlank);
  EXPECT_EQ(clock.beginFrame(drawAfterBlank), 0u);
  EXPECT_EQ(clock.nextDeadline(), 66'666'667);
}

TEST(FixedFrameClock, SuspensionPreservesDebtOwedBeforeEnteringSleep) {
  FixedFrameClock clock(0, 60, 144);
  clock.finishTick();
  clock.beginFrame(0);
  constexpr auto beforeSleep = 25'000'000;
  constexpr auto afterSleep = 10'000'000'000;

  auto debt = clock.overdueTickNs(beforeSleep);
  clock.excludeSuspendedTime(beforeSleep, afterSleep);
  EXPECT_EQ(clock.overdueTickNs(afterSleep), debt);
  EXPECT_TRUE(clock.tickDue(afterSleep));
  EXPECT_TRUE(clock.frameDue(afterSleep));
  EXPECT_EQ(clock.beginFrame(afterSleep), 0u);
  clock.finishTick();
  EXPECT_FALSE(clock.tickDue(afterSleep));
}
