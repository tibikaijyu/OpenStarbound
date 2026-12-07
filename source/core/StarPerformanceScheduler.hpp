#pragma once

#include "StarWorkerPool.hpp"

#include <any>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <list>
#include <mutex>
#include <vector>

namespace Star {

class PerformanceScheduler {
public:
  static constexpr unsigned MaxConfiguredWorkers = 16;

  enum class Kind { Terrain, PathQuery, WorldSave };
  enum class Priority { Background, Streaming, Visible, Critical };
  enum class Submission { Accepted, Full, Contended, Closed, Invalid };
  enum class Status { Complete, Cancelled, Failed };

  struct Key {
    uint64_t worldEpoch;
    uint64_t sourceGeneration;
    uint64_t tick;
    uint32_t phase;
    uint32_t originalOrder;

    bool operator==(Key const& other) const {
      return worldEpoch == other.worldEpoch && sourceGeneration == other.sourceGeneration
          && tick == other.tick && phase == other.phase && originalOrder == other.originalOrder;
    }
  };

  struct Limits {
    size_t jobs = 32;
    size_t jobsPerWorld = 16;
    size_t bytes = 16 * 1024 * 1024;
  };

  // Reserve the maximum retained input and output bytes before submitting. Work
  // owns its immutable input and checks cancelled between bounded units of work.
  using Work = std::function<std::any(std::atomic<bool> const& cancelled)>;

  struct Request {
    Key key;
    Kind kind;
    Priority priority;
    size_t reservedBytes;
    Work work;
  };

  struct Completion {
    Key key;
    Status status;
    std::any result;
    std::exception_ptr error;
  };

  struct Usage {
    size_t jobs = 0;
    size_t reservedBytes = 0;
    size_t activeWorkers = 0;
    size_t peakJobs = 0;
    size_t peakReservedBytes = 0;
    size_t peakActiveWorkers = 0;
  };

  explicit PerformanceScheduler(unsigned workers);
  PerformanceScheduler(unsigned workers, Limits limits);
  ~PerformanceScheduler();

  unsigned workerCount() const;
  void setWorkerCount(unsigned workers);
  Usage usage() const;
  Submission submit(Request request);

  // Each kind is collected in submission order regardless of execution order.
  // Consumers still validate generations before applying the results.
  std::vector<Completion> pollCompleted(Kind kind);
  Maybe<Completion> takeCompleted(Kind kind, Key const& key);
  void discard(Kind kind, Key const& key);
  void cancelWorld(uint64_t worldEpoch);
  void stopAccepting();
  void drain();

  // Serial mode never does work in submit. The owner drives it explicitly.
  size_t runSerial(size_t maxJobs);

  // Existing synchronous column traversal may borrow idle workers. On false
  // the caller keeps its serial path. The caller's input remains live until
  // every admitted lane has finished, even when a callback throws.
  bool tryRunBatch(size_t count, size_t bytesPerLane, std::function<void(size_t)> const& work);

private:
  enum class State { Queued, Running, Finished };

  struct Entry {
    explicit Entry(Request newRequest, uint64_t queuedAt);

    Request request;
    uint64_t queuedAt;
    State state = State::Queued;
    std::atomic<bool> cancelled = false;
    bool discarded = false;
    Completion completion;
  };

  std::shared_ptr<Entry> nextLocked() const;
  void dispatchLocked();
  void execute(std::shared_ptr<Entry> const& entry);
  void cancelLocked(Entry& entry);
  void releaseLocked(Entry const& entry);

  std::atomic<unsigned> m_workers;
  Limits const m_limits;
  mutable std::mutex m_mutex;
  std::mutex m_resizeMutex;
  std::condition_variable m_idle;
  std::list<std::shared_ptr<Entry>> m_entries;
  Usage m_usage;
  uint64_t m_dispatches = 0;
  bool m_accepting = true;
  bool m_resizing = false;
  std::unique_ptr<WorkerPool> m_pool;
};

}
