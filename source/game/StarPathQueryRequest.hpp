#pragma once

#include "StarPerformanceScheduler.hpp"
#include "StarPlatformerAStar.hpp"

namespace Star {

class PathQueryView;

class PathQueryRequest {
public:
  using Path = PlatformerAStar::Path;
  enum class Status { Pending, Complete, NoPath, Stale, Retry, Consumed };

  struct Result {
    Status status;
    Maybe<Path> path;
  };

  // The owner supplies a bounded, non-wrapping rectangle. The synchronous
  // platformer path API remains available for other regions or search limits.
  static shared_ptr<PathQueryRequest> prepare(shared_ptr<PerformanceScheduler> scheduler, World const& world,
      Vec2F start, Vec2F end, ActorMovementParameters movement, PlatformerAStar::Parameters search, RectI bounds);

  ~PathQueryRequest();
  PathQueryRequest(PathQueryRequest const&) = delete;
  PathQueryRequest& operator=(PathQueryRequest const&) = delete;

  Result poll(World const& world, Vec2F currentStart);

private:
  PathQueryRequest(shared_ptr<PerformanceScheduler> scheduler, PerformanceScheduler::Key key,
      shared_ptr<PathQueryView const> view, Vec2F start);

  shared_ptr<PerformanceScheduler> m_scheduler;
  PerformanceScheduler::Key m_key;
  shared_ptr<PathQueryView const> m_view;
  Vec2F m_start;
  bool m_pending = true;
};

}
