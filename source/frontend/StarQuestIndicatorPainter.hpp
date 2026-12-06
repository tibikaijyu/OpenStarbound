#pragma once

#include "StarWorldCamera.hpp"
#include "StarWorldClient.hpp"

namespace Star {

STAR_CLASS(UniverseClient);
STAR_CLASS(QuestIndicatorPainter);
STAR_CLASS(WorldPainter);

class QuestIndicatorPainter {
public:
  QuestIndicatorPainter(UniverseClientPtr const& client);

  void update(float dt, WorldClientPtr const& world, WorldCamera const& camera);
  void render(WorldPainter& painter);
  void clear();

private:
  struct Indicator {
    Drawable render(float pixelRatio) const;

    EntityId entityId;
    Vec2F worldPosition;
    String indicatorName;
    AnimationPtr animation;
  };

  UniverseClientPtr m_client;
  Map<EntityId, Indicator> m_indicators;
};

}
