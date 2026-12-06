#include "StarAssets.hpp"
#include "StarClientContext.hpp"
#include "StarConfiguration.hpp"
#include "StarFile.hpp"
#include "StarItemDrop.hpp"
#include "StarPerformanceTelemetry.hpp"
#include "StarPlayerLog.hpp"
#include "StarQuestManager.hpp"
#include "StarQuests.hpp"
#include "StarTestUniverse.hpp"

#include "gtest/gtest.h"

using namespace Star;

TEST(PerformanceQuestFixture, ExportBaseCheckpoint) {
  auto& root = Root::singleton();
  if (!root.configuration()->get("performanceExportBaseCheckpoint", false).toBool())
    GTEST_SKIP() << "Stage a disposable M0 test run with base checkpoint export enabled";
  auto output = root.toStoragePath("phase0-base-checkpoint");
  ASSERT_FALSE(File::exists(output)) << "Use a fresh test storage";
  TestUniverse universe(Vec2U(100, 100), output);
  auto player = universe.mainPlayer();
  player->setName("Phase 0 benchmark");
  player->log()->setIntroComplete(true);
  for (unsigned i = 0; i < 1200 && universe.currentPlayerWorld().empty(); ++i)
    universe.update();
  ASSERT_FALSE(universe.currentPlayerWorld().empty());
  universe.update(60);
}

TEST(PerformanceQuestFixture, SaveCheckpoint) {
  auto& root = Root::singleton();
  auto assets = root.assets();
  if (!assets->assetExists("/perf_fixture/counts.config"))
    GTEST_SKIP() << "Load the M1 quest fixture in a disposable test storage";

  auto counts = assets->json("/perf_fixture/counts.config");
  auto history = counts.getUInt("history");
  auto active = counts.getUInt("active");
  ASSERT_LE(history, 5000u);
  ASSERT_LE(active, 100u);
  auto output = root.toStoragePath("phase0-quest-checkpoint");
  ASSERT_FALSE(File::exists(output)) << "Use a fresh test storage";
  auto universe = make_unique<TestUniverse>(Vec2U(100, 100), output);
  auto player = universe->mainPlayer();
  player->setName("Phase 0 benchmark");

  auto ready = [&] { return player->getGenericProperty("openStarboundPerformanceFixtureReady", false).toBool(); };
  for (unsigned i = 0; i < 1200 + history + active && !ready(); ++i)
    universe->update();
  ASSERT_TRUE(ready());

  unsigned completed = 0;
  unsigned running = 0;
  for (auto const& entry : player->questManager()->quests()) {
    if (!entry.first.beginsWith("openstarbound-perf-"))
      continue;
    if (entry.first.beginsWith("openstarbound-perf-history-")) {
      EXPECT_EQ(entry.second->state(), QuestState::Complete);
      ++completed;
    } else if (entry.first.beginsWith("openstarbound-perf-active-")) {
      EXPECT_EQ(entry.second->state(), QuestState::Active);
      ++running;
    }
  }
  EXPECT_EQ(completed, history);
  EXPECT_EQ(running, active);

  if (root.configuration()->get("performanceTelemetry", false).toBool()) {
    auto capture = std::filesystem::u8path(root.toStoragePath("performance").utf8());
    ASSERT_TRUE(PerformanceTelemetry::start(capture));
    auto quests = player->questManager();
    auto markerItem = ItemDrop::createRandomizedDrop(ItemDescriptor("dirtmaterial"), Vec2F());
    auto otherItem = ItemDrop::createRandomizedDrop(ItemDescriptor("cobblestonematerial"), Vec2F());
    bool markers = counts.getBool("markers", false) && active > 0;
    for (unsigned i = 0; i < 600; ++i) {
      universe->update();
      bool hasMarker;
      bool hasOtherMarker;
      {
        PerformanceTelemetry::Scope scope("cpu.quest.fixture_marker_queries");
        hasMarker = static_cast<bool>(quests->getQuestIndicator(markerItem));
        hasOtherMarker = static_cast<bool>(quests->getQuestIndicator(otherItem));
      }
      EXPECT_EQ(hasMarker, markers);
      EXPECT_FALSE(hasOtherMarker);
    }
    universe.reset();
    EXPECT_TRUE(PerformanceTelemetry::finish());
  }
}

TEST(PerformanceQuestFixture, QuestLifecycle) {
  auto& root = Root::singleton();
  if (!root.assets()->assetExists("/perf_fixture/offer.questtemplate"))
    GTEST_SKIP() << "Load the M1 offer fixture";
  TestUniverse universe(Vec2U(100, 100));
  auto player = universe.mainPlayer();
  player->log()->setIntroComplete(true);
  for (unsigned i = 0; i < 1200 && !player->inWorld(); ++i)
    universe.update();
  ASSERT_TRUE(player->inWorld());
  auto quests = player->questManager();
  String id = "openstarbound-perf-lifecycle";
  QuestArcDescriptor arc = QuestArcDescriptor::fromJson(JsonObject{
      {"questId", id}, {"templateId", "openstarbound-perf-offer"}, {"parameters", JsonObject{}}, {"seed", 1}});
  auto markerItem = ItemDrop::createRandomizedDrop(ItemDescriptor("cobblestonematerial"), Vec2F());

  ASSERT_TRUE(quests->canStart(arc));
  auto first = make_shared<Quest>(arc, 0, player.get());
  quests->offer(first);
  EXPECT_EQ(first->state(), QuestState::Offer);
  EXPECT_FALSE(quests->getQuestIndicator(markerItem));
  first->start();
  EXPECT_EQ(first->state(), QuestState::Active);
  quests->setAsTracked(id);
  EXPECT_TRUE(quests->isTracked(id));
  EXPECT_TRUE(quests->getQuestIndicator(markerItem));
  first->fail();
  EXPECT_EQ(first->state(), QuestState::Failed);
  EXPECT_FALSE(quests->getQuestIndicator(markerItem));

  ASSERT_TRUE(quests->canStart(arc));
  auto retry = make_shared<Quest>(arc, 0, player.get());
  quests->offer(retry);
  EXPECT_EQ(retry->state(), QuestState::Offer);
  retry->start();
  ASSERT_TRUE(quests->getQuestIndicator(markerItem));
  retry->complete();
  EXPECT_TRUE(quests->hasCompleted(id));
  EXPECT_FALSE(quests->getQuestIndicator(markerItem));
  EXPECT_FALSE(quests->canStart(arc));
}

TEST(PerformanceQuestFixture, QuestIndexTracksLiveState) {
  auto& root = Root::singleton();
  if (!root.assets()->assetExists("/perf_fixture/index-visible.questtemplate"))
    GTEST_SKIP() << "Generate the M1 fixture with --index-tests";
  TestUniverse universe(Vec2U(100, 100));
  auto player = universe.mainPlayer();
  player->log()->setIntroComplete(true);
  for (unsigned i = 0; i < 1200 && !player->inWorld(); ++i)
    universe.update();
  ASSERT_TRUE(player->inWorld());
  auto quests = player->questManager();
  auto makeQuest = [&](String id, String name) {
    auto arc = QuestArcDescriptor::fromJson(JsonObject{{"questId", id},
        {"templateId", "openstarbound-perf-" + name}, {"parameters", JsonObject{}}, {"seed", 1}});
    return make_shared<Quest>(arc, 0, player.get());
  };

  auto visible = makeQuest("phase1-visible", "index-visible");
  auto hidden = makeQuest("phase1-hidden", "index-hidden");
  quests->offer(visible);
  quests->offer(hidden);
  EXPECT_TRUE(quests->listActiveQuests().contains(visible));
  EXPECT_FALSE(quests->listActiveQuests().contains(hidden));

  auto item = ItemDrop::createRandomizedDrop(ItemDescriptor("cobblestonematerial"), Vec2F());
  EXPECT_TRUE(quests->getQuestIndicator(item));
  visible->callScript("setMarker", {false});
  hidden->callScript("setMarker", {false});
  EXPECT_FALSE(quests->getQuestIndicator(item));
  visible->callScript("setMarker", {true});
  EXPECT_TRUE(quests->getQuestIndicator(item));

  visible->setServerUuid(Uuid());
  ASSERT_TRUE(visible->serverUuid() != player->clientContext()->serverUuid());
  EXPECT_FALSE(quests->listActiveQuests().contains(visible));
  visible->setServerUuid(player->clientContext()->serverUuid());
  EXPECT_TRUE(quests->listActiveQuests().contains(visible));

  visible->setWorldId(universe.currentPlayerWorld());
  quests->setAsTracked({});
  universe.update();
  ASSERT_TRUE(quests->currentQuest());
  EXPECT_EQ(*quests->currentQuest(), visible);
  visible->setWorldId({});
  universe.update();
  EXPECT_NE(quests->currentQuest(), Maybe<QuestPtr>(visible));

  List<String> messageOrder;
  for (auto const& entry : quests->quests()) {
    if (entry.second == visible || entry.second == hidden)
      messageOrder.append(entry.first);
  }
  auto response = quests->receiveMessage("phase1-index", true);
  ASSERT_TRUE(response && response->is<Json>());
  EXPECT_EQ(response->get<Json>().toString(), messageOrder.first());
  EXPECT_TRUE(player->getGenericProperty("phase1-message-phase1-visible", false).toBool());
  EXPECT_TRUE(player->getGenericProperty("phase1-message-phase1-hidden", false).toBool());

  auto moneyBefore = player->currency("money");
  auto rewardItem = ItemDescriptor("dirtmaterial", 1);
  auto itemsBefore = player->hasCountOfItem(rewardItem);
  hidden->fail();
  ASSERT_EQ(quests->getFirstFailableQuest(), Maybe<QuestPtr>(hidden));
  EXPECT_TRUE(player->getGenericProperty("phase1-failed-phase1-hidden", false).toBool());
  EXPECT_EQ(player->currency("money"), moneyBefore);
  EXPECT_EQ(player->hasCountOfItem(rewardItem), itemsBefore);
  hidden->setDialogShown();
  EXPECT_FALSE(quests->getFirstFailableQuest());
  universe.update();
  EXPECT_FALSE(quests->hasQuest(hidden->questId()));

  visible->complete();
  ASSERT_EQ(quests->getFirstCompletableQuest(), Maybe<QuestPtr>(visible));
  EXPECT_TRUE(player->getGenericProperty("phase1-complete-phase1-visible", false).toBool());
  EXPECT_EQ(player->currency("money"), moneyBefore + 7);
  EXPECT_EQ(player->hasCountOfItem(rewardItem), itemsBefore + 3);
  auto saved = quests->diskStore();
  QuestManager restored(player.get());
  restored.diskLoad(saved);
  auto restoredQuest = restored.getQuest(visible->questId());
  EXPECT_EQ(restoredQuest->state(), QuestState::Complete);
  EXPECT_EQ(restored.getFirstCompletableQuest(), Maybe<QuestPtr>(restoredQuest));
  restoredQuest->setDialogShown();
  EXPECT_FALSE(restored.getFirstCompletableQuest());
  visible->setDialogShown();
  universe.update();
  EXPECT_FALSE(quests->hasQuest(visible->questId()));
}

TEST(PerformanceQuestFixture, QuestMessageSnapshotSurvivesNestedOffer) {
  auto& root = Root::singleton();
  if (!root.assets()->assetExists("/perf_fixture/index-immediate.questtemplate"))
    GTEST_SKIP() << "Generate the M1 fixture with --index-tests";
  TestUniverse universe(Vec2U(100, 100));
  auto player = universe.mainPlayer();
  player->log()->setIntroComplete(true);
  for (unsigned i = 0; i < 1200 && !player->inWorld(); ++i)
    universe.update();
  ASSERT_TRUE(player->inWorld());
  auto quests = player->questManager();
  StringList existingIds{"phase1-dispatch-a", "phase1-dispatch-b"};
  for (auto const& id : existingIds) {
    auto arc = QuestArcDescriptor::fromJson(JsonObject{{"questId", id},
        {"templateId", "openstarbound-perf-index-visible"}, {"parameters", JsonObject{}}, {"seed", 1}});
    quests->offer(make_shared<Quest>(arc, 0, player.get()));
  }
  StringList messageOrder;
  for (auto const& entry : quests->quests()) {
    if (existingIds.contains(entry.first))
      messageOrder.append(entry.first);
  }
  ASSERT_EQ(messageOrder.size(), existingIds.size());

  // Completing a main quest from a nested callback queries the updated index.
  // The outer broadcast continues over the quests it started with.
  String addedId = "phase1-added-during-dispatch";
  String completedId = "phase1-complete-during-dispatch";
  auto deliveries = [&player](String const& id) {
    return player->getGenericProperty("phase1-grow-" + id, 0).toInt();
  };
  auto firstBroadcast = quests->receiveMessage("phase1-index-grow", true);
  ASSERT_TRUE(firstBroadcast && firstBroadcast->is<Json>());
  EXPECT_EQ(firstBroadcast->get<Json>().toString(), messageOrder.first());
  for (auto const& id : existingIds)
    EXPECT_EQ(deliveries(id), 1);
  EXPECT_EQ(deliveries(addedId), 0);
  ASSERT_TRUE(quests->isActive(addedId));
  ASSERT_TRUE(quests->hasCompleted(completedId));
  EXPECT_FALSE(quests->isTracked(completedId));

  quests->receiveMessage("phase1-index-grow", true);
  for (auto const& id : existingIds)
    EXPECT_EQ(deliveries(id), 2);
  EXPECT_EQ(deliveries(addedId), 1);
  EXPECT_EQ(deliveries(completedId), 0);
}
