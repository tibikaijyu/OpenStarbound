#include "StarRenderSnapshot.hpp"
#include "StarLiquidsDatabase.hpp"
#include "StarMaterialDatabase.hpp"
#include "StarPlayerLog.hpp"
#include "StarTestUniverse.hpp"
#include "StarTileDrawer.hpp"
#include "StarWorldCamera.hpp"
#include "StarWorldLightingResults.hpp"
#include "StarWorldLightingTiles.hpp"

#include "gtest/gtest.h"

#include <algorithm>

using namespace Star;

TEST(RenderSnapshot, LightingTilesReuseOnlyAnUnchangedRegionAndRetainOldSnapshots) {
  unsigned width = WorldSectorSize * 3;
  ClientTileSectorArray tiles(Vec2U(width, WorldSectorSize));
  tiles.loadDefaultSector({0, 0});
  tiles.loadDefaultSector({2, 0});

  WorldLightingTiles lighting;
  RectI wrappedRegion(-2, 4, 2, 6);
  auto first = lighting.capture(tiles, wrappedRegion);
  ASSERT_EQ(first->tiles.size(), 8u);
  ASSERT_FALSE(first->columns.empty());
  EXPECT_EQ(first->columns.front().position, Vec2I(-2, 4));
  EXPECT_EQ(lighting.capture(tiles, wrappedRegion), first);

  lighting.invalidateAt(Vec2I(WorldSectorSize, 4), width);
  lighting.invalidateAt(Vec2I(width - 2, 8), width);
  EXPECT_EQ(lighting.capture(tiles, wrappedRegion), first);

  Vec2I position(width - 2, 4);
  auto tile = tiles.modifyTile(position);
  ASSERT_TRUE(tile);
  auto oldTile = WorldLightingTiles::Tile(*tile);
  tile->liquid = LiquidLevel(2, 0.75f);
  EXPECT_FALSE(oldTile == WorldLightingTiles::Tile(*tile));
  lighting.invalidateAt(position, width);
  auto changed = lighting.capture(tiles, wrappedRegion);
  ASSERT_NE(changed, first);
  EXPECT_EQ(changed->tiles.front().liquid.level, 0.75f);
  EXPECT_EQ(first->tiles.front().liquid.level, oldTile.liquid.level);

  tiles.unloadSector({2, 0});
  lighting.invalidate();
  auto unloaded = lighting.capture(tiles, wrappedRegion);
  EXPECT_EQ(unloaded->tiles.size(), 4u);
  EXPECT_NE(lighting.capture(tiles, RectI(-1, 4, 3, 6)), unloaded);
}

TEST(RenderSnapshot, ClientLightingRefreshesAfterLiquidAndTilePackets) {
  TestUniverse universe(Vec2U(100, 100));
  auto player = universe.mainPlayer();
  player->log()->setIntroComplete(true);
  for (unsigned i = 0; i < 600 && !player->inWorld(); ++i)
    universe.update();
  ASSERT_TRUE(player->inWorld());

  auto world = universe.worldClient();
  Vec2I position(world->geometry().width() / 4, world->geometry().height() / 4);
  world->setClientWindow(RectI::withCenter(position, Vec2I(10, 10)));
  world->setAsyncLighting(false);
  world->setFullBright(false);

  NetTile opaque;
  opaque.foreground = Root::singleton().materialDatabase()->materialId("dirt");
  opaque.collision = CollisionKind::Dynamic;
  auto sector = make_shared<TileArrayUpdatePacket>();
  // Isolate the sample from ambient light and the ship's light sources.
  sector->min = position - Vec2I(32, 32);
  sector->array.resize({64, 64}, opaque);
  world->handleIncomingPackets({sector});

  WorldRenderData scene;
  WorldLightRenderData light;
  auto render = [&] {
    world->render(scene, 2);
    ASSERT_TRUE(world->tryTakeLighting(light));
  };
  render();
  ASSERT_FALSE(light.map.empty());
  Vec2U sample = Vec2U(position - light.minPosition);
  auto before = light.map.get(sample[0], sample[1]);
  render();
  EXPECT_EQ(light.map.get(sample[0], sample[1]), before);

  auto liquids = Root::singleton().liquidsDatabase();
  auto lava = liquids->liquidId("lava");
  ASSERT_GT(liquids->radiantLight(LiquidLevel(lava, 1)).sum(), 0);
  world->handleIncomingPackets({make_shared<TileLiquidUpdatePacket>(position, LiquidNetUpdate{lava, 255})});
  render();
  auto lit = light.map.get(sample[0], sample[1]);
  EXPECT_GT(lit.sum(), before.sum());

  auto replace = make_shared<TileUpdatePacket>();
  replace->position = position;
  replace->tile = opaque;
  world->handleIncomingPackets({replace});
  render();
  EXPECT_EQ(light.map.get(sample[0], sample[1]), before);

  world->handleIncomingPackets({make_shared<TileLiquidUpdatePacket>(position, LiquidNetUpdate{lava, 255})});
  render();
  EXPECT_EQ(light.map.get(sample[0], sample[1]), lit);
  world->handleIncomingPackets({sector});
  render();
  EXPECT_EQ(light.map.get(sample[0], sample[1]), before);
}

TEST(RenderSnapshot, LightingOnlyUsesTheNewestResultOfTheCurrentGeneration) {
  WorldLightingResults results;
  auto beforeWarp = results.invalidate();
  ASSERT_TRUE(results.publish({Vec2I(1, 2), Lightmap(1, 1), beforeWarp}));

  auto afterWarp = results.invalidate();
  WorldLightRenderData display;
  EXPECT_FALSE(results.tryTake(display));
  EXPECT_FALSE(results.publish({Vec2I(3, 4), Lightmap(1, 1), beforeWarp}));

  ASSERT_TRUE(results.publish({Vec2I(5, 6), Lightmap(1, 1), afterWarp}));
  ASSERT_TRUE(results.publish({Vec2I(7, 8), Lightmap(2, 3), afterWarp}));
  EXPECT_FALSE(results.publish({Vec2I(9, 10), Lightmap(1, 1), beforeWarp}));

  ASSERT_TRUE(results.tryTake(display));
  EXPECT_EQ(display.generation, afterWarp);
  EXPECT_EQ(display.minPosition, Vec2I(7, 8));
  EXPECT_EQ(display.map.size(), Vec2U(2, 3));
  EXPECT_FALSE(results.tryTake(display));
  EXPECT_EQ(display.minPosition, Vec2I(7, 8));
}

TEST(RenderSnapshot, LightingInputCoversTheCalculatorBorderForBothColorModes) {
  Json settings = JsonObject{
      {"spreadPasses", 2}, {"spreadMaxAir", 5.0}, {"spreadMaxObstacle", 3.0},
      {"pointMaxAir", 10.0}, {"pointMaxObstacle", 4.0}, {"pointObstacleBoost", 1.0},
      {"pointMaxValue", 1.05}, {"spreadMaxValue", 1.25}};
  RectI visible = RectI::withSize(Vec2I(-4, -2), Vec2I(19, 17));
  auto source = CellularLightingCalculator::sourceRegion(visible, settings);
  EXPECT_EQ(source, visible.padded(11));
  for (bool monochrome : {false, true}) {
    CellularLightingCalculator calculator(monochrome);
    calculator.setParameters(settings);
    calculator.begin(visible);
    EXPECT_EQ(calculator.calculationRegion(), source);
  }

  settings = settings.set("spreadMaxValue", 3.0);
  EXPECT_EQ(CellularLightingCalculator::sourceRegion(visible, settings), visible.padded(15));
}

TEST(RenderSnapshot, AsyncLightingMatchesSynchronousLightingForTheSameWorldState) {
  TestUniverse universe(Vec2U(100, 100));
  auto player = universe.mainPlayer();
  player->log()->setIntroComplete(true);
  for (unsigned i = 0; i < 600 && !player->inWorld(); ++i)
    universe.update();
  ASSERT_TRUE(player->inWorld());

  auto world = universe.worldClient();
  world->centerClientWindowOnPlayer(Vec2U(100, 100));
  WorldRenderData scene;
  WorldLightRenderData synchronous;
  world->setFullBright(false);
  world->setAsyncLighting(false);
  world->render(scene, 2);
  ASSERT_TRUE(world->tryTakeLighting(synchronous));
  ASSERT_FALSE(synchronous.map.empty());
  auto elements = synchronous.map.width() * synchronous.map.height() * 3;
  ASSERT_TRUE(std::any_of(synchronous.map.data(), synchronous.map.data() + elements, [](float channel) { return channel > 0; }));

  WorldLightRenderData asynchronous;
  world->setAsyncLighting(true);
  world->render(scene, 2);
  for (unsigned tries = 0; tries < 2000 && !world->tryTakeLighting(asynchronous); ++tries)
    Thread::sleep(1);
  ASSERT_EQ(asynchronous.map.size(), synchronous.map.size());
  ASSERT_EQ(asynchronous.minPosition, synchronous.minPosition);
  ASSERT_EQ(asynchronous.generation, synchronous.generation);
  EXPECT_TRUE(std::equal(synchronous.map.data(), synchronous.map.data() + elements, asynchronous.map.data()));

  world->render(scene, 2);
  world->setFullBright(true);
  world->render(scene, 2);
  EXPECT_TRUE(scene.isFullbright);
  EXPECT_FALSE(world->tryTakeLighting(asynchronous));
  world->setAsyncLighting(false);
  EXPECT_FALSE(world->tryTakeLighting(asynchronous));

  world->setFullBright(false);
  world->render(scene, 2);
  ASSERT_TRUE(world->tryTakeLighting(asynchronous));
  EXPECT_FALSE(scene.isFullbright);
  EXPECT_NE(asynchronous.generation, synchronous.generation);
  EXPECT_EQ(asynchronous.generation, scene.lightingGeneration);
}

TEST(RenderSnapshot, PlayerAndCameraShareTheSameWrappedDisplayTime) {
  RenderSnapshot snapshot;
  snapshot.world.geometry = WorldGeometry(100, 80);
  snapshot.publish({1, 100, 5, {99.75f, 10}, {99.5f, 12}, false});
  EXPECT_FALSE(snapshot.view(0.25f).cameraCenter);

  snapshot.publish({1, 101, 5, {0.25f, 11}, {0.5f, 14}, false});
  auto view = snapshot.view(0.25f);
  ASSERT_TRUE(view.cameraCenter);
  EXPECT_EQ(view.localEntity, 5);
  EXPECT_EQ(view.localOffset, Vec2F(-0.375f, -0.75f));
  EXPECT_EQ(snapshot.world.geometry.xwrap(*view.cameraCenter), Vec2F(99.75f, 12.5f));
  EXPECT_EQ(snapshot.view(2.0f).localOffset, Vec2F());
}

TEST(RenderSnapshot, DiscontinuitiesDiscardThePreviousPose) {
  RenderSnapshot snapshot;
  snapshot.world.geometry = WorldGeometry(100, 80);
  snapshot.publish({1, 10, 5, {15, 12}, {15, 14}, false});

  snapshot.publish({2, 11, 5, {15, 12}, {15, 14}, false});
  EXPECT_FALSE(snapshot.view(0.5f).cameraCenter); // world changed and reused the entity ID
  snapshot.publish({2, 12, 6, {16, 12}, {16, 14}, false});
  EXPECT_FALSE(snapshot.view(0.5f).cameraCenter); // respawned with a new ID
  snapshot.publish({2, 14, 6, {17, 12}, {17, 14}, false});
  EXPECT_FALSE(snapshot.view(0.5f).cameraCenter); // a snapshot was omitted
  snapshot.publish({2, 15, 6, {18, 12}, {18, 14}, true});
  EXPECT_FALSE(snapshot.view(0.5f).cameraCenter); // teleport transition
  snapshot.publish({2, 16, 6, {60, 60}, {60, 62}, false});
  snapshot.publish({2, 17, 6, {61, 60}, {61, 62}, false});
  EXPECT_TRUE(snapshot.view(0.5f).cameraCenter);
  snapshot.publish({2, 18, 6, {20, 20}, {20, 22}, false});
  EXPECT_FALSE(snapshot.view(0.5f).cameraCenter); // unmarked position discontinuity
  snapshot.invalidate();
  EXPECT_FALSE(snapshot.valid());
}

TEST(RenderSnapshot, LocalEntityReusingAnIdStartsWithItsOwnPose) {
  RenderSnapshot snapshot;
  snapshot.world.geometry = WorldGeometry(100, 80);
  EntityDrawables drawables;
  drawables.entityId = 8;
  drawables.localPose = LocalEntityRenderPose{11, {99.75f, 12}, {}};
  snapshot.world.entityDrawables.append(std::move(drawables));

  auto& local = *snapshot.world.entityDrawables.front().localPose;
  snapshot.publish({1, 20, 5, {10, 10}, {10, 14}, false});
  local.position = {0.25f, 12};
  snapshot.publish({1, 21, 5, {10, 10}, {10, 14}, false});
  EXPECT_EQ(local.offsetToPrevious, Vec2F(-0.5f, 0));

  local.generation = 12;
  local.position = {0.75f, 12};
  snapshot.publish({1, 22, 5, {10, 10}, {10, 14}, false});
  EXPECT_EQ(local.offsetToPrevious, Vec2F());
}

TEST(RenderSnapshot, ChangingTheViewportResnapsTheWorldGrid) {
  WorldCamera camera;
  camera.setWorldGeometry(WorldGeometry(300, 150));
  camera.setScreenSize({1000, 600});
  camera.setCenterWorldPosition({100.0f, 50.0f}, true);
  auto tile = Vec2F(100.0f, 50.0f);
  EXPECT_EQ(camera.worldToScreen(tile), Vec2F(500.0f, 300.0f));

  // The same world coordinate must still land on whole pixels after an
  // odd-sized resize even when simulation hasn't moved the camera target.
  camera.setScreenSize({1001, 601});
  auto result = camera.worldToScreen(tile);
  EXPECT_EQ(result, Vec2F::round(result));
  EXPECT_EQ(camera.rawCenterWorldPosition(), Vec2F(100.0f, 50.0f));
}

TEST(RenderSnapshot, ResizingKeepsTheCameraInsideTheWorld) {
  WorldCamera camera;
  camera.setWorldGeometry(WorldGeometry(300, 150));
  camera.setScreenSize({800, 400});
  camera.setCenterWorldPosition({40.0f, 30.0f}, true);
  EXPECT_FLOAT_EQ(camera.worldScreenRect().yMin(), 5.0f);

  camera.setScreenSize({800, 640});
  EXPECT_FLOAT_EQ(camera.worldScreenRect().yMin(), 0.0f);
  EXPECT_EQ(camera.rawCenterWorldPosition(), Vec2F(40.0f, 30.0f));
}

TEST(RenderSnapshot, ImmediateZoomResnapsAndClampsTheFixedCamera) {
  WorldCamera camera;
  camera.setWorldGeometry(WorldGeometry(300, 150));
  camera.setScreenSize({1001, 601});
  camera.setCenterWorldPosition({100.08f, 1.0f}, true);

  camera.setPixelRatio(2.0f);
  EXPECT_EQ(camera.rawCenterWorldPosition(), Vec2F(100.08f, 1.0f));
  EXPECT_FLOAT_EQ(camera.worldScreenRect().yMin(), 0.0f);
  auto gridPoint = camera.worldToScreen({100.0f, 10.0f});
  EXPECT_EQ(gridPoint, Vec2F::round(gridPoint));
}

TEST(RenderSnapshot, ClippedTileRangeKeepsItsWorldCoordinates) {
  WorldRenderData data;
  data.geometry = WorldGeometry(0, 80);
  data.tileMinPosition = {10, 20};
  data.tiles.resize({3, 3});

  List<Vec2I> positions;
  TileDrawer::forEachRenderTile(data, RectI::withSize({9, 19}, {3, 3}),
    [&](Vec2I const& position, RenderTile const&) { positions.append(position); });

  EXPECT_EQ(positions.size(), 4u);
  EXPECT_TRUE(positions.contains({10, 20}));
  EXPECT_TRUE(positions.contains({10, 21}));
  EXPECT_TRUE(positions.contains({11, 20}));
  EXPECT_TRUE(positions.contains({11, 21}));
}

TEST(RenderSnapshot, TileRangeWrapsBackIntoTheSnapshot) {
  WorldRenderData data;
  data.geometry = WorldGeometry(100, 80);
  data.tileMinPosition = {98, 5};
  data.tiles.resize({4, 1});
  for (unsigned column = 0; column < 4; ++column)
    data.tiles(column, 0).foreground = 10 + column;

  List<Vec2I> positions;
  TileDrawer::forEachRenderTile(data, RectI::withSize({97, 5}, {6, 1}),
    [&](Vec2I const& position, RenderTile const& tile) {
      positions.append(position);
      EXPECT_EQ(tile.foreground, position.x() - 98 + 10);
    });

  EXPECT_EQ(positions, (List<Vec2I>{{98, 5}, {99, 5}, {100, 5}, {101, 5}}));
}

TEST(RenderSnapshot, TileRangeRepeatsTheSameTilesAcrossAWorldNarrowerThanTheView) {
  WorldRenderData data;
  data.geometry = WorldGeometry(3, 80);
  data.tileMinPosition = {0, 5};
  data.tiles.resize({5, 1});
  for (unsigned column = 0; column < 5; ++column)
    data.tiles(column, 0).foreground = 20 + column;

  List<Vec2I> positions;
  TileDrawer::forEachRenderTile(data, RectI::withSize({2, 5}, {5, 1}),
    [&](Vec2I const& position, RenderTile const& tile) {
      positions.append(position);
      EXPECT_EQ(tile.foreground, position.x() % 3 + 20);
    });

  EXPECT_EQ(positions, (List<Vec2I>{{2, 5}, {3, 5}, {4, 5}, {5, 5}, {6, 5}}));
}

TEST(RenderSnapshot, TileRegionHashesDistinguishWhereIdenticalTilesWereCaptured) {
  WorldRenderData data;
  data.geometry = WorldGeometry(100, 80);
  data.tileMinPosition = {98, 5};
  data.tiles.resize({1, 1});
  data.tiles(0, 0) = TileDrawer::DefaultRenderTile;
  data.tiles(0, 0).foreground = 10;
  data.tiles(0, 0).liquidLevel = 20;
  auto const range = RectI::withSize({97, 5}, {5, 1});

  auto terrain = TileDrawer::hashTileRegion(data, range, TileDrawer::TileHashData::Terrain);
  auto liquid = TileDrawer::hashTileRegion(data, range, TileDrawer::TileHashData::Liquid);
  data.tileMinPosition = {99, 5};
  EXPECT_NE(TileDrawer::hashTileRegion(data, range, TileDrawer::TileHashData::Terrain), terrain);
  EXPECT_NE(TileDrawer::hashTileRegion(data, range, TileDrawer::TileHashData::Liquid), liquid);

  data.tileMinPosition = {98, 5};
  data.geometry = WorldGeometry(120, 80);
  EXPECT_NE(TileDrawer::hashTileRegion(data, range, TileDrawer::TileHashData::Terrain), terrain);
}

TEST(RenderSnapshot, LiquidRegionHashIncludesCollisionForeground) {
  WorldRenderData data;
  data.geometry = WorldGeometry(100, 80);
  data.tileMinPosition = {98, 4};
  data.tiles.resize({3, 3});
  for (unsigned x = 0; x < 3; ++x) {
    for (unsigned y = 0; y < 3; ++y)
      data.tiles(x, y) = TileDrawer::DefaultRenderTile;
  }
  auto region = RectI::withSize({98, 4}, {3, 3});
  auto hash = TileDrawer::hashTileRegion(data, region, TileDrawer::TileHashData::Liquid);
  data.tiles(2, 0).background = 5;
  EXPECT_EQ(TileDrawer::hashTileRegion(data, region, TileDrawer::TileHashData::Liquid), hash);
  data.tiles(2, 0).foreground = 10;
  EXPECT_NE(TileDrawer::hashTileRegion(data, region, TileDrawer::TileHashData::Liquid), hash);
}

TEST(RenderSnapshot, WrappedChunksShareKeysWhenTheirBoundariesAlign) {
  EXPECT_EQ(TileDrawer::canonicalChunkIndex({-1, 5}, 16, 96), Vec2I(5, 5));
  EXPECT_EQ(TileDrawer::canonicalChunkIndex({11, 5}, 16, 96), Vec2I(5, 5));
  EXPECT_EQ(TileDrawer::canonicalChunkIndex({-1, 5}, 16, 3000), Vec2I(374, 5));
  EXPECT_EQ(TileDrawer::canonicalChunkIndex({749, 5}, 16, 3000), Vec2I(374, 5));
  EXPECT_EQ(TileDrawer::canonicalChunkIndex({-1, 5}, 16, 95), Vec2I(-1, 5));

  WorldRenderData data;
  data.geometry = WorldGeometry(96, 50);
  data.tileMinPosition = {78, 6};
  data.tiles.resize({20, 20});
  for (unsigned x = 0; x < 20; ++x) {
    for (unsigned y = 0; y < 20; ++y) {
      data.tiles(x, y) = TileDrawer::DefaultRenderTile;
      data.tiles(x, y).foreground = 2 + x;
    }
  }
  auto keyFor = [&](Vec2I index) {
    auto canonical = TileDrawer::canonicalChunkIndex(index, 16, data.geometry.width());
    auto input = RectI::withSize(canonical * 16, {16, 16}).padded(2);
    return TileDrawer::hashTileRegion(data, input, TileDrawer::TileHashData::Terrain);
  };
  EXPECT_EQ(keyFor({-1, 1}), keyFor({5, 1}));
  EXPECT_NE(keyFor({-1, 1}), keyFor({0, 1}));
}
