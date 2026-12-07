#include "StarPerformanceScheduler.hpp"
#include "StarPerformanceTelemetry.hpp"

#include <algorithm>
#include <limits>
#include <stdexcept>

namespace Star {

namespace {
  thread_local bool ExecutingPerformanceWork = false;
}

PerformanceScheduler::Entry::Entry(Request newRequest, uint64_t queuedAt)
  : request(std::move(newRequest)), queuedAt(queuedAt), completion{request.key, Status::Cancelled, {}, {}} {}

PerformanceScheduler::PerformanceScheduler(unsigned workers)
  : PerformanceScheduler(workers, Limits{}) {}

PerformanceScheduler::PerformanceScheduler(unsigned workers, Limits limits)
  : m_workers(workers), m_limits(limits), m_pool(make_unique<WorkerPool>("Performance CPU", workers)) {}

PerformanceScheduler::~PerformanceScheduler() {
  {
    std::lock_guard lock(m_mutex);
    m_accepting = false;
    for (auto& entry : m_entries)
      cancelLocked(*entry);
  }
  drain();
  m_pool->stop();
}

unsigned PerformanceScheduler::workerCount() const {
  return m_workers.load(std::memory_order_relaxed);
}

void PerformanceScheduler::setWorkerCount(unsigned workers) {
  if (ExecutingPerformanceWork)
    throw std::logic_error("Performance jobs cannot resize their scheduler");

  std::lock_guard resizeLock(m_resizeMutex);
  if (workers == workerCount())
    return;

  auto replacement = make_unique<WorkerPool>("Performance CPU");
  replacement->start(workers);
  {
    std::unique_lock lock(m_mutex);
    // Let admitted parallel work finish without accepting more work on the old pool.
    m_resizing = true;
    m_idle.wait(lock, [&] { return m_usage.activeWorkers == 0; });
    m_pool.swap(replacement);
    m_workers.store(workers, std::memory_order_relaxed);
    m_resizing = false;
    dispatchLocked();
  }
}

PerformanceScheduler::Usage PerformanceScheduler::usage() const {
  std::lock_guard lock(m_mutex);
  return m_usage;
}

PerformanceScheduler::Submission PerformanceScheduler::submit(Request request) {
  if (!request.work || request.reservedBytes == 0)
    return Submission::Invalid;

  std::unique_lock lock(m_mutex, std::try_to_lock);
  if (!lock.owns_lock())
    return Submission::Contended;
  if (!m_accepting)
    return Submission::Closed;
  if (m_resizing)
    return Submission::Contended;
  if (m_usage.jobs >= m_limits.jobs || request.reservedBytes > m_limits.bytes - m_usage.reservedBytes)
    return Submission::Full;

  auto worldJobs = std::count_if(m_entries.begin(), m_entries.end(), [&](auto const& entry) {
    return entry->request.key.worldEpoch == request.key.worldEpoch;
  });
  if (static_cast<size_t>(worldJobs) >= m_limits.jobsPerWorld)
    return Submission::Full;

  m_entries.push_back(std::make_shared<Entry>(std::move(request), m_dispatches));
  ++m_usage.jobs;
  m_usage.reservedBytes += m_entries.back()->request.reservedBytes;
  m_usage.peakJobs = std::max(m_usage.peakJobs, m_usage.jobs);
  m_usage.peakReservedBytes = std::max(m_usage.peakReservedBytes, m_usage.reservedBytes);
  dispatchLocked();
  return Submission::Accepted;
}

std::vector<PerformanceScheduler::Completion> PerformanceScheduler::pollCompleted(Kind kind) {
  std::vector<Completion> results;
  std::lock_guard lock(m_mutex);
  for (auto it = m_entries.begin(); it != m_entries.end();) {
    auto& entry = **it;
    if (entry.request.kind != kind) {
      ++it;
      continue;
    }
    if (entry.state != State::Finished)
      break;

    results.push_back(std::move(entry.completion));
    releaseLocked(entry);
    it = m_entries.erase(it);
  }
  return results;
}

Maybe<PerformanceScheduler::Completion> PerformanceScheduler::takeCompleted(Kind kind, Key const& key) {
  std::lock_guard lock(m_mutex);
  auto it = std::find_if(m_entries.begin(), m_entries.end(), [&](auto const& entry) {
    return entry->request.kind == kind && entry->request.key == key;
  });
  if (it == m_entries.end() || (*it)->state != State::Finished)
    return {};

  auto result = std::move((*it)->completion);
  releaseLocked(**it);
  m_entries.erase(it);
  return result;
}

void PerformanceScheduler::discard(Kind kind, Key const& key) {
  std::lock_guard lock(m_mutex);
  auto it = std::find_if(m_entries.begin(), m_entries.end(), [&](auto const& entry) {
    return entry->request.kind == kind && entry->request.key == key;
  });
  if (it == m_entries.end())
    return;

  auto& entry = **it;
  if (entry.state == State::Running) {
    entry.cancelled = true;
    entry.discarded = true;
  } else {
    releaseLocked(entry);
    m_entries.erase(it);
  }
}

void PerformanceScheduler::cancelWorld(uint64_t worldEpoch) {
  std::lock_guard lock(m_mutex);
  for (auto& entry : m_entries) {
    if (entry->request.key.worldEpoch == worldEpoch)
      cancelLocked(*entry);
  }
}

void PerformanceScheduler::stopAccepting() {
  std::lock_guard lock(m_mutex);
  m_accepting = false;
}

void PerformanceScheduler::drain() {
  if (ExecutingPerformanceWork)
    throw std::logic_error("Performance jobs cannot drain their scheduler");

  for (;;) {
    if (!workerCount())
      runSerial(std::numeric_limits<size_t>::max());

    std::unique_lock lock(m_mutex);
    m_idle.wait(lock, [&] { return m_usage.activeWorkers == 0; });
    if (!nextLocked())
      return;
  }
}

size_t PerformanceScheduler::runSerial(size_t maxJobs) {
  if (workerCount() || ExecutingPerformanceWork)
    return 0;

  size_t completed = 0;
  while (completed < maxJobs) {
    std::shared_ptr<Entry> entry;
    {
      std::lock_guard lock(m_mutex);
      if (m_resizing || workerCount() || m_usage.activeWorkers || !(entry = nextLocked()))
        break;
      entry->state = State::Running;
      ++m_usage.activeWorkers;
      ++m_dispatches;
    }
    execute(entry);
    ++completed;
  }
  return completed;
}

bool PerformanceScheduler::tryRunBatch(size_t count, size_t bytesPerLane, std::function<void(size_t)> const& work) {
  if (!workerCount() || count < 2 || !bytesPerLane || !work || ExecutingPerformanceWork)
    return false;

  size_t lanes;
  std::vector<WorkerPoolHandle> handles;
  std::exception_ptr error;
  auto traceStart = PerformanceTelemetry::enabled() ? PerformanceTelemetry::now() : 0;
  {
    std::unique_lock lock(m_mutex, std::try_to_lock);
    if (!lock.owns_lock() || !m_accepting || m_resizing || m_usage.activeWorkers || nextLocked())
      return false;

    lanes = std::min<size_t>(workerCount(), count);
    if (!lanes || lanes > m_limits.jobs - m_usage.jobs
        || bytesPerLane > (m_limits.bytes - m_usage.reservedBytes) / lanes)
      return false;

    handles.reserve(lanes);
    m_usage.jobs += lanes;
    m_usage.reservedBytes += lanes * bytesPerLane;
    m_usage.activeWorkers += lanes;
    m_usage.peakJobs = std::max(m_usage.peakJobs, m_usage.jobs);
    m_usage.peakReservedBytes = std::max(m_usage.peakReservedBytes, m_usage.reservedBytes);
    m_usage.peakActiveWorkers = std::max(m_usage.peakActiveWorkers, m_usage.activeWorkers);

    try {
      for (size_t lane = 0; lane < lanes; ++lane) {
        handles.push_back(m_pool->addWork([&, lane] {
          ExecutingPerformanceWork = true;
          try {
            for (size_t i = lane; i < count; i += lanes)
              work(i);
          } catch (...) {
            ExecutingPerformanceWork = false;
            throw;
          }
          ExecutingPerformanceWork = false;
        }));
      }
    } catch (...) {
      error = std::current_exception();
    }
  }

  for (auto const& handle : handles) {
    try {
      handle.finish();
    } catch (...) {
      if (!error)
        error = std::current_exception();
    }
  }
  {
    std::lock_guard lock(m_mutex);
    m_usage.jobs -= lanes;
    m_usage.reservedBytes -= lanes * bytesPerLane;
    m_usage.activeWorkers -= lanes;
    dispatchLocked();
    if (m_usage.activeWorkers == 0)
      m_idle.notify_all();
  }
  if (error)
    std::rethrow_exception(error);
  if (traceStart)
    PerformanceTelemetry::recordSpan("cpu.jobs.sector_batch", traceStart, PerformanceTelemetry::now());
  return true;
}

std::shared_ptr<PerformanceScheduler::Entry> PerformanceScheduler::nextLocked() const {
  std::shared_ptr<Entry> next;
  int score = -1;
  for (auto const& entry : m_entries) {
    if (entry->state != State::Queued)
      continue;

    // Every eight dispatches adds one level, up to Critical. Ties are FIFO.
    uint64_t age = (m_dispatches - entry->queuedAt) / 8;
    auto priority = static_cast<int>(entry->request.priority);
    auto ceiling = static_cast<int>(Priority::Critical);
    int aged = priority + static_cast<int>(std::min<uint64_t>(age, ceiling - priority));
    if (aged > score) {
      score = aged;
      next = entry;
    }
  }
  return next;
}

void PerformanceScheduler::dispatchLocked() {
  while (m_usage.activeWorkers < workerCount()) {
    auto entry = nextLocked();
    if (!entry)
      break;

    entry->state = State::Running;
    try {
      m_pool->addWork([this, entry] { execute(entry); });
      ++m_usage.activeWorkers;
      m_usage.peakActiveWorkers = std::max(m_usage.peakActiveWorkers, m_usage.activeWorkers);
      ++m_dispatches;
    } catch (...) {
      entry->completion.status = Status::Failed;
      entry->completion.error = std::current_exception();
      entry->state = State::Finished;
      entry->request.work = {};
    }
  }
}

void PerformanceScheduler::execute(std::shared_ptr<Entry> const& entry) {
  Completion completed{entry->request.key, Status::Cancelled, {}, {}};
  ExecutingPerformanceWork = true;
  try {
    if (!entry->cancelled) {
      completed.result = entry->request.work(entry->cancelled);
      completed.status = Status::Complete;
    }
  } catch (...) {
    completed.error = std::current_exception();
    completed.status = Status::Failed;
  }
  entry->request.work = {};
  ExecutingPerformanceWork = false;

  std::lock_guard lock(m_mutex);
  if (entry->cancelled)
    completed = Completion{completed.key, Status::Cancelled, {}, {}};
  entry->completion = std::move(completed);
  entry->state = State::Finished;
  --m_usage.activeWorkers;
  if (entry->discarded) {
    releaseLocked(*entry);
    m_entries.remove(entry);
  }
  dispatchLocked();
  if (m_usage.activeWorkers == 0)
    m_idle.notify_all();
}

void PerformanceScheduler::cancelLocked(Entry& entry) {
  entry.cancelled = true;
  if (entry.state == State::Running)
    return;

  entry.request.work = {};
  entry.completion = Completion{entry.request.key, Status::Cancelled, {}, {}};
  entry.state = State::Finished;
}

void PerformanceScheduler::releaseLocked(Entry const& entry) {
  m_usage.reservedBytes -= entry.request.reservedBytes;
  --m_usage.jobs;
}

}
