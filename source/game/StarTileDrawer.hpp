#pragma once

#include "StarTtlCache.hpp"
#include "StarWorldRenderData.hpp"
#include "StarMaterialRenderProfile.hpp"
#include "StarDrawable.hpp"

#include <limits>

namespace Star {

STAR_CLASS(Assets);
STAR_CLASS(MaterialDatabase);
STAR_CLASS(TileDrawer);

class TileDrawer {
public:
  typedef uint64_t QuadZLevel;
  typedef HashMap<QuadZLevel, List<Drawable>> Drawables;

  typedef size_t MaterialRenderPieceIndex;
  typedef List<pair<MaterialRenderPieceConstPtr, Vec2F>> MaterialPieceResultList;

  enum class TerrainLayer { Background, Midground, Foreground };
  enum class TileHashData { Terrain, Liquid };

  static RenderTile DefaultRenderTile;

  static TileDrawer* singletonPtr();
  static TileDrawer& singleton();

  TileDrawer();
  ~TileDrawer();

  bool produceTerrainDrawables(Drawables& drawables, TerrainLayer terrainLayer, Vec2I const& pos,
    WorldRenderData const& renderData, float scale = 1.0f, Vec2I variantOffset = {}, Maybe<TerrainLayer> variantLayer = {});

  WorldRenderData& renderData();
  MutexLocker lockRenderData();

  template <typename Function>
  static void forEachRenderTile(WorldRenderData const& renderData, RectI const& worldCoordRange, Function&& function);

  static uint64_t hashTileRegion(WorldRenderData const& renderData, RectI const& worldCoordRange, TileHashData data);
  static Vec2I canonicalChunkIndex(Vec2I index, unsigned chunkSize, unsigned worldWidth);

private:
  friend class TilePainter;

  static TileDrawer* s_singleton;

  static RenderTile const& getRenderTile(WorldRenderData const& renderData, Vec2I const& worldPos);

  template <typename Function>
  static void forEachRenderTileRect(WorldRenderData const& renderData, RectI const& worldCoordRange, Function&& function);

  template <size_t Offset, size_t Length, bool IncludeForeground = false>
  static uint64_t hashTileRegionBytes(WorldRenderData const& renderData, RectI const& worldCoordRange);

  static QuadZLevel materialZLevel(uint32_t zLevel, MaterialId material, MaterialHue hue, MaterialColorVariant colorVariant);
  static QuadZLevel modZLevel(uint32_t zLevel, ModId mod, MaterialHue hue, MaterialColorVariant colorVariant);
  static QuadZLevel damageZLevel();

  static bool determineMatchingPieces(MaterialPieceResultList& resultList, bool* occlude, MaterialDatabaseConstPtr const& materialDb, MaterialRenderMatchList const& matchList,
    WorldRenderData const& renderData, Vec2I const& basePos, TileLayer layer, bool isMod,
    size_t pieceLimit = std::numeric_limits<size_t>::max());

  Vec4B m_backgroundLayerColor;
  Vec4B m_foregroundLayerColor;
  Vec2F m_liquidDrawLevels;

  WorldRenderData m_tempRenderData;
  Mutex m_tempRenderDataMutex;
};

template <typename Function>
void TileDrawer::forEachRenderTile(WorldRenderData const& renderData, RectI const& worldCoordRange, Function&& function) {
  forEachRenderTileRect(renderData, worldCoordRange, [&](RectI const& indexRect, Vec2I const& worldOffset) {
    renderData.tiles.forEach(Array2S(indexRect.min()), Array2S(indexRect.size()), [&](Array2S const& index, RenderTile const& tile) {
      return function(Vec2I(index) + worldOffset, tile);
    });
  });
}

template <typename Function>
void TileDrawer::forEachRenderTileRect(WorldRenderData const& renderData, RectI const& worldCoordRange, Function&& function) {
  auto size = Vec2I(renderData.tiles.size());
  if (worldCoordRange.isEmpty() || size.x() == 0 || size.y() == 0)
    return;

  int const wrapWidth = renderData.geometry.width();
  if (wrapWidth > 0)
    size.setX(min(size.x(), wrapWidth));
  RectI const stored = RectI::withSize({}, size);
  auto const origin = renderData.tileMinPosition;

  int worldX = worldCoordRange.xMin();
  int arrayX = renderData.geometry.pdiff(worldX, origin.x());
  while (worldX < worldCoordRange.xMax()) {
    int width = worldCoordRange.xMax() - worldX;
    if (wrapWidth > 0)
      width = min(width, wrapWidth - arrayX);

    // Preserve the world-to-array mapping even when the requested rectangle is clipped.
    Vec2I const worldOffset{worldX - arrayX, origin.y()};
    RectI indices = RectI::withSize({arrayX, worldCoordRange.yMin() - origin.y()}, {width, worldCoordRange.height()});
    indices.limit(stored);
    if (!indices.isEmpty())
      function(indices, worldOffset);

    worldX += width;
    arrayX = 0;
  }
}

}
