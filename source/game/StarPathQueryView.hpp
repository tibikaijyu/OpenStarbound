#pragma once

#include "StarCollisionBlock.hpp"
#include "StarLiquidTypes.hpp"
#include "StarWorldGeometry.hpp"

namespace Star {

class World;
STAR_EXCEPTION(PathQueryExtentException, StarException);

// Captured on the world owner. The search has no access to the live world,
// even if collision tiles or world configuration change during execution.
class PathQueryView {
public:
  static shared_ptr<PathQueryView const> capture(World const& world, RectI bounds);

  WorldGeometry const& geometry() const;
  bool rectTileCollision(RectI const& bounds, CollisionSet const& collisions) const;
  void forEachCollisionBlock(RectI const& bounds, function<void(CollisionBlock const&)> const& visit) const;
  LiquidLevel liquidLevel(RectF const& bounds) const;
  float gravity(Vec2F const& position) const;
  bool matches(World const& world) const;
  size_t retainedBytes() const;

private:
  struct Tile {
    CollisionKind collision;
    LiquidLevel liquid;
    float gravity;
    List<CollisionBlock> blocks;
  };

  PathQueryView(WorldGeometry geometry, RectI bounds);
  Tile const& tile(Vec2I position) const;
  void checkCoverage(RectI const& bounds) const;

  template <typename Visit>
  bool visitTiles(RectI const& bounds, Visit const& visit) const;

  WorldGeometry m_geometry;
  RectI m_bounds;
  List<Tile> m_tiles;
  size_t m_retainedBytes;
};

}
