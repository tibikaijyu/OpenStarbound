#include "StarWorldLightingTiles.hpp"
#include "StarPerformanceTelemetry.hpp"

namespace Star {

WorldLightingTiles::Tile::Tile(ClientTile const& tile)
  : foreground(tile.foreground),
    foregroundMod(tile.foregroundMod),
    background(tile.background),
    backgroundMod(tile.backgroundMod),
    liquid(tile.liquid),
    foregroundTransparent(tile.foregroundLightTransparent),
    backgroundTransparent(tile.backgroundLightTransparent) {}

bool WorldLightingTiles::Tile::operator==(Tile const& other) const {
  return foreground == other.foreground && foregroundMod == other.foregroundMod
      && background == other.background && backgroundMod == other.backgroundMod
      && liquid.liquid == other.liquid.liquid && liquid.level == other.liquid.level
      && foregroundTransparent == other.foregroundTransparent && backgroundTransparent == other.backgroundTransparent;
}

shared_ptr<WorldLightingTiles::Snapshot const> WorldLightingTiles::capture(ClientTileSectorArray& tiles, RectI const& region) {
  if (m_current && m_current->region == region)
    return m_current;

  PerformanceTelemetry::Scope copy("cpu.lighting.snapshot_copy");
  auto snapshot = make_shared<Snapshot>();
  snapshot->region = region;
  snapshot->tiles.reserve(region.volume());
  tiles.tileEvalColumns(region, [&](Vec2I const& pos, ClientTile const* column, size_t size) {
    snapshot->columns.append({pos, snapshot->tiles.size(), size});
    for (size_t y = 0; y < size; ++y)
      snapshot->tiles.emplaceAppend(column[y]);
  });
  m_current = std::move(snapshot);
  return m_current;
}

void WorldLightingTiles::invalidateAt(Vec2I const& position, unsigned worldWidth) {
  if (!m_current)
    return;
  auto const& region = m_current->region;
  if (position[1] >= region.yMin() && position[1] < region.yMax()
      && pmod<int64_t>(int64_t(position[0]) - region.xMin(), worldWidth) < region.width())
    invalidate();
}

void WorldLightingTiles::invalidate() {
  m_current.reset();
}

}
