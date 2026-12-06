#pragma once

#include "StarWorldTiles.hpp"

namespace Star {

// Only the world owner accesses the cache. Lighting requests hold immutable
// snapshots and may finish after a newer snapshot has replaced the cache.
class WorldLightingTiles {
public:
  struct Tile {
    explicit Tile(ClientTile const& tile);
    bool operator==(Tile const& other) const;

    MaterialId foreground;
    ModId foregroundMod;
    MaterialId background;
    ModId backgroundMod;
    LiquidLevel liquid;
    bool foregroundTransparent;
    bool backgroundTransparent;
  };

  struct Column {
    Vec2I position;
    size_t firstTile;
    size_t size;
  };

  struct Snapshot {
    RectI region;
    List<Column> columns;
    List<Tile> tiles;
  };

  shared_ptr<Snapshot const> capture(ClientTileSectorArray& tiles, RectI const& region);
  void invalidateAt(Vec2I const& position, unsigned worldWidth);
  void invalidate();

private:
  shared_ptr<Snapshot const> m_current;
};

}
