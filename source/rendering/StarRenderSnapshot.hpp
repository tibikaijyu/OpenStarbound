#pragma once

#include "StarWorldRenderData.hpp"
#include "StarMap.hpp"

namespace Star {

struct RenderView {
  Maybe<Vec2F> cameraCenter;
  EntityId localEntity = NullEntityId;
  Vec2F localOffset;
  float fraction = 1.0f;
};

// The simulation and renderer have the same owner. Scene data is filled on
// that thread before publication, then read until the next update. Only the
// poses need two generations; tile and drawable data describe the latest tick.
class RenderSnapshot {
public:
  struct Pose {
    uint64_t worldEpoch;
    uint64_t tick;
    EntityId localEntity;
    Vec2F playerPosition;
    Vec2F cameraCenter;
    bool discontinuity;
    uint64_t playerGeneration = 0;
  };

  void publish(Pose pose) {
    std::swap(m_previousLocal, m_currentLocal);
    m_currentLocal.clear();
    bool consecutive = m_current && m_current->worldEpoch == pose.worldEpoch && m_current->tick + 1 == pose.tick;
    for (auto& drawables : world.entityDrawables) {
      if (!drawables.localPose)
        continue;

      auto& local = *drawables.localPose;
      local.offsetToPrevious = {};
      if (consecutive) {
        auto previous = m_previousLocal.find(drawables.entityId);
        if (previous != m_previousLocal.end() && previous->second.generation == local.generation) {
          auto delta = world.geometry.diff(previous->second.position, local.position);
          if (delta.magnitudeSquared() <= MaxContinuousDistanceSquared)
            local.offsetToPrevious = delta;
        }
      }
      m_currentLocal.set(drawables.entityId, LocalPosition{local.generation, local.position});
    }
    m_previous = m_current;
    m_current = pose;
  }

  void invalidate() {
    m_previous.reset();
    m_current.reset();
    m_currentLocal.clear();
    m_previousLocal.clear();
  }

  bool valid() const { return static_cast<bool>(m_current); }

  RenderView view(float fraction) const {
    if (!m_previous || !m_current)
      return {};

    auto const& previous = *m_previous;
    auto const& current = *m_current;
    if (previous.worldEpoch != current.worldEpoch || previous.tick + 1 != current.tick
        || previous.localEntity != current.localEntity || current.localEntity == NullEntityId
        || previous.playerGeneration != current.playerGeneration
        || previous.discontinuity || current.discontinuity)
      return {};

    auto playerDelta = world.geometry.diff(previous.playerPosition, current.playerPosition);
    auto cameraDelta = world.geometry.diff(previous.cameraCenter, current.cameraCenter);
    if (playerDelta.magnitudeSquared() > MaxContinuousDistanceSquared
        || cameraDelta.magnitudeSquared() > MaxContinuousDistanceSquared)
      return {};

    fraction = clamp(fraction, 0.0f, 1.0f);
    return {current.cameraCenter + cameraDelta * (1.0f - fraction), current.localEntity,
        playerDelta * (1.0f - fraction), fraction};
  }

  WorldRenderData world;

private:
  static constexpr float MaxContinuousDistanceSquared = 8.0f * 8.0f;

  struct LocalPosition {
    uint64_t generation;
    Vec2F position;
  };

  HashMap<EntityId, LocalPosition> m_previousLocal;
  HashMap<EntityId, LocalPosition> m_currentLocal;
  Maybe<Pose> m_previous;
  Maybe<Pose> m_current;
};

}
