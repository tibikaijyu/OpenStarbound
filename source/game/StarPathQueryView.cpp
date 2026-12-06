#include "StarPathQueryView.hpp"
#include "StarGameTypes.hpp"
#include "StarWorld.hpp"
#include "StarWorldImpl.hpp"

namespace Star {

PathQueryView::PathQueryView(WorldGeometry geometry, RectI bounds)
  : m_geometry(std::move(geometry)), m_bounds(bounds), m_retainedBytes(sizeof(PathQueryView)) {}

shared_ptr<PathQueryView const> PathQueryView::capture(World const& world, RectI bounds) {
  auto const& geometry = world.geometry();
  constexpr int MaxDimension = 48;
  if (!geometry.width() || !geometry.height() || bounds.isEmpty() || bounds.width() > MaxDimension || bounds.height() > MaxDimension
      || bounds.xMin() < 0 || bounds.yMin() < 0 || bounds.xMax() > static_cast<int>(geometry.width())
      || bounds.yMax() > static_cast<int>(geometry.height()))
    return {};

  PathQueryView view(geometry, bounds);
  view.m_tiles.reserve(bounds.volume());
  view.m_retainedBytes += view.m_tiles.capacity() * sizeof(Tile);
  for (int x = bounds.xMin(); x < bounds.xMax(); ++x) {
    for (int y = bounds.yMin(); y < bounds.yMax(); ++y) {
      Vec2I pos{x, y};
      Tile tile{world.tileCollisionKind(pos), world.liquidLevel(pos), world.gravity(Vec2F(pos)), {}};
      bool oversized = false;
      world.forEachCollisionBlock(RectI::withSize(pos, {1, 1}), [&](CollisionBlock const& block) {
        if (tile.blocks.size() == 8 || block.poly.vertexes().size() > 16) {
          oversized = true;
          return;
        }
        tile.blocks.append(block);
      });
      if (oversized)
        return {};
      view.m_retainedBytes += tile.blocks.capacity() * sizeof(CollisionBlock);
      for (auto const& block : tile.blocks)
        view.m_retainedBytes += block.poly.vertexes().capacity() * sizeof(Vec2F);
      view.m_tiles.append(std::move(tile));
    }
  }
  return make_shared<PathQueryView>(std::move(view));
}

WorldGeometry const& PathQueryView::geometry() const {
  return m_geometry;
}

bool PathQueryView::rectTileCollision(RectI const& bounds, CollisionSet const& collisions) const {
  return !visitTiles(bounds, [&](Vec2I, Tile const& tile) { return !isColliding(tile.collision, collisions); });
}

void PathQueryView::forEachCollisionBlock(RectI const& bounds, function<void(CollisionBlock const&)> const& visit) const {
  visitTiles(bounds, [&](Vec2I, Tile const& tile) {
    for (auto const& block : tile.blocks)
      visit(block);
    return true;
  });
}

LiquidLevel PathQueryView::liquidLevel(RectF const& bounds) const {
  return WorldImpl::liquidLevelFromTiles(bounds, [&](RectI const& sampleRect, auto const& sample) {
    visitTiles(sampleRect, [&](Vec2I pos, Tile const& tile) {
      sample(pos, tile.liquid);
      return true;
    });
  });
}

float PathQueryView::gravity(Vec2F const& position) const {
  auto pos = Vec2I::round(position);
  checkCoverage(RectI::withSize(pos, {1, 1}));
  return tile(pos).gravity;
}

bool PathQueryView::matches(World const& world) const {
  if (world.geometry().size() != m_geometry.size())
    return false;

  auto current = capture(world, m_bounds);
  if (!current)
    return false;

  for (size_t i = 0; i < m_tiles.size(); ++i) {
    auto const& a = m_tiles[i];
    auto const& b = current->m_tiles[i];
    if (a.collision != b.collision || a.liquid.liquid != b.liquid.liquid || a.liquid.level != b.liquid.level
        || a.gravity != b.gravity || a.blocks.size() != b.blocks.size())
      return false;
    for (size_t j = 0; j < a.blocks.size(); ++j) {
      auto const& original = a.blocks[j];
      auto const& updated = b.blocks[j];
      if (original.kind != updated.kind || original.space != updated.space
          || !(original.poly == updated.poly) || original.polyBounds != updated.polyBounds)
        return false;
    }
  }
  return true;
}

size_t PathQueryView::retainedBytes() const {
  return m_retainedBytes;
}

PathQueryView::Tile const& PathQueryView::tile(Vec2I position) const {
  auto offset = position - m_bounds.min();
  return m_tiles[size_t(offset.x()) * m_bounds.height() + offset.y()];
}

void PathQueryView::checkCoverage(RectI const& bounds) const {
  if (bounds.xMin() < m_bounds.xMin() || bounds.yMin() < m_bounds.yMin()
      || bounds.xMax() > m_bounds.xMax() || bounds.yMax() > m_bounds.yMax())
    throw PathQueryExtentException("Path query left the captured world region");
}

template <typename Visit>
bool PathQueryView::visitTiles(RectI const& bounds, Visit const& visit) const {
  if (bounds.isEmpty())
    return true;
  checkCoverage(bounds);

  // Match TileSectorArray's sector/column traversal, including addition order
  // for fractional liquid samples and the first matching slope block.
  auto nextBoundary = [](int coordinate) { return (coordinate / int(WorldSectorSize) + 1) * int(WorldSectorSize); };
  for (int x = bounds.xMin(); x < bounds.xMax(); x = nextBoundary(x)) {
    for (int y = bounds.yMin(); y < bounds.yMax(); y = nextBoundary(y)) {
      for (int i = x; i < min(bounds.xMax(), nextBoundary(x)); ++i) {
        for (int j = y; j < min(bounds.yMax(), nextBoundary(y)); ++j) {
          Vec2I pos{i, j};
          if (!visit(pos, tile(pos)))
            return false;
        }
      }
    }
  }
  return true;
}

}
