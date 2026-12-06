#pragma once

#include "StarTtlCache.hpp"
#include "StarListener.hpp"
#include "StarWorldRenderData.hpp"
#include "StarMaterialRenderProfile.hpp"
#include "StarRenderer.hpp"
#include "StarWorldCamera.hpp"
#include "StarTileDrawer.hpp"

#include <atomic>

namespace Star {

STAR_CLASS(Assets);
STAR_CLASS(MaterialDatabase);
STAR_CLASS(TilePainter);
class PerformanceScheduler;

class TilePainter : public TileDrawer {
public:
  // The rendered tiles are split and cached in chunks of RenderChunkSize x
  // RenderChunkSize.  This means that, around the border, there may be as many
  // as RenderChunkSize - 1 tiles rendered outside of the viewing area from
  // chunk alignment.  In addition to this, there is also a region around each
  // tile that is used for neighbor based rendering rules which has a max of
  // MaterialRenderProfileMaxNeighborDistance.  If the given tile data does not
  // extend RenderChunkSize + MaterialRenderProfileMaxNeighborDistance - 1
  // around the viewing area, then border chunks can continuously change hash,
  // and will be recomputed too often.
  static unsigned const RenderChunkSize = 16;
  static unsigned const BorderTileSize = RenderChunkSize + MaterialRenderProfileMaxNeighborDistance - 1;
  static unsigned const LookaheadTileSize = RenderChunkSize + MaterialRenderProfileMaxNeighborDistance + 3;

  TilePainter(RendererPtr renderer);
  ~TilePainter();

  // Adjusts lighting levels for liquids.
  void adjustLighting(WorldRenderData const& renderData, WorldLightRenderData& light) const;

  // Sets up chunk data for every chunk that intersects the rendering region
  // and prepares it for rendering.  Do not call cleanup in between calling
  // setup and each render method.
  void setup(WorldCamera const& camera, WorldRenderData const& renderData, Maybe<uint64_t> snapshotTick);
  void schedule(WorldCamera const& camera, WorldRenderData const& renderData, uint64_t snapshotTick);

  void renderBackground(WorldCamera const& camera);
  void renderMidground(WorldCamera const& camera);
  void renderLiquid(WorldCamera const& camera);
  void renderForeground(WorldCamera const& camera);

  // Cleans up old cached textures and chunks.
  void cleanup();

private:
  typedef uint64_t QuadZLevel;
  typedef uint64_t ChunkHash;

  enum class TerrainLayer { Background, Midground, Foreground };

  struct LiquidInfo {
    TexturePtr texture;
    Vec4B color;
    Vec3F bottomLightMix;
    float textureMovementFactor;
  };

  typedef HashMap<TerrainLayer, HashMap<QuadZLevel, RenderBufferPtr>> TerrainChunk;
  typedef HashMap<LiquidId, RenderBufferPtr> LiquidChunk;

  template <typename Chunk>
  struct ChunkDraw {
    shared_ptr<Chunk const> chunk;
    int offsetX;
  };

  typedef tuple<MaterialId, MaterialRenderPieceIndex, MaterialHue, bool> MaterialPieceTextureKey;
  typedef String AssetTextureKey;
  typedef Variant<MaterialPieceTextureKey, AssetTextureKey> TextureKey;

  struct TextureKeyHash {
    size_t operator()(TextureKey const& key) const;
  };

  struct TerrainQuad {
    TerrainLayer layer;
    QuadZLevel z;
    TextureKey texture;
    MaterialRenderPieceConstPtr piece;
    MaterialRenderProfileConstPtr profile;
    MaterialColorVariant colorVariant;
    Maybe<RectF> uv;
    Vec2F origin;
    Vec4B color;

    bool operator==(TerrainQuad const& other) const {
      return layer == other.layer && z == other.z && texture == other.texture && piece == other.piece
          && profile == other.profile && colorVariant == other.colorVariant && uv == other.uv
          && origin == other.origin && color == other.color;
    }
  };

  struct LiquidQuad {
    LiquidId liquid;
    RectF world;
    RectF uv;

    bool operator==(LiquidQuad const& other) const {
      return liquid == other.liquid && world == other.world && uv == other.uv;
    }
  };

  struct PreparedChunk {
    Vec2I terrainIndex;
    Vec2I liquidIndex;
    ChunkHash terrainHash;
    ChunkHash liquidHash;
    Maybe<List<TerrainQuad>> terrain;
    Maybe<List<LiquidQuad>> liquid;
  };

  struct PendingChunk {
    uint32_t order;
    Maybe<pair<Vec2I, ChunkHash>> terrain;
    Maybe<pair<Vec2I, ChunkHash>> liquid;
  };

  static RectI chunkRange(WorldCamera const& camera);
  static RectI tileRange(Vec2I index);
  static RectI terrainInputRange(Vec2I index);
  static RectI liquidInputRange(Vec2I index);
  static Mat3F tileTransform(WorldCamera const& camera, int offsetX = 0);
  static Maybe<Vec2I> tileInputOffset(WorldRenderData const& data, RectI const& range);
  static shared_ptr<WorldRenderData const> copyTileInput(WorldRenderData const& data, RectI const& range, Vec2I offset);
  void updateJobContext(WorldRenderData const& data);
  void collectPreparedChunks(WorldRenderData const& data);
  bool scheduleChunk(WorldRenderData const& data, Vec2I index, uint64_t tick);
  void loadLiquidTextures();
  void verifyWrappedChunk(WorldRenderData const& data, Vec2I physical, Vec2I terrain, Vec2I liquid);

  void renderTerrainChunks(WorldCamera const& camera, TerrainLayer terrainLayer);

  // chunkIndex * RenderChunkSize is the lower-left tile of the chunk.
  shared_ptr<TerrainChunk const> getTerrainChunk(WorldRenderData const& renderData, Vec2I chunkIndex);
  shared_ptr<LiquidChunk const> getLiquidChunk(WorldRenderData const& renderData, Vec2I chunkIndex);

  static List<TerrainQuad> prepareTerrain(RectI const& range, WorldRenderData const& renderData,
      MaterialDatabaseConstPtr const& materials, Vec4B background, Vec4B foreground,
      size_t quadLimit = std::numeric_limits<size_t>::max(), std::atomic<bool> const* cancelled = nullptr);
  static bool appendTerrainQuads(List<TerrainQuad>& quads, TerrainLayer layer, Vec2I const& pos,
      WorldRenderData const& renderData, MaterialDatabaseConstPtr const& materials, Vec4B color, size_t quadLimit);
  static List<LiquidQuad> prepareLiquid(RectI const& range, WorldRenderData const& renderData, Vec2F levels);
  static void appendLiquidQuads(List<LiquidQuad>& quads, Vec2I const& pos, WorldRenderData const& renderData, Vec2F levels);
  static float liquidDrawLevel(float liquidLevel, Vec2F levels);

  shared_ptr<TerrainChunk const> commitTerrain(List<TerrainQuad> const& quads);
  shared_ptr<LiquidChunk const> commitLiquid(List<LiquidQuad> const& quads);
  TexturePtr resolveTexture(TerrainQuad const& quad, AssetsConstPtr const& assets);
  static RenderQuad texturedQuad(TexturePtr texture, RectF const& world, RectF const& uv, Vec4B color);

  shared_ptr<PerformanceScheduler> m_scheduler;
  TrackerListenerPtr m_reloadTracker;
  MaterialDatabaseConstPtr m_jobMaterials;
  Maybe<uint64_t> m_jobWorld;
  uint64_t m_jobGeneration = 0;
  uint32_t m_nextJobOrder = 0;
  List<PendingChunk> m_pendingJobs;
  Maybe<RectI> m_scheduledRange;
  Maybe<Vec2I> m_scheduledTileOrigin;
  Maybe<Vec2F> m_scheduledCenter;
  bool m_verifyTilePreparation = false;
  bool m_verifiedWrap = false;
  bool m_canReuseLiquidWrap = false;

  List<LiquidInfo> m_liquids;

  RendererPtr m_renderer;
  TextureGroupPtr m_textureGroup;

  HashTtlCache<TextureKey, TexturePtr, TextureKeyHash> m_textureCache;
  HashTtlCache<pair<Vec2I, ChunkHash>, shared_ptr<TerrainChunk const>> m_terrainChunkCache;
  HashTtlCache<pair<Vec2I, ChunkHash>, shared_ptr<LiquidChunk const>> m_liquidChunkCache;

  List<ChunkDraw<TerrainChunk>> m_pendingTerrainChunks;
  List<ChunkDraw<LiquidChunk>> m_pendingLiquidChunks;
  Maybe<uint64_t> m_preparedTick;
  RectI m_preparedChunkRange;

  Maybe<Vec2F> m_lastCameraCenter;
  Vec2F m_cameraPan;
};

}
