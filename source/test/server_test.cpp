#include "StarUniverseServer.hpp"
#include "StarBuffer.hpp"
#include "StarRoot.hpp"
#include "StarAssets.hpp"
#include "StarJsonExtra.hpp"
#include "StarMaterialDatabase.hpp"

#include "gtest/gtest.h"

using namespace Star;

TEST(ServerTest, Run) {
  UniverseServer server(Root::singleton().toStoragePath("universe"));
  server.start();
  server.stop();
  server.join();
}

namespace {
class SaveFixtureGenerator : public WorldGeneratorFacade {
public:
  void generateSectorLevel(WorldStorage*, Sector const&, SectorGenerationLevel) override {}
  void sectorLoadLevelChanged(WorldStorage*, Sector const&, SectorLoadLevel) override {}
  void terraformSector(WorldStorage*, Sector const&) override {}
  void initEntity(WorldStorage*, EntityId, EntityPtr const&) override {}
  void destructEntity(WorldStorage*, EntityPtr const&) override {}
  bool entityKeepAlive(WorldStorage*, EntityPtr const&) const override { return false; }
  bool entityPersistent(WorldStorage*, EntityPtr const&) const override { return false; }
  RpcPromise<Vec2I> enqueuePlacement(List<BiomeItemDistribution>, Maybe<DungeonId>) override {
    return RpcPromise<Vec2I>::createFailed("Unused in this fixture");
  }
};

class SaveFixtureDevice : public Buffer {
public:
  void sync() override {
    if (failNextSync) {
      failNextSync = false;
      throw IOException("Injected failure before publishing the new DB root");
    }
  }

  bool failNextSync = false;
};
}

TEST(ServerTest, PreparedTileSaveChecksTheBytesBeforeCommit) {
  auto generator = make_shared<SaveFixtureGenerator>();
  auto device = make_shared<Buffer>();
  auto& root = Root::singleton();
  auto dirt = root.materialDatabase()->materialId("dirt");
  auto cobblestone = root.materialDatabase()->materialId("cobblestone");
  ASSERT_NE(dirt, cobblestone);
  auto scheduler = root.performanceScheduler();
  if (!scheduler->workerCount())
    GTEST_SKIP() << "Stage this test with performance.cpu.workers greater than zero";

  WorldStorage storage(Vec2U(64, 64), device, generator);
  storage.loadSector({0, 0});
  auto tile = storage.tileArray()->modifyTile({4, 4});
  ASSERT_TRUE(tile);
  auto expectSaved = [&](MaterialId material) {
    auto committed = make_shared<Buffer>(device->data());
    WorldStorage reopened(committed, generator);
    reopened.loadSector({0, 0});
    EXPECT_EQ(reopened.tileArray()->tile({4, 4}).foreground, material);
  };

  auto const priorJobs = scheduler->usage().jobs;
  tile->foreground = dirt;
  storage.prepareSaveCompression();
  EXPECT_EQ(scheduler->usage().jobs, priorJobs + 1);
  scheduler->drain();
  tile->foreground = cobblestone;
  storage.sync();
  EXPECT_EQ(scheduler->usage().jobs, priorJobs);
  expectSaved(cobblestone);

  tile->foreground = dirt;
  storage.prepareSaveCompression();
  EXPECT_EQ(scheduler->usage().jobs, priorJobs + 1);
  scheduler->drain();
  storage.sync();
  EXPECT_EQ(scheduler->usage().jobs, priorJobs);
  expectSaved(dirt);

  // Retired blocks become reusable in the following transaction, so repeatedly
  // replacing the same small sector does not append a checkpoint each time.
  auto sizeBeforeRepeats = device->dataSize();
  for (int count = 0; count < 24; ++count) {
    tile->foreground = count % 2 ? dirt : cobblestone;
    storage.sync();
  }
  EXPECT_LE(device->dataSize(), sizeBeforeRepeats + 4 * 2048);
  expectSaved(dirt);
}

TEST(ServerTest, FailedPreparedSaveLeavesThePreviousCommitReadable) {
  auto generator = make_shared<SaveFixtureGenerator>();
  auto device = make_shared<SaveFixtureDevice>();
  auto& root = Root::singleton();
  auto scheduler = root.performanceScheduler();
  if (!scheduler->workerCount())
    GTEST_SKIP() << "Stage this test with performance.cpu.workers greater than zero";

  auto dirt = root.materialDatabase()->materialId("dirt");
  auto cobblestone = root.materialDatabase()->materialId("cobblestone");
  ASSERT_NE(dirt, cobblestone);
  WorldStorage storage(Vec2U(64, 64), device, generator);
  storage.loadSector({0, 0});
  auto tile = storage.tileArray()->modifyTile({4, 4});
  ASSERT_TRUE(tile);
  tile->foreground = dirt;
  storage.sync();

  tile->foreground = cobblestone;
  auto before = scheduler->usage().jobs;
  storage.prepareSaveCompression();
  ASSERT_EQ(scheduler->usage().jobs, before + 1);
  scheduler->drain();
  device->failNextSync = true;
  EXPECT_THROW(storage.sync(), WorldStorageException);
  EXPECT_EQ(scheduler->usage().jobs, before);

  WorldStorage recovered(make_shared<Buffer>(device->data()), generator);
  recovered.loadSector({0, 0});
  EXPECT_EQ(recovered.tileArray()->tile({4, 4}).foreground, dirt);
}

namespace Star {

class UniverseServerWorldMessageTest : public testing::Test {
protected:
  void createStoppedWorld(UniverseServer& server, WorldId const& id) {
    auto world = make_shared<WorldServer>(Vec2U(64, 64), make_shared<Buffer>());
    auto stopped = make_shared<WorldServerThread>(world, id);
    WorkerPool pool("World message test", 1);
    auto ready = pool.addProducer<WorldServerThreadPtr>([stopped] { return stopped; });
    pool.finish();
    server.m_worlds.add(id, UniverseServer::WorldServerPromise(std::move(ready)));
  }

  void processMessages(UniverseServer& server) {
    server.handleWorldMessages();
  }

  void addFailedWorld(UniverseServer& server, WorldId const& id) {
    server.m_worlds.add(id, {});
  }

  void useBoundedStarts(UniverseServer& server) {
    server.m_boundedWorldStarts = true;
  }

  void addPendingWorld(UniverseServer& server, WorldId id) {
    auto result = RpcPromise<WorldChunks>::createPair();
    server.m_worlds.add(std::move(id), UniverseServer::WorldServerPromise(
        [](WorldChunks) -> WorkerPoolPromise<WorldServerThreadPtr> { throw StarException("The fixture never resolves this RPC"); },
        std::move(result.first)));
  }

  bool worldStartAvailable(UniverseServer const& server) {
    return server.worldStartCapacityAvailable();
  }

  bool deferWorldStart(UniverseServer& server, WorldId const& id) {
    return !server.triggerWorldCreation(id) && !server.m_worlds.contains(id);
  }

  void removePendingWorld(UniverseServer& server, WorldId const& id) {
    server.m_worlds.remove(id);
  }
};

TEST_F(UniverseServerWorldMessageTest, StoppedWorldFailsBothMessagesAndContinues) {
  UniverseServer server(Root::singleton().toStoragePath("universe-world-message-test"));
  WorldId stopped = CustomWorldId(String("phase1-a-stopped"));
  WorldId missing = CustomWorldId(String("phase1-z-missing"));
  createStoppedWorld(server, stopped);
  addFailedWorld(server, missing);
  auto first = server.sendWorldMessage(stopped, "first");
  auto second = server.sendWorldMessage(stopped, "second");
  auto other = server.sendWorldMessage(missing, "other");

  processMessages(server);
  EXPECT_EQ(first.error(), Maybe<String>("World is not running"));
  EXPECT_EQ(second.error(), Maybe<String>("World is not running"));
  EXPECT_EQ(other.error(), Maybe<String>("Error creating world"));
  processMessages(server);
}

TEST_F(UniverseServerWorldMessageTest, FullWorldPreparationDefersNewWork) {
  UniverseServer server(Root::singleton().toStoragePath("universe-world-preparation-test"));
  useBoundedStarts(server);
  auto initial = WorldId(CustomWorldId(String("preparation-initial")));
  addPendingWorld(server, initial);
  for (int index = 1; index < 16; ++index)
    addPendingWorld(server, CustomWorldId(strf("preparation-{}", index)));
  EXPECT_FALSE(worldStartAvailable(server));
  EXPECT_TRUE(deferWorldStart(server, CustomWorldId(String("preparation-deferred"))));
  removePendingWorld(server, initial);
  EXPECT_TRUE(worldStartAvailable(server));
}

class WorldServerFidelityTest : public testing::Test {
protected:
  void compareTiming(WorldServer& world, Json const& timingConfig) {
    std::array<char const*, size_t(WorldServer::StepTiming::Count)> names = {"wiringUpdate", "liquidUpdate",
        "fallingBlocksUpdate", "blockDamageUpdate", "worldStorageTick", "worldStorageGenerate", "environmentUpdate"};
    for (unsigned tick = 0; tick < 240; ++tick) {
      world.m_currentStep = tick;
      for (size_t index = 0; index < names.size(); ++index) {
        auto timing = jsonToVec2U(timingConfig.get(names[index]));
        Maybe<unsigned> expected;
        if ((tick + timing[1]) % timing[0] == 0)
          expected = timing[0];
        EXPECT_EQ(world.shouldRunThisStep(WorldServer::StepTiming(index)), expected) << names[index] << ' ' << tick;
      }
    }
  }
};

TEST_F(WorldServerFidelityTest, ChangingFidelityChangesStepCadence) {
  WorldServer world(Vec2U(64, 64), make_shared<Buffer>());
  auto settings = Root::singleton().assets()->json("/worldserver.config:fidelitySettings");
  for (auto level : {WorldServerFidelity::High, WorldServerFidelity::Low, WorldServerFidelity::High}) {
    world.setFidelity(level);
    EXPECT_EQ(world.fidelity(), level);
    compareTiming(world, settings.get(WorldServerFidelityNames.getRight(level)));
  }
}

}
