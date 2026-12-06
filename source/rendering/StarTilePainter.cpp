#include "StarTilePainter.hpp"
#include "StarPerformanceScheduler.hpp"
#include "StarPerformanceTelemetry.hpp"
#include "StarLexicalCast.hpp"
#include "StarJsonExtra.hpp"
#include "StarMaterialDatabase.hpp"
#include "StarLiquidsDatabase.hpp"
#include "StarAssets.hpp"
#include "StarRoot.hpp"
#include "StarTileDrawer.hpp"

#include <algorithm>

namespace Star {

namespace {
  size_t const ChunkCacheCapacity = 512;
}

TilePainter::TilePainter(RendererPtr renderer) : TileDrawer(), m_scheduler(Root::singleton().performanceScheduler()) {
  m_renderer = std::move(renderer);
  m_textureGroup = m_renderer->createTextureGroup(TextureGroupSize::Large);

  auto& root = Root::singleton();
  m_reloadTracker = make_shared<TrackerListener>();
  root.registerReloadListener(m_reloadTracker);
  m_pendingJobs.reserve(32);
  auto assets = root.assets();
  m_verifyTilePreparation = root.configuration()->getPath("performance.cpu.verifyTilePreparation", false).optBool().value(false);

  m_terrainChunkCache.setTimeToLive(assets->json("/rendering.config:chunkCacheTimeout").toInt());
  m_terrainChunkCache.setTimeSmear(m_terrainChunkCache.timeToLive() / 4);
  m_terrainChunkCache.setMaxSize(ChunkCacheCapacity);

  m_liquidChunkCache.setTimeToLive(assets->json("/rendering.config:chunkCacheTimeout").toInt());
  m_liquidChunkCache.setTimeSmear(m_liquidChunkCache.timeToLive() / 4);
  m_liquidChunkCache.setMaxSize(ChunkCacheCapacity);

  m_textureCache.setTimeToLive(assets->json("/rendering.config:textureTimeout").toInt());
  loadLiquidTextures();
}

TilePainter::~TilePainter() {
  if (m_jobWorld)
    m_scheduler->cancelWorld(*m_jobWorld);
}

void TilePainter::loadLiquidTextures() {
  auto& root = Root::singleton();
  auto assets = root.assets();
  m_liquids.clear();

  for (auto const& liquid : root.liquidsDatabase()->allLiquidSettings()) {
    m_liquids.set(liquid->id, LiquidInfo{
        m_renderer->createTexture(*assets->image(liquid->config.getString("texture")), TextureAddressing::Wrap),
        jsonToColor(liquid->config.get("color")).toRgba(),
        jsonToColor(liquid->config.get("bottomLightMix")).toRgbF(),
        liquid->config.getFloat("textureMovementFactor")
      });
  }
}

void TilePainter::adjustLighting(WorldRenderData const& renderData, WorldLightRenderData& light) const {
  RectI lightRange = RectI::withSize(light.minPosition, Vec2I(light.map.size()));
  forEachRenderTile(renderData, lightRange, [&](Vec2I const& pos, RenderTile const& tile) {
      // Only adjust lighting for tiles with liquid above the draw threshold
      float drawLevel = liquidDrawLevel(byteToFloat(tile.liquidLevel), m_liquidDrawLevels);
      if (drawLevel == 0.0f)
        return;

      auto lightIndex = Vec2U(pos - light.minPosition);
      auto lightValue = light.map.get(lightIndex.x(), lightIndex.y());

      auto const& liquid = m_liquids[tile.liquidId];
      float darknessLevel = (1.f - (lightValue.sum() / 3.0f)) * drawLevel;
      lightValue = lightValue.piecewiseMultiply(Vec3F::filled(1.f - darknessLevel) + liquid.bottomLightMix * darknessLevel);

      light.map.set(lightIndex.x(), lightIndex.y(), lightValue);
    });
}

void TilePainter::setup(WorldCamera const& camera, WorldRenderData const& renderData, Maybe<uint64_t> snapshotTick) {
  auto cameraCenter = camera.centerWorldPosition();
  if (m_lastCameraCenter)
    m_cameraPan = renderData.geometry.diff(cameraCenter, *m_lastCameraCenter);
  m_lastCameraCenter = cameraCenter;

  updateJobContext(renderData);
  auto chunksToDraw = chunkRange(camera);
  size_t const chunks = chunksToDraw.volume();
  auto const capacity = max(ChunkCacheCapacity, chunks + 32);
  if (capacity != m_terrainChunkCache.maxSize()) {
    m_terrainChunkCache.setMaxSize(capacity);
    m_liquidChunkCache.setMaxSize(capacity);
  }
  collectPreparedChunks(renderData);
  if (snapshotTick && m_preparedTick == snapshotTick && m_preparedChunkRange == chunksToDraw)
    return;

  PerformanceTelemetry::Scope trace("cpu.tile.setup");
  m_preparedTick = snapshotTick;
  m_preparedChunkRange = chunksToDraw;

  m_pendingTerrainChunks.resize(chunks);
  m_pendingLiquidChunks.resize(chunks);

  size_t i = 0;
  for (int x = chunksToDraw.xMin(); x < chunksToDraw.xMax(); ++x) {
    for (int y = chunksToDraw.yMin(); y < chunksToDraw.yMax(); ++y) {
      Vec2I physical{x, y};
      auto terrain = canonicalChunkIndex(physical, RenderChunkSize, renderData.geometry.width());
      auto liquid = m_canReuseLiquidWrap ? terrain : physical;
      if (m_verifyTilePreparation && !m_verifiedWrap && terrain != physical)
        verifyWrappedChunk(renderData, physical, terrain, liquid);
      m_pendingTerrainChunks[i] = {getTerrainChunk(renderData, terrain), (physical.x() - terrain.x()) * int(RenderChunkSize)};
      m_pendingLiquidChunks[i] = {getLiquidChunk(renderData, liquid), (physical.x() - liquid.x()) * int(RenderChunkSize)};
      ++i;
    }
  }
}

RectI TilePainter::chunkRange(WorldCamera const& camera) {
  // Include pieces such as grass that extend past the tile at a chunk edge.
  return RectI::integral(RectF(camera.worldTileRect().padded(1)).scaled(1.0f / RenderChunkSize));
}

RectI TilePainter::tileRange(Vec2I index) {
  return RectI::withSize(index * RenderChunkSize, Vec2I::filled(RenderChunkSize));
}

RectI TilePainter::terrainInputRange(Vec2I index) {
  return tileRange(index).padded(MaterialRenderProfileMaxNeighborDistance);
}

RectI TilePainter::liquidInputRange(Vec2I index) {
  auto range = tileRange(index);
  return {range.xMin(), range.yMin() - 1, range.xMax(), range.yMax()};
}

Mat3F TilePainter::tileTransform(WorldCamera const& camera, int offsetX) {
  Mat3F transformation = Mat3F::identity();
  transformation.translate(Vec2F(offsetX, 0) - Vec2F(camera.worldTileRect().min()));
  transformation.scale(TilePixels * camera.pixelRatio());
  transformation.translate(camera.tileMinScreen());
  return transformation;
}

Maybe<Vec2I> TilePainter::tileInputOffset(WorldRenderData const& data, RectI const& range) {
  Vec2I const offset{data.geometry.pdiff(range.xMin(), data.tileMinPosition.x()), range.yMin() - data.tileMinPosition.y()};
  auto const end = offset + range.size();
  auto const size = Vec2I(data.tiles.size());
  if (offset.x() < 0 || offset.y() < 0 || end.x() > size.x() || end.y() > size.y())
    return {};
  if (data.geometry.width() > 0 && range.width() > data.geometry.width())
    return {};
  return offset;
}

shared_ptr<WorldRenderData const> TilePainter::copyTileInput(WorldRenderData const& data, RectI const& range, Vec2I offset) {
  auto input = make_shared<WorldRenderData>();
  input->worldEpoch = data.worldEpoch;
  input->geometry = data.geometry;
  input->tileMinPosition = range.min();
  input->tiles.resize(Vec2S(range.size()));
  for (int x = 0; x < range.width(); ++x) {
    for (int y = 0; y < range.height(); ++y)
      input->tiles(x, y) = data.tiles(x + offset.x(), y + offset.y());
  }
  return input;
}

void TilePainter::updateJobContext(WorldRenderData const& data) {
  auto materials = Root::singleton().materialDatabase();
  bool const reloaded = m_reloadTracker->pullTriggered();
  bool const materialsChanged = m_jobMaterials && m_jobMaterials != materials;
  bool const worldChanged = m_jobWorld != data.worldEpoch;
  if (!reloaded && !materialsChanged && !worldChanged)
    return;

  if (PerformanceTelemetry::enabled()) {
    auto stamp = PerformanceTelemetry::now();
    if (reloaded || materialsChanged)
      PerformanceTelemetry::recordSpan("event.tile.assets_changed", stamp, stamp);
    if (worldChanged)
      PerformanceTelemetry::recordSpan("event.tile.world_changed", stamp, stamp);
  }

  if (m_jobWorld)
    m_scheduler->cancelWorld(*m_jobWorld);
  if (reloaded || materialsChanged) {
    auto assets = Root::singleton().assets();
    m_backgroundLayerColor = jsonToColor(assets->json("/rendering.config:backgroundLayerColor")).toRgba();
    m_foregroundLayerColor = jsonToColor(assets->json("/rendering.config:foregroundLayerColor")).toRgba();
    m_liquidDrawLevels = jsonToVec2F(assets->json("/rendering.config:liquidDrawLevels"));
    m_textureCache.clear();
    loadLiquidTextures();
  }
  m_jobWorld = data.worldEpoch;
  m_jobMaterials = std::move(materials);
  // Liquid UVs are in world pixels. A translated repeat is equivalent only
  // when the world's width is a whole number of periods for every used image.
  auto worldPixels = uint64_t(data.geometry.width()) * static_cast<unsigned>(TilePixels);
  m_canReuseLiquidWrap = worldPixels && std::all_of(m_liquids.begin(), m_liquids.end(), [&](auto const& liquid) {
    if (!liquid.texture)
      return true;
    auto width = liquid.texture->size().x();
    return width && worldPixels % width == 0;
  });
  ++m_jobGeneration;
  m_scheduledRange.reset();
  m_scheduledTileOrigin.reset();
  m_scheduledCenter.reset();
  m_verifiedWrap = false;
  m_preparedTick.reset();
  m_pendingJobs.clear();
  m_pendingTerrainChunks.clear();
  m_pendingLiquidChunks.clear();
  m_terrainChunkCache.clear();
  m_liquidChunkCache.clear();
}

void TilePainter::verifyWrappedChunk(WorldRenderData const& data, Vec2I physical, Vec2I terrain, Vec2I liquid) {
  auto direct = prepareTerrain(tileRange(physical), data, m_jobMaterials, m_backgroundLayerColor, m_foregroundLayerColor);
  auto reused = prepareTerrain(tileRange(terrain), data, m_jobMaterials, m_backgroundLayerColor, m_foregroundLayerColor);
  Vec2F worldOffset((physical.x() - terrain.x()) * int(RenderChunkSize), 0);
  for (auto& quad : reused)
    quad.origin += worldOffset;
  if (direct != reused)
    throw StarException("Wrapped terrain differs from the canonical chunk translated into view");
  if (!direct.empty()) {
    PerformanceTelemetry::Scope trace("verify.tile.terrain_wrap_equal");
  }

  if (liquid != physical) {
    auto directLiquid = prepareLiquid(tileRange(physical), data, m_liquidDrawLevels);
    auto reusedLiquid = prepareLiquid(tileRange(liquid), data, m_liquidDrawLevels);
    for (auto& quad : reusedLiquid) {
      quad.world = quad.world.translated(worldOffset);
      quad.uv = quad.uv.translated(worldOffset * TilePixels);
    }
    if (directLiquid != reusedLiquid)
      throw StarException("Wrapped liquid differs from the canonical chunk translated into view");
    if (!directLiquid.empty()) {
      PerformanceTelemetry::Scope trace("verify.tile.liquid_wrap_equal");
    }
  }
  m_verifiedWrap = !direct.empty();
}

void TilePainter::schedule(WorldCamera const& camera, WorldRenderData const& data, uint64_t tick) {
  if (!m_scheduler->workerCount() || m_jobWorld != data.worldEpoch)
    return;

  auto visible = chunkRange(camera);
  auto center = camera.centerWorldPosition();
  auto delta = m_scheduledCenter ? data.geometry.diff(center, *m_scheduledCenter) : Vec2F{};
  m_scheduledCenter = center;
  bool const newVisibleRange = m_scheduledRange != visible;
  if (!newVisibleRange && m_scheduledTileOrigin == data.tileMinPosition)
    return;
  m_scheduledRange = visible;
  m_scheduledTileOrigin = data.tileMinPosition;

  size_t submitted = 0;
  if (newVisibleRange) {
    for (int x = visible.xMin(); x < visible.xMax() && submitted < 2; ++x) {
      for (int y = visible.yMin(); y < visible.yMax() && submitted < 2; ++y) {
        if (scheduleChunk(data, {x, y}, tick))
          ++submitted;
      }
    }
  }

  // Borrow the margin already captured by the client. A candidate outside
  // that margin simply stays on the synchronous path when it becomes visible.
  if (abs(delta.x()) >= abs(delta.y()) && delta.x() != 0) {
    auto x = delta.x() > 0 ? visible.xMax() : visible.xMin() - 1;
    for (int y = visible.yMin(); y < visible.yMax() && submitted < 2; ++y) {
      if (scheduleChunk(data, {x, y}, tick))
        ++submitted;
    }
  } else if (delta.y() != 0) {
    auto y = delta.y() > 0 ? visible.yMax() : visible.yMin() - 1;
    for (int x = visible.xMin(); x < visible.xMax() && submitted < 2; ++x) {
      if (scheduleChunk(data, {x, y}, tick))
        ++submitted;
    }
  }
}

bool TilePainter::scheduleChunk(WorldRenderData const& data, Vec2I index, uint64_t tick) {
  auto const terrainRange = terrainInputRange(index);
  auto offset = tileInputOffset(data, terrainRange);
  if (!offset)
    return false;

  auto terrainIndex = canonicalChunkIndex(index, RenderChunkSize, data.geometry.width());
  auto liquidIndex = m_canReuseLiquidWrap ? terrainIndex : index;
  pair<Vec2I, ChunkHash> terrain{terrainIndex, hashTileRegion(data, terrainInputRange(terrainIndex), TileHashData::Terrain)};
  pair<Vec2I, ChunkHash> liquid{liquidIndex, hashTileRegion(data, liquidInputRange(liquidIndex), TileHashData::Liquid)};
  bool needTerrain = !m_terrainChunkCache.ptr(terrain);
  bool needLiquid = !m_liquidChunkCache.ptr(liquid);
  for (auto const& pending : m_pendingJobs) {
    needTerrain = needTerrain && pending.terrain != terrain;
    needLiquid = needLiquid && pending.liquid != liquid;
  }
  if (!needTerrain && !needLiquid)
    return false;

  auto input = copyTileInput(data, terrainRange, *offset);

  constexpr size_t QuadLimit = 2048;
  auto bytes = sizeof(WorldRenderData) + terrainRange.volume() * sizeof(RenderTile)
      + QuadLimit * (sizeof(TerrainQuad) + 2 * sizeof(MaterialPieceResultList::value_type))
      + RenderChunkSize * RenderChunkSize * 2 * sizeof(LiquidQuad);
  PerformanceScheduler::Key key{data.worldEpoch, m_jobGeneration, tick, 0, m_nextJobOrder++};
  auto request = PerformanceScheduler::Request{key, PerformanceScheduler::Kind::Terrain,
      PerformanceScheduler::Priority::Visible, bytes,
      [input = std::move(input), materials = m_jobMaterials, terrain, liquid, needTerrain, needLiquid,
          background = m_backgroundLayerColor, foreground = m_foregroundLayerColor, levels = m_liquidDrawLevels]
          (std::atomic<bool> const& cancelled) -> std::any {
        PerformanceTelemetry::Scope trace("cpu.tile.job_prepare");
        auto result = make_shared<PreparedChunk>();
        result->terrainIndex = terrain.first;
        result->terrainHash = terrain.second;
        result->liquidIndex = liquid.first;
        result->liquidHash = liquid.second;
        if (needTerrain)
          result->terrain = prepareTerrain(tileRange(terrain.first), *input, materials, background, foreground, QuadLimit, &cancelled);
        if (needLiquid && !cancelled)
          result->liquid = prepareLiquid(tileRange(liquid.first), *input, levels);
        return result;
      }};
  if (m_scheduler->submit(std::move(request)) != PerformanceScheduler::Submission::Accepted)
    return false;

  PendingChunk pending{key.originalOrder, {}, {}};
  if (needTerrain)
    pending.terrain = terrain;
  if (needLiquid)
    pending.liquid = liquid;
  m_pendingJobs.append(std::move(pending));
  return true;
}

void TilePainter::collectPreparedChunks(WorldRenderData const& data) {
  auto results = m_scheduler->pollCompleted(PerformanceScheduler::Kind::Terrain);
  for (auto const& completion : results) {
    auto const& key = completion.key;
    if (key.worldEpoch != data.worldEpoch || key.sourceGeneration != m_jobGeneration)
      continue;

    auto pending = std::find_if(m_pendingJobs.begin(), m_pendingJobs.end(), [&](auto const& chunk) {
      return chunk.order == key.originalOrder;
    });
    if (pending == m_pendingJobs.end())
      continue;
    m_pendingJobs.erase(pending);
    if (completion.status != PerformanceScheduler::Status::Complete)
      continue;

    auto const& result = *std::any_cast<shared_ptr<PreparedChunk> const&>(completion.result);
    if (result.terrain && result.terrainHash == hashTileRegion(data, terrainInputRange(result.terrainIndex), TileHashData::Terrain)) {
      if (m_verifyTilePreparation) {
        auto expected = prepareTerrain(tileRange(result.terrainIndex), data, m_jobMaterials, m_backgroundLayerColor, m_foregroundLayerColor);
        if (expected != *result.terrain)
          throw StarException("Scheduled terrain preparation differs from its serial result");
        PerformanceTelemetry::Scope trace("verify.tile.terrain_equal");
      }
      m_terrainChunkCache.get({result.terrainIndex, result.terrainHash}, [&](auto const&) {
        PerformanceTelemetry::Scope trace("cpu.tile.job_commit_terrain");
        return commitTerrain(*result.terrain);
      });
    }
    if (result.liquid && result.liquidHash == hashTileRegion(data, liquidInputRange(result.liquidIndex), TileHashData::Liquid)) {
      if (m_verifyTilePreparation) {
        if (prepareLiquid(tileRange(result.liquidIndex), data, m_liquidDrawLevels) != *result.liquid)
          throw StarException("Scheduled liquid preparation differs from its serial result");
        PerformanceTelemetry::Scope trace("verify.tile.liquid_equal");
      }
      m_liquidChunkCache.get({result.liquidIndex, result.liquidHash}, [&](auto const&) {
        PerformanceTelemetry::Scope trace("cpu.tile.job_commit_liquid");
        return commitLiquid(*result.liquid);
      });
    }
  }
}

void TilePainter::renderBackground(WorldCamera const& camera) {
  renderTerrainChunks(camera, TerrainLayer::Background);
}

void TilePainter::renderMidground(WorldCamera const& camera) {
  renderTerrainChunks(camera, TerrainLayer::Midground);
}

void TilePainter::renderLiquid(WorldCamera const& camera) {
  auto base = tileTransform(camera);
  for (auto const& draw : m_pendingLiquidChunks) {
    auto transform = draw.offsetX ? tileTransform(camera, draw.offsetX) : base;
    for (auto const& p : *draw.chunk)
      m_renderer->renderBuffer(p.second, transform);
  }

  m_renderer->flush();
}

void TilePainter::renderForeground(WorldCamera const& camera) {
  renderTerrainChunks(camera, TerrainLayer::Foreground);
}

void TilePainter::cleanup() {
  if (!m_preparedTick) {
    m_pendingTerrainChunks.clear();
    m_pendingLiquidChunks.clear();
  }

  m_textureCache.cleanup();
  m_terrainChunkCache.cleanup();
  m_liquidChunkCache.cleanup();
}

size_t TilePainter::TextureKeyHash::operator()(TextureKey const& key) const {
  if (key.is<MaterialPieceTextureKey>())
    return hashOf(key.typeIndex(), key.get<MaterialPieceTextureKey>());
  else
    return hashOf(key.typeIndex(), key.get<AssetTextureKey>());
}

void TilePainter::renderTerrainChunks(WorldCamera const& camera, TerrainLayer terrainLayer) {
  struct DrawBuffer {
    RenderBufferPtr buffer;
    int offsetX;
  };
  Map<QuadZLevel, List<DrawBuffer>> zOrderBuffers;
  for (auto const& draw : m_pendingTerrainChunks) {
    for (auto const& pair : draw.chunk->value(terrainLayer))
      zOrderBuffers[pair.first].append({pair.second, draw.offsetX});
  }

  auto base = tileTransform(camera);

  for (auto const& pair : zOrderBuffers) {
    for (auto const& draw : pair.second)
      m_renderer->renderBuffer(draw.buffer, draw.offsetX ? tileTransform(camera, draw.offsetX) : base);
  }

  m_renderer->flush();
}

shared_ptr<TilePainter::TerrainChunk const> TilePainter::getTerrainChunk(WorldRenderData const& renderData, Vec2I chunkIndex) {
  pair<Vec2I, ChunkHash> chunkKey = {chunkIndex,
    hashTileRegion(renderData, terrainInputRange(chunkIndex), TileHashData::Terrain)};
  return m_terrainChunkCache.get(chunkKey, [&](auto const&) {
      return commitTerrain(prepareTerrain(tileRange(chunkIndex), renderData, m_jobMaterials,
          m_backgroundLayerColor, m_foregroundLayerColor));
    });
}

shared_ptr<TilePainter::LiquidChunk const> TilePainter::getLiquidChunk(WorldRenderData const& renderData, Vec2I chunkIndex) {
  pair<Vec2I, ChunkHash> chunkKey = {chunkIndex,
    hashTileRegion(renderData, liquidInputRange(chunkIndex), TileHashData::Liquid)};
  return m_liquidChunkCache.get(chunkKey, [&](auto const&) {
      return commitLiquid(prepareLiquid(tileRange(chunkIndex), renderData, m_liquidDrawLevels));
    });
}

List<TilePainter::TerrainQuad> TilePainter::prepareTerrain(RectI const& range, WorldRenderData const& renderData,
    MaterialDatabaseConstPtr const& materials, Vec4B background, Vec4B foreground,
    size_t quadLimit, std::atomic<bool> const* cancelled) {
  PerformanceTelemetry::Scope trace("cpu.tile.prepare_terrain");
  List<TerrainQuad> quads;
  if (quadLimit != std::numeric_limits<size_t>::max())
    quads.reserve(quadLimit);
  for (int x = range.xMin(); x < range.xMax(); ++x) {
    if (cancelled && *cancelled)
      return {};
    for (int y = range.yMin(); y < range.yMax(); ++y) {
      Vec2I pos{x, y};
      bool occluded = appendTerrainQuads(quads, TerrainLayer::Foreground, pos, renderData, materials, foreground, quadLimit);
      occluded = appendTerrainQuads(quads, TerrainLayer::Midground, pos, renderData, materials, foreground, quadLimit) || occluded;
      if (!occluded)
        appendTerrainQuads(quads, TerrainLayer::Background, pos, renderData, materials, background, quadLimit);
    }
  }
  return quads;
}

List<TilePainter::LiquidQuad> TilePainter::prepareLiquid(RectI const& range, WorldRenderData const& renderData, Vec2F levels) {
  PerformanceTelemetry::Scope trace("cpu.tile.prepare_liquid");
  List<LiquidQuad> quads;
  for (int x = range.xMin(); x < range.xMax(); ++x) {
    for (int y = range.yMin(); y < range.yMax(); ++y)
      appendLiquidQuads(quads, {x, y}, renderData, levels);
  }
  return quads;
}

shared_ptr<TilePainter::TerrainChunk const> TilePainter::commitTerrain(List<TerrainQuad> const& quads) {
  PerformanceTelemetry::Scope trace("cpu.tile.commit_terrain");
  HashMap<TerrainLayer, HashMap<QuadZLevel, List<RenderPrimitive>>> primitives;
  auto assets = Root::singleton().assets();
  // Resolve texture keys in tile order so cache creation and draw order are
  // independent of the order in which CPU jobs finished.
  for (auto const& quad : quads) {
    auto texture = resolveTexture(quad, assets);
    if (quad.piece && !quad.uv)
      continue;
    auto uv = quad.uv ? *quad.uv : RectF::withSize({}, Vec2F(texture->size()));
    auto world = RectF::withSize(quad.origin, uv.size() / TilePixels);
    primitives[quad.layer][quad.z].emplace_back(texturedQuad(std::move(texture), world, uv, quad.color));
  }

  auto chunk = make_shared<TerrainChunk>();
  for (auto& layer : primitives) {
    for (auto& z : layer.second) {
      auto buffer = m_renderer->createRenderBuffer();
      buffer->set(z.second);
      (*chunk)[layer.first][z.first] = std::move(buffer);
    }
  }
  return chunk;
}

shared_ptr<TilePainter::LiquidChunk const> TilePainter::commitLiquid(List<LiquidQuad> const& quads) {
  PerformanceTelemetry::Scope trace("cpu.tile.commit_liquid");
  HashMap<LiquidId, List<RenderPrimitive>> primitives;
  for (auto const& quad : quads) {
    auto const& liquid = m_liquids[quad.liquid];
    primitives[quad.liquid].emplace_back(texturedQuad(liquid.texture, quad.world, quad.uv, liquid.color));
  }

  auto chunk = make_shared<LiquidChunk>();
  for (auto& group : primitives) {
    auto buffer = m_renderer->createRenderBuffer();
    buffer->set(group.second);
    chunk->set(group.first, std::move(buffer));
  }
  return chunk;
}

TexturePtr TilePainter::resolveTexture(TerrainQuad const& quad, AssetsConstPtr const& assets) {
  return m_textureCache.get(quad.texture, [&](auto const&) {
    if (auto path = quad.texture.ptr<AssetTextureKey>())
      return m_textureGroup->create(*assets->image(*path));

    auto hue = std::get<2>(quad.texture.get<MaterialPieceTextureKey>());
    AssetPath texture = hue == 0 ? quad.piece->texture : strf("{}?hueshift={}", quad.piece->texture, materialHueToDegrees(hue));
    if (!quad.profile->colorDirectives.empty())
      texture.directives += quad.profile->colorDirectives.wrap(quad.colorVariant);
    return m_textureGroup->create(*assets->image(texture));
  });
}

RenderQuad TilePainter::texturedQuad(TexturePtr texture, RectF const& world, RectF const& uv, Vec4B color) {
  return RenderQuad(std::move(texture), world.min(), uv.min(),
      Vec2F(world.xMax(), world.yMin()), Vec2F(uv.xMax(), uv.yMin()), world.max(), uv.max(),
      Vec2F(world.xMin(), world.yMax()), Vec2F(uv.xMin(), uv.yMax()), color, 1.0f);
}

bool TilePainter::appendTerrainQuads(List<TerrainQuad>& quads, TerrainLayer terrainLayer, Vec2I const& pos,
    WorldRenderData const& renderData, MaterialDatabaseConstPtr const& materialDatabase, Vec4B color, size_t quadLimit) {

  RenderTile const& tile = getRenderTile(renderData, pos);

  MaterialId material = EmptyMaterialId;
  MaterialHue materialHue = 0;
  MaterialColorVariant colorVariant = 0;
  ModId mod = NoModId;
  MaterialHue modHue = 0;
  float damageLevel = 0.0f;
  TileDamageType damageType = TileDamageType::Protected;

  bool occlude = false;

  if (terrainLayer == TerrainLayer::Background) {
    material = tile.background;
    materialHue = tile.backgroundHueShift;
    colorVariant = tile.backgroundColorVariant;
    mod = tile.backgroundMod;
    modHue = tile.backgroundModHueShift;
    damageLevel = byteToFloat(tile.backgroundDamageLevel);
    damageType = tile.backgroundDamageType;
  } else {
    material = tile.foreground;
    materialHue = tile.foregroundHueShift;
    colorVariant = tile.foregroundColorVariant;
    mod = tile.foregroundMod;
    modHue = tile.foregroundModHueShift;
    damageLevel = byteToFloat(tile.foregroundDamageLevel);
    damageType = tile.foregroundDamageType;
  }

  // render non-block colliding things in the midground
  bool isBlock = BlockCollisionSet.contains(materialDatabase->materialCollisionKind(material));
  if (terrainLayer == (isBlock ? TerrainLayer::Midground : TerrainLayer::Foreground))
    return false;

  auto materialRenderProfile = materialDatabase->materialRenderProfile(material);
  auto modRenderProfile = materialDatabase->modRenderProfile(mod);
  auto appendPieces = [&](MaterialRenderProfileConstPtr const& profile, MaterialId id, MaterialHue hue,
                          MaterialColorVariant selectedVariant, bool isMod, QuadZLevel z, uint32_t variance) {
    MaterialPieceResultList pieces;
    determineMatchingPieces(pieces, &occlude, materialDatabase, profile->mainMatchList, renderData, pos,
        terrainLayer == TerrainLayer::Background ? TileLayer::Background : TileLayer::Foreground, isMod,
        quadLimit - quads.size());
    for (auto const& piece : pieces) {
      auto variant = piece.first->variants.ptr(selectedVariant);
      if (!variant)
        variant = piece.first->variants.ptr(0);
      Maybe<RectF> uv;
      if (variant)
        uv = variant->wrap(variance);
      quads.append(TerrainQuad{terrainLayer, z, MaterialPieceTextureKey(id, piece.first->pieceId, hue, isMod),
          piece.first, profile, selectedVariant, uv, piece.second / TilePixels + Vec2F(pos), color});
    }
  };

  if (materialRenderProfile) {
    occlude = materialRenderProfile->occludesBehind;
    MaterialColorVariant materialColorVariant = materialRenderProfile->colorVariants > 0 ? colorVariant % materialRenderProfile->colorVariants : 0;
    uint32_t variance = staticRandomU32(renderData.geometry.xwrap(pos[0]), pos[1], (int)terrainLayer, "main");
    appendPieces(materialRenderProfile, material, materialHue, materialColorVariant, false,
        materialZLevel(materialRenderProfile->zLevel, material, materialHue, materialColorVariant), variance);
  }

  if (modRenderProfile) {
    MaterialColorVariant modColorVariant = modRenderProfile->colorVariants > 0 ? colorVariant % modRenderProfile->colorVariants : 0;
    uint32_t variance = staticRandomU32(renderData.geometry.xwrap(pos[0]), pos[1], (int)terrainLayer, "mod");
    appendPieces(modRenderProfile, mod, modHue, modColorVariant, true,
        modZLevel(modRenderProfile->zLevel, mod, modHue, modColorVariant), variance);
  }

  if (materialRenderProfile && damageLevel > 0 && isBlock) {
    if (quads.size() == quadLimit)
      throw StarException("Terrain chunk exceeds its CPU preparation budget");
    auto const& crackingImage = materialRenderProfile->damageImage(damageLevel, damageType);
    quads.append(TerrainQuad{terrainLayer, damageZLevel(), AssetTextureKey(crackingImage.first), {}, {}, 0, {},
        crackingImage.second / TilePixels + Vec2F(pos), color});
  }

  return occlude;
}

void TilePainter::appendLiquidQuads(List<LiquidQuad>& quads, Vec2I const& pos, WorldRenderData const& renderData, Vec2F levels) {
  RenderTile const& tile = getRenderTile(renderData, pos);

  float drawLevel = liquidDrawLevel(byteToFloat(tile.liquidLevel), levels);
  if (drawLevel <= 0.0f)
    return;

  Vec2I belowPos = pos - Vec2I(0, 1);
  RenderTile const& tileBottom = getRenderTile(renderData, belowPos);
  float bottomDrawLevel = liquidDrawLevel(byteToFloat(tileBottom.liquidLevel), levels);

  RectF worldRect;
  if (tileBottom.foreground == EmptyMaterialId && bottomDrawLevel < 1.0f)
    worldRect = RectF::withSize(Vec2F(pos), Vec2F::filled(1.0f)).expanded(drawLevel);
  else
    worldRect = RectF::withSize(Vec2F(pos), Vec2F(1.0f, drawLevel));

  quads.append(LiquidQuad{tile.liquidId, worldRect, worldRect.scaled(TilePixels)});
}

float TilePainter::liquidDrawLevel(float liquidLevel, Vec2F levels) {
  return clamp((liquidLevel - levels[0]) / (levels[1] - levels[0]), 0.0f, 1.0f);
}

}
