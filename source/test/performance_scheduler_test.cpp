#include "gtest/gtest.h"

#include "StarPerformanceScheduler.hpp"
#include "StarSectorArray2D.hpp"

#include <array>
#include <chrono>
#include <future>
#include <stdexcept>
#include <thread>

using namespace Star;
using Scheduler = PerformanceScheduler;

namespace {
  Scheduler::Request request(uint64_t world, uint32_t order, size_t bytes, Scheduler::Work work) {
    return {{world, 2, 3, 4, order}, Scheduler::Kind::Terrain, Scheduler::Priority::Visible, bytes, std::move(work)};
  }

  Scheduler::Submission submitEventually(Scheduler& scheduler, Scheduler::Request const& job) {
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    do {
      auto result = scheduler.submit(job);
      if (result != Scheduler::Submission::Contended)
        return result;
      std::this_thread::yield();
    } while (std::chrono::steady_clock::now() < deadline);
    return Scheduler::Submission::Contended;
  }
}

TEST(PerformanceScheduler, SerialSubmissionRespectsReservationsAndDefersExecution) {
  Scheduler scheduler(0, {4, 2, 24});
  unsigned calls = 0;
  auto work = [&](auto const&) { return std::any(++calls); };

  EXPECT_EQ(scheduler.submit(request(1, 0, 8, work)), Scheduler::Submission::Accepted);
  EXPECT_EQ(scheduler.submit(request(1, 1, 8, work)), Scheduler::Submission::Accepted);
  EXPECT_EQ(scheduler.submit(request(1, 2, 4, work)), Scheduler::Submission::Full);
  EXPECT_EQ(scheduler.submit(request(2, 2, 9, work)), Scheduler::Submission::Full);
  EXPECT_EQ(calls, 0u);
  EXPECT_EQ(scheduler.runSerial(1), 1u);
  EXPECT_EQ(calls, 1u);
  EXPECT_EQ(scheduler.usage().reservedBytes, 16u);

  auto results = scheduler.pollCompleted(Scheduler::Kind::Terrain);
  ASSERT_EQ(results.size(), 1u);
  EXPECT_EQ(std::any_cast<unsigned>(results[0].result), 1u);
  EXPECT_EQ(scheduler.usage().reservedBytes, 8u);
  scheduler.stopAccepting();
  EXPECT_EQ(scheduler.submit(request(2, 3, 1, work)), Scheduler::Submission::Closed);
  scheduler.drain();
  results = scheduler.pollCompleted(Scheduler::Kind::Terrain);
  ASSERT_EQ(results.size(), 1u);
  EXPECT_EQ(results[0].key.originalOrder, 1u);
  EXPECT_EQ(std::any_cast<unsigned>(results[0].result), 2u);
}

TEST(PerformanceScheduler, ParallelResultsRetainInputOrderAndFailures) {
  for (auto workers : {0u, 1u, 3u}) {
    Scheduler scheduler(workers);
    for (uint32_t order = 0; order < 7; ++order) {
      auto job = request(1, order, 64, [order](auto const&) -> std::any {
        if (order == 0)
          std::this_thread::sleep_for(std::chrono::milliseconds(8));
        if (order == 3)
          throw std::runtime_error("fixture failure");
        return order * 29;
      });
      ASSERT_EQ(submitEventually(scheduler, job), Scheduler::Submission::Accepted);
    }
    scheduler.stopAccepting();
    scheduler.drain();

    auto results = scheduler.pollCompleted(Scheduler::Kind::Terrain);
    ASSERT_EQ(results.size(), 7u);
    for (uint32_t order = 0; order < results.size(); ++order) {
      auto const& result = results[order];
      EXPECT_EQ(result.key.originalOrder, order);
      if (order == 3) {
        EXPECT_EQ(result.status, Scheduler::Status::Failed);
        ASSERT_TRUE(result.error);
        EXPECT_THROW(std::rethrow_exception(result.error), std::runtime_error);
      } else {
        EXPECT_EQ(result.status, Scheduler::Status::Complete);
        EXPECT_EQ(std::any_cast<uint32_t>(result.result), order * 29);
      }
    }
    EXPECT_EQ(scheduler.usage().jobs, 0u);
    EXPECT_LE(scheduler.usage().peakActiveWorkers, workers);
  }
}

TEST(PerformanceScheduler, ResizePreservesQueuedAndRunningJobsAcrossSerialMode) {
  std::promise<void> started;
  std::promise<void> release;
  auto released = release.get_future();
  Scheduler scheduler(0);
  auto slow = request(1, 0, 8, [&](auto const&) -> std::any {
    started.set_value();
    released.wait_for(std::chrono::seconds(2));
    return 10;
  });
  ASSERT_EQ(scheduler.submit(slow), Scheduler::Submission::Accepted);
  ASSERT_EQ(scheduler.submit(request(1, 1, 8, [](auto const&) { return std::any(20); })), Scheduler::Submission::Accepted);

  scheduler.setWorkerCount(1);
  EXPECT_EQ(scheduler.workerCount(), 1u);
  ASSERT_EQ(started.get_future().wait_for(std::chrono::seconds(2)), std::future_status::ready);
  auto resize = std::async(std::launch::async, [&] { scheduler.setWorkerCount(0); });
  EXPECT_EQ(resize.wait_for(std::chrono::milliseconds(20)), std::future_status::timeout);
  release.set_value();
  resize.get();

  EXPECT_EQ(scheduler.workerCount(), 0u);
  EXPECT_EQ(scheduler.usage().activeWorkers, 0u);
  auto results = scheduler.pollCompleted(Scheduler::Kind::Terrain);
  ASSERT_EQ(results.size(), 2u);
  EXPECT_EQ(std::any_cast<int>(results[0].result), 10);
  EXPECT_EQ(std::any_cast<int>(results[1].result), 20);
  EXPECT_EQ(scheduler.usage().reservedBytes, 0u);

  ASSERT_EQ(scheduler.submit(request(1, 2, 8, [](auto const&) { return std::any(30); })), Scheduler::Submission::Accepted);
  EXPECT_EQ(scheduler.runSerial(1), 1u);
  scheduler.setWorkerCount(3);
  EXPECT_EQ(scheduler.workerCount(), 3u);
  EXPECT_TRUE(scheduler.tryRunBatch(3, 8, [](size_t) {}));
}

TEST(PerformanceScheduler, CancellingWorldRetiresRunningAndQueuedJobs) {
  std::promise<void> started;
  std::promise<void> release;
  auto released = release.get_future();
  std::atomic<unsigned> calls = 0;
  Scheduler scheduler(1);
  auto slow = request(11, 0, 8, [&](auto const& cancelled) -> std::any {
    started.set_value();
    released.wait_for(std::chrono::seconds(2));
    return cancelled ? 0 : 4;
  });
  ASSERT_EQ(submitEventually(scheduler, slow), Scheduler::Submission::Accepted);
  ASSERT_EQ(started.get_future().wait_for(std::chrono::seconds(2)), std::future_status::ready);
  auto work = [&](auto const&) { return std::any(++calls); };
  EXPECT_EQ(submitEventually(scheduler, request(11, 1, 8, work)), Scheduler::Submission::Accepted);
  EXPECT_EQ(submitEventually(scheduler, request(12, 2, 8, work)), Scheduler::Submission::Accepted);
  scheduler.cancelWorld(11);
  release.set_value();
  scheduler.stopAccepting();
  scheduler.drain();

  auto results = scheduler.pollCompleted(Scheduler::Kind::Terrain);
  ASSERT_EQ(results.size(), 3u);
  EXPECT_EQ(results[0].status, Scheduler::Status::Cancelled);
  EXPECT_EQ(results[1].status, Scheduler::Status::Cancelled);
  EXPECT_EQ(results[2].status, Scheduler::Status::Complete);
  EXPECT_EQ(calls.load(), 1u);
  EXPECT_EQ(scheduler.usage().reservedBytes, 0u);
}

TEST(PerformanceScheduler, AgedWorkIsNotStarvedByCriticalJobs) {
  Scheduler scheduler(0, {32, 16, 512});
  bool backgroundRan = false;
  auto background = request(1, 0, 8, [&](auto const&) { backgroundRan = true; return std::any{}; });
  background.priority = Scheduler::Priority::Background;
  ASSERT_EQ(scheduler.submit(background), Scheduler::Submission::Accepted);

  unsigned criticalRan = 0;
  for (uint32_t order = 1; order <= 25; ++order) {
    auto critical = request(2 + order, order, 8, [&](auto const&) { ++criticalRan; return std::any{}; });
    critical.priority = Scheduler::Priority::Critical;
    ASSERT_EQ(scheduler.submit(critical), Scheduler::Submission::Accepted);
    ASSERT_EQ(scheduler.runSerial(1), 1u);
    if (order <= 24)
      EXPECT_FALSE(backgroundRan);
  }

  EXPECT_TRUE(backgroundRan);
  EXPECT_EQ(criticalRan, 24u);
  scheduler.stopAccepting();
  scheduler.drain();
  EXPECT_EQ(criticalRan, 25u);
}

TEST(PerformanceScheduler, SectorSnapshotsMatchAcrossModesAndNestedWorkCannotWait) {
  using Sectors = SectorArray2D<int, 4>;
  Sectors source(4, 3);
  source.loadSector({0, 0}, make_unique<Sectors::Array>(17));
  source.loadSector({2, 1}, make_unique<Sectors::Array>(42));
  source.loadSector({3, 2}, make_unique<Sectors::Array>(8));
  std::array<int, 16 * 12> expected{};
  for (unsigned workers : {0u, 1u, 3u}) {
    Scheduler scheduler(workers);
    std::array<int, 16 * 12> actual{};
    std::atomic<bool> nested = false;
    EXPECT_TRUE(source.evalColumnsParallel(1, 2, 14, 10, [&](size_t x, size_t y, int const* column, size_t count) {
      if (scheduler.tryRunBatch(3, 8, [](size_t) {}))
        nested = true;
      for (size_t i = 0; i < count; ++i)
        actual.at(x * 12 + y + i) = column ? column[i] : -1;
      return true;
    }, true, &scheduler));
    EXPECT_FALSE(nested.load());
    if (workers == 0)
      expected = actual;
    else
      EXPECT_EQ(actual, expected);
    EXPECT_EQ(scheduler.usage().peakActiveWorkers, workers);
    EXPECT_EQ(scheduler.usage().jobs, 0u);
  }
}
