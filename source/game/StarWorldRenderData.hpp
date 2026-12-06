#pragma once

#include "StarImage.hpp"
#include "StarWorldTiles.hpp"
#include "StarEntityRenderingTypes.hpp"
#include "StarSkyRenderData.hpp"
#include "StarParallax.hpp"
#include "StarParticle.hpp"
#include "StarWeatherTypes.hpp"
#include "StarEntity.hpp"
#include "StarThread.hpp"
#include "StarCellularLighting.hpp"

namespace Star {

struct LocalEntityRenderPose {
  uint64_t generation;
  Vec2F position;
  Vec2F offsetToPrevious;
};

struct EntityDrawables {
  EntityId entityId = NullEntityId;
  Maybe<LocalEntityRenderPose> localPose;
  EntityHighlightEffect highlightEffect;
  Map<EntityRenderLayer, List<Drawable>> layers;
};

struct EntityOverheadBar {
  EntityId entityId;
  OverheadBar bar;
};

struct WorldLightRenderData {
  Vec2I minPosition;
  Lightmap map;
  uint64_t generation = 0;
};

struct WorldRenderData {
  void clear();

  uint64_t worldEpoch = 0;
  uint64_t lightingGeneration = 0;
  WorldGeometry geometry;

  Vec2I tileMinPosition;
  RenderTileArray tiles;

  List<EntityDrawables> entityDrawables;
  List<Particle> particles;

  List<EntityOverheadBar> overheadBars;
  List<Drawable> nametags;

  List<Drawable> backgroundOverlays;
  List<Drawable> foregroundOverlays;

  List<ParallaxLayer> parallaxLayers;

  SkyRenderData skyRenderData;

  bool isFullbright = false;
  float dimLevel = 0.0f;
  Vec3B dimColor;
};

inline void WorldRenderData::clear() {
  tiles.resize({0, 0}); // keep reserved

  entityDrawables.clear();
  particles.clear();
  overheadBars.clear();
  nametags.clear();
  backgroundOverlays.clear();
  foregroundOverlays.clear();
  parallaxLayers.clear();
}

}
