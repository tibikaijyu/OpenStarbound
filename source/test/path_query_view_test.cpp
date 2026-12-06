#include "gtest/gtest.h"

#include "StarLiquidsDatabase.hpp"
#include "StarPathQueryView.hpp"
#include "StarPathQueryRequest.hpp"
#include "StarPerformanceScheduler.hpp"
#include "StarPlatformerAStar.hpp"
#include "StarPlayerLog.hpp"
#include "StarTestUniverse.hpp"
#include "StarWorldClient.hpp"
#include "StarWorldLuaBindings.hpp"
#include "StarLuaConverters.hpp"

using namespace Star;

TEST(PathQueryView, SnapshotSearchMatchesLiveSearchAndRejectsChangedCells) {
  TestUniverse universe({100, 100});
  auto player = universe.mainPlayer();
  player->log()->setIntroComplete(true);
  for (unsigned i = 0; i < 600 && !player->inWorld(); ++i)
    universe.update();
  ASSERT_TRUE(player->inWorld());

  auto world = universe.worldClient();
  Vec2I center(world->geometry().width() / 3, world->geometry().height() / 3);
  auto bounds = RectI::withSize(center - Vec2I(10, 10), {20, 20});
  world->setClientWindow(bounds);

  NetTile air;
  air.foreground = EmptyMaterialId;
  air.collision = CollisionKind::None;
  auto initialize = make_shared<TileArrayUpdatePacket>();
  initialize->min = bounds.min();
  initialize->array.resize(Vec2S(bounds.size()), air);
  world->handleIncomingPackets({initialize});

  auto liquid = Root::singleton().liquidsDatabase()->liquidId("water");
  auto samplePos = center - Vec2I(3, 2);
  world->handleIncomingPackets({make_shared<TileLiquidUpdatePacket>(samplePos, LiquidNetUpdate{liquid, 127})});

  auto captured = PathQueryView::capture(*world, bounds);
  ASSERT_TRUE(captured);
  auto wet = RectF::withSize(Vec2F(samplePos) - Vec2F(0.5f, 0.25f), {1.8f, 1.5f});
  EXPECT_EQ(captured->liquidLevel(wet).liquid, world->liquidLevel(wet).liquid);
  EXPECT_EQ(captured->liquidLevel(wet).level, world->liquidLevel(wet).level);
  EXPECT_EQ(captured->gravity(Vec2F(center)), world->gravity(Vec2F(center)));
  EXPECT_TRUE(captured->matches(*world));
  EXPECT_THROW(captured->rectTileCollision(bounds.padded(1), DefaultCollisionSet), PathQueryExtentException);
  EXPECT_FALSE(PathQueryView::capture(*world, {-2, 1, 2, 4}));

  auto movement = ActorMovementParameters::sensibleDefaults();
  movement.gravityEnabled = false;
  PlatformerAStar::Parameters parameters{};
  parameters.maxDistance = 5;
  parameters.maxNodesToSearch = 96;
  Vec2F start = Vec2F(center);
  Vec2F end = start + Vec2F(3, 0);
  PlatformerAStar::PathFinder original(world.get(), start, end, movement, parameters);
  ASSERT_EQ(original.explore({}), Maybe<bool>(true));
  ASSERT_TRUE(original.result());
  auto const& expected = *original.result();
  ASSERT_FALSE(expected.empty());

  for (unsigned workers : {0u, 1u, 3u}) {
    PerformanceScheduler scheduler(workers);
    PerformanceScheduler::Request request{{world->worldEpoch(), 1, 1, 0, 0}, PerformanceScheduler::Kind::PathQuery,
        PerformanceScheduler::Priority::Visible, captured->retainedBytes() + 64 * 1024,
        [captured, start, end, movement, parameters](auto const&) -> std::any {
          PlatformerAStar::PathFinder candidate(captured, start, end, movement, parameters);
          candidate.explore({});
          return candidate.result();
        }};
    ASSERT_EQ(scheduler.submit(std::move(request)), PerformanceScheduler::Submission::Accepted);
    scheduler.stopAccepting();
    scheduler.drain();
    auto completions = scheduler.pollCompleted(PerformanceScheduler::Kind::PathQuery);
    ASSERT_EQ(completions.size(), 1u);
    ASSERT_EQ(completions.front().status, PerformanceScheduler::Status::Complete);
    auto const& path = std::any_cast<Maybe<PlatformerAStar::Path> const&>(completions.front().result);
    ASSERT_TRUE(path);
    ASSERT_EQ(path->size(), expected.size());
    for (size_t i = 0; i < path->size(); ++i) {
      auto const& actual = path->at(i);
      auto const& old = expected[i];
      EXPECT_EQ(actual.action, old.action);
      EXPECT_EQ(actual.cost, old.cost);
      EXPECT_EQ(actual.jumpVelocity, old.jumpVelocity);
      EXPECT_EQ(actual.source, old.source);
      EXPECT_EQ(actual.target, old.target);
    }
  }

  auto scheduler = make_shared<PerformanceScheduler>(3);
  auto abandoned = PathQueryRequest::prepare(scheduler, *world, start, end, movement, parameters, bounds);
  ASSERT_TRUE(abandoned);
  abandoned.reset();
  scheduler->drain();
  EXPECT_EQ(scheduler->usage().jobs, 0u);

  auto engine = LuaEngine::create();
  auto lua = engine->createContext();
  lua.setCallbacks("world", LuaBindings::makeWorldCallbacks(world.get()));
  lua.set("startPosition", start);
  lua.set("endPosition", end);
  lua.set("captureBounds", bounds);
  lua.set("movementParameters", movement.toJson());
  lua.load(R"LUA(
    local box = {-0.45, -0.85, 0.45, 0.85}
    local parameters = {maxDistance = 5, maxNodesToSearch = 96, maxFScore = 500,
      boundBox = box, standingBoundBox = box, droppingBoundBox = box}
    local ticket = assert(world.requestPlatformerPath(startPosition, endPosition, movementParameters, parameters, captureBounds))
    queryStatus, preparedPath = world.pollPlatformerPath(ticket, startPosition)
    livePath = world.findPlatformerPath(startPosition, endPosition, movementParameters, parameters)
    repeatedStatus = world.pollPlatformerPath(ticket, startPosition)
    local stale = assert(world.requestPlatformerPath(startPosition, endPosition, movementParameters, parameters, captureBounds))
    staleStatus = world.pollPlatformerPath(stale, endPosition)
  )LUA");
  EXPECT_EQ(lua.get<String>("queryStatus"), "complete");
  EXPECT_EQ(lua.get<Json>("preparedPath"), lua.get<Json>("livePath"));
  EXPECT_EQ(lua.get<String>("repeatedStatus"), "consumed");
  EXPECT_EQ(lua.get<String>("staleStatus"), "stale");

  world->handleIncomingPackets({make_shared<TileLiquidUpdatePacket>(samplePos, LiquidNetUpdate{liquid, 255})});
  EXPECT_FALSE(captured->matches(*world));
  auto obstruction = make_shared<TileUpdatePacket>();
  obstruction->position = center;
  obstruction->tile = air;
  obstruction->tile.collision = CollisionKind::Dynamic;
  world->handleIncomingPackets({obstruction});
  auto point = RectI::withSize(center, {1, 1});
  EXPECT_TRUE(world->rectTileCollision(point, {CollisionKind::Dynamic}));
  EXPECT_FALSE(captured->rectTileCollision(point, {CollisionKind::Dynamic}));
}
