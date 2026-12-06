#include "StarPathQueryRequest.hpp"
#include "StarPathQueryView.hpp"
#include "StarPerformanceTelemetry.hpp"

namespace Star {

namespace {
  std::atomic<uint32_t> NextPathQueryOrder{0};
  constexpr unsigned MaxNodes = 128;
  constexpr uint64_t MaxResultAge = 120;
}

PathQueryRequest::PathQueryRequest(shared_ptr<PerformanceScheduler> scheduler, PerformanceScheduler::Key key,
    shared_ptr<PathQueryView const> view, Vec2F start)
  : m_scheduler(std::move(scheduler)), m_key(key), m_view(std::move(view)), m_start(start) {}

shared_ptr<PathQueryRequest> PathQueryRequest::prepare(shared_ptr<PerformanceScheduler> scheduler, World const& world,
    Vec2F start, Vec2F end, ActorMovementParameters movement, PlatformerAStar::Parameters search, RectI bounds) {
  if (!scheduler || !search.maxNodesToSearch || *search.maxNodesToSearch == 0 || *search.maxNodesToSearch > MaxNodes
      || (movement.standingPoly && movement.standingPoly->vertexes().size() > 16)
      || (movement.crouchingPoly && movement.crouchingPoly->vertexes().size() > 16)
      || !RectF(bounds).contains(start) || !RectF(bounds).contains(end))
    return {};

  auto view = PathQueryView::capture(world, bounds);
  if (!view)
    return {};

  PerformanceScheduler::Key key{world.pathQueryIdentity(), world.pathQueryGeneration(), world.currentStep(), 0,
      NextPathQueryOrder.fetch_add(1, std::memory_order_relaxed)};
  // Reserve search scratch along with the retained tile and polygon data.
  auto bytes = view->retainedBytes() + *search.maxNodesToSearch * 8192;
  auto ticket = shared_ptr<PathQueryRequest>(new PathQueryRequest(scheduler, key, view, start));
  PerformanceScheduler::Request request{key, PerformanceScheduler::Kind::PathQuery, PerformanceScheduler::Priority::Visible, bytes,
      [view = std::move(view), start, end, movement = std::move(movement), search = std::move(search)]
      (std::atomic<bool> const& cancelled) -> std::any {
        PerformanceTelemetry::Scope trace("cpu.path.snapshot_search");
        PlatformerAStar::PathFinder path(view, start, end, movement, search);
        while (!cancelled && !path.explore(16)) {}
        return path.result();
      }};
  if (scheduler->submit(std::move(request)) != PerformanceScheduler::Submission::Accepted)
    return {};
  return ticket;
}

PathQueryRequest::~PathQueryRequest() {
  if (m_pending)
    m_scheduler->discard(PerformanceScheduler::Kind::PathQuery, m_key);
}

PathQueryRequest::Result PathQueryRequest::poll(World const& world, Vec2F currentStart) {
  if (!m_pending)
    return {Status::Consumed, {}};

  auto now = world.currentStep();
  if (world.pathQueryIdentity() != m_key.worldEpoch || world.pathQueryGeneration() != m_key.sourceGeneration
      || now < m_key.tick || now - m_key.tick > MaxResultAge || world.geometry().diff(currentStart, m_start) != Vec2F{}) {
    m_scheduler->discard(PerformanceScheduler::Kind::PathQuery, m_key);
    m_view.reset();
    m_pending = false;
    return {Status::Stale, {}};
  }

  if (!m_scheduler->workerCount())
    m_scheduler->runSerial(1);
  auto completed = m_scheduler->takeCompleted(PerformanceScheduler::Kind::PathQuery, m_key);
  if (!completed)
    return {Status::Pending, {}};

  auto view = std::move(m_view);
  m_pending = false;
  if (completed->status != PerformanceScheduler::Status::Complete)
    return {Status::Retry, {}};
  if (!view->matches(world))
    return {Status::Stale, {}};

  auto path = std::any_cast<Maybe<Path>>(std::move(completed->result));
  return {path ? Status::Complete : Status::NoPath, std::move(path)};
}

}
