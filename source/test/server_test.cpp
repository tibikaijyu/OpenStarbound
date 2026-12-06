#include "StarUniverseServer.hpp"
#include "StarBuffer.hpp"
#include "StarRoot.hpp"
#include "StarAssets.hpp"
#include "StarJsonExtra.hpp"

#include "gtest/gtest.h"

using namespace Star;

TEST(ServerTest, Run) {
  UniverseServer server(Root::singleton().toStoragePath("universe"));
  server.start();
  server.stop();
  server.join();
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
