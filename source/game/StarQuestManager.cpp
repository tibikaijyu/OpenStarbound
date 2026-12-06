#include "StarQuestManager.hpp"
#include "StarPerformanceTelemetry.hpp"
#include "StarRoot.hpp"
#include "StarPlayer.hpp"
#include "StarPlayerInventory.hpp"
#include "StarAssets.hpp"
#include "StarItemDatabase.hpp"
#include "StarRandom.hpp"
#include "StarJsonExtra.hpp"
#include "StarTime.hpp"
#include "StarClientContext.hpp"
#include "StarUniverseClient.hpp"

namespace Star {

QuestManager::QuestManager(Player* player) {
  m_player = player;
  m_world = nullptr;
  m_trackOnWorldQuests = false;
}

QuestTemplatePtr getTemplate(String const& templateId) {
  return Root::singleton().questTemplateDatabase()->questTemplate(templateId);
}

StringMap<QuestPtr> readQuests(Json const& json) {
  auto versioningDatabase = Root::singleton().versioningDatabase();
  auto questTemplateDatabase = Root::singleton().questTemplateDatabase();

  auto validateArc = [questTemplateDatabase](QuestArcDescriptor const& arc) {
      for (auto quest : arc.quests) {
        if (!questTemplateDatabase->questTemplate(quest.templateId))
          return false;
      }
      return true;
    };

  StringMap<QuestPtr> result;
  for (auto const& questPair : json.iterateObject()) {
    // don't load the quest unless all quests in the arc exist
    Json diskStore = versioningDatabase->loadVersionedJson(VersionedJson::fromJson(questPair.second), "Quest");
    auto questArc = QuestArcDescriptor::diskLoad(diskStore.get("arc"));
    if (validateArc(questArc))
      result[questPair.first] = make_shared<Quest>(questPair.second);
  }
  return result;
}

void QuestManager::diskLoad(Json const& quests) {
  m_quests = readQuests(quests.get("quests", JsonObject{}));
  for (auto const& entry : m_quests)
    entry.second->m_indexRevisions = m_indexRevisions;
  ++m_indexRevisions->membership;
  ++m_indexRevisions->activeLog;
  m_trackedQuestId = quests.optString("currentQuest");
}

Json QuestManager::diskStore() {
  auto questPtrToJson = [](QuestPtr const& quest) { return quest->diskStore(); };

  return JsonObject{
      {"quests", jsonFromMapV<StringMap<QuestPtr>>(m_quests, questPtrToJson)},
      {"currentQuest", jsonFromMaybe(m_trackedQuestId)}
    };
}

void QuestManager::setUniverseClient(UniverseClient* client) {
  m_client = client;
}

void QuestManager::init(World* world) {
  m_world = world;
  for (auto& quest : m_quests.values()) {
    if (!questValidOnServer(quest))
      continue;
    quest->init(m_player, world, m_client);
  }
  m_trackOnWorldQuests = true;

  // untrack tracked quest if it's not cross-server, and we're on a different server
  if (auto tracked = m_trackedQuestId) {
    if (auto maybeQuest = m_quests.maybe(*tracked)) {
      auto quest = *maybeQuest;
      if (quest->hideCrossServer() && quest->serverUuid() && *quest->serverUuid() != m_player->clientContext()->serverUuid())
        m_trackedQuestId = {};
    }
  }
}

void QuestManager::uninit() {
  m_quests.values().exec([](QuestPtr const& quest) { quest->uninit(); });
  m_world = nullptr;
}

bool QuestManager::canStart(QuestArcDescriptor const& questArc) const {
  if (questArc.quests.size() == 0)
    return false;

  for (auto questDesc : questArc.quests) {
    auto questTemplate = getTemplate(questDesc.templateId);
    if (!questTemplate)
      return false;
    if (auto quest = m_quests.maybe(questDesc.questId))
      if ((*quest)->state() != QuestState::Failed)
        return false;
    for (auto const& prerequisiteQuestId : questTemplate->prerequisiteQuests) {
      if (!hasCompleted(prerequisiteQuestId))
        return false;
    }
    for (auto item : questTemplate->requiredItems)
      if (!m_player->inventory()->hasItem(item))
        return false;
    if (questTemplate->requiredShipLevel) {
      if (m_player->shipUpgrades().shipLevel < *questTemplate->requiredShipLevel)
        return false;
    }
  }

  return true;
}

void QuestManager::offer(QuestPtr const& quest) {
  m_quests[quest->questId()] = quest;
  quest->m_indexRevisions = m_indexRevisions;
  ++m_indexRevisions->membership;
  ++m_indexRevisions->activeLog;
  quest->init(m_player, m_world, m_client);
  quest->offer();
}

QuestManager::QuestIndex const& QuestManager::questIndex() const {
  if (m_index && m_index->revision == m_indexRevisions->membership)
    return *m_index;

  PerformanceTelemetry::Scope trace("cpu.quest.index.rebuild");
  QuestIndex result{};
  result.revision = m_indexRevisions->membership;
  for (auto const& entry : m_quests) {
    auto const& quest = entry.second;
    auto state = quest->state();
    bool finished = state == QuestState::Complete || state == QuestState::Failed;
    if (state == QuestState::New || (finished && quest->ephemeral() && !quest->showDialog()))
      result.expired.emplace_back(entry.first, quest);

    if (state == QuestState::Offer)
      result.offers.append(quest);
    if (state == QuestState::Active)
      result.active.append(quest);
    if (state == QuestState::Complete && quest->showDialog())
      result.completeDialogs.append(quest);
    if (state == QuestState::Failed && quest->showDialog())
      result.failedDialogs.append(quest);

    // A state transition invokes Lua before it finishes tearing down the VM.
    if (quest->m_inited || state == QuestState::Offer || state == QuestState::Active)
      result.scriptQuests.append(quest);
  }
  m_index = std::move(result);
  return *m_index;
}

StringMap<QuestPtr> QuestManager::quests() const {
  return m_quests;
}

StringMap<QuestPtr> QuestManager::serverQuests() const {
  StringMap<QuestPtr> filtered;
  for (auto& pair : m_quests) {
    QuestPtr q = pair.second;
    if (!questValidOnServer(q))
      continue;
    filtered.insert(pair.first, q);
  }
  return filtered;
}

QuestPtr QuestManager::getQuest(String const& questId) const {
  return m_quests.get(questId);
}

bool QuestManager::hasQuest(String const& questId) const {
  return m_quests.contains(questId);
}

bool QuestManager::hasAcceptedQuest(String const& questId) const {
  return m_quests.contains(questId) && m_quests.get(questId)->state() != QuestState::New && m_quests.get(questId)->state() != QuestState::Offer;
}

bool QuestManager::isActive(String const& questId) const {
  return m_quests.contains(questId) && m_quests.get(questId)->state() == QuestState::Active;
}

bool QuestManager::isCurrent(String const& questId) const {
  return m_onWorldQuestId.orMaybe(m_trackedQuestId) == questId;
}

bool QuestManager::isTracked(String const& questId) const {
  return m_trackedQuestId == questId;
}

void QuestManager::setAsTracked(Maybe<String> const& questId) {
  if (questId && isActive(*questId)) {
    m_trackedQuestId = questId;
    if (m_onWorldQuestId) {
      // stop auto tracking quests on this world
      m_onWorldQuestId = {};
      m_trackOnWorldQuests = false;
    }
  } else {
    m_trackedQuestId = {};
    m_trackOnWorldQuests = true;
  }
}

void QuestManager::markAsRead(String const& questId) {
  if (!m_quests.contains(questId))
    return;

  getQuest(questId)->markAsRead();
}

bool QuestManager::hasCompleted(String const& questId) const {
  if (auto quest = m_quests.maybe(questId))
    if ((*quest)->state() == QuestState::Complete)
      return true;
  return false;
}

bool QuestManager::canTurnIn(String const& questId) const {
  if (auto quest = m_quests.maybe(questId))
    if ((*quest)->state() == QuestState::Active && (*quest)->canTurnIn())
      return true;
  return false;
}

Maybe<QuestPtr> QuestManager::getFirstNewQuest() {
  for (auto const& quest : questIndex().offers) {
    if (questValidOnServer(quest))
      return quest;
  }
  return {};
}

Maybe<QuestPtr> QuestManager::getFirstCompletableQuest() {
  for (auto const& quest : questIndex().completeDialogs) {
    if (questValidOnServer(quest))
      return quest;
  }
  return {};
}

Maybe<QuestPtr> QuestManager::getFirstFailableQuest() {
  for (auto const& quest : questIndex().failedDialogs) {
    if (questValidOnServer(quest))
      return quest;
  }
  return {};
}

Maybe<QuestPtr> QuestManager::getFirstMainQuest() {
  for (auto const& quest : questIndex().active) {
    if (questValidOnServer(quest) && quest->mainQuest())
      return quest;
  }
  return {};
}

void sortQuests(List<QuestPtr>& quests) {
  std::sort(quests.begin(),
      quests.end(),
      [](QuestPtr const& left, QuestPtr const& right) -> bool {
        int64_t leftUpdated = left->lastUpdatedOn();
        int64_t rightUpdated = right->lastUpdatedOn();
        String leftQuestId = left->templateId();
        String rightQuestId = right->templateId();
        return std::tie(leftUpdated, leftQuestId) < std::tie(rightUpdated, rightQuestId);
      });
}

QuestManager::ActiveQuestLog const& QuestManager::activeQuestLog() const {
  auto clientContext = m_player->clientContext();
  Maybe<Uuid> serverUuid;
  if (clientContext)
    serverUuid = clientContext->serverUuid();
  if (m_activeQuestLog && m_activeQuestLog->revision == m_indexRevisions->activeLog
      && m_activeQuestLog->serverUuid == serverUuid)
    return *m_activeQuestLog;

  PerformanceTelemetry::Scope trace("cpu.quest.active_log.rebuild");
  ActiveQuestLog result{};
  result.revision = m_indexRevisions->activeLog;
  result.serverUuid = serverUuid;
  // Preserve journal ordering when quests share both the timestamp and template.
  for (auto const& entry : serverQuests()) {
    auto const& quest = entry.second;
    if (quest->state() == QuestState::Active && quest->showInLog())
      result.quests.append(quest);
  }
  sortQuests(result.quests);
  for (auto const& quest : result.quests) {
    if (auto worldId = quest->worldId())
      result.lastQuestByWorld.set(*worldId, quest);
  }
  m_activeQuestLog = std::move(result);
  return *m_activeQuestLog;
}

List<QuestPtr> QuestManager::listActiveQuests() const {
  return activeQuestLog().quests;
}

List<QuestPtr> QuestManager::listCompletedQuests() const {
  List<QuestPtr> result = serverQuests().values();
  result.filter([](QuestPtr quest) {
      return quest->state() == QuestState::Complete && quest->showInLog();
    });
  sortQuests(result);
  return result;
}

List<QuestPtr> QuestManager::listFailedQuests() const {
  List<QuestPtr> result = serverQuests().values();
  result.filter([](QuestPtr quest) {
      return quest->state() == QuestState::Failed && quest->showInLog();
    });
  sortQuests(result);
  return result;
}

Maybe<String> QuestManager::currentQuestId() const {
  return m_trackedQuestId;
}

Maybe<QuestPtr> QuestManager::currentQuest() const {
  auto questId = m_onWorldQuestId.orMaybe(m_trackedQuestId);
  if (questId && isActive(*questId)) {
    auto current = getQuest(*questId);
    if (current->showInLog())
      return current;
  }
  return {};
}

Maybe<String> QuestManager::trackedQuestId() const {
  return m_trackedQuestId;
}

Maybe<QuestPtr> QuestManager::trackedQuest() const {
  if (m_trackedQuestId && isActive(*m_trackedQuestId)) {
    auto current = getQuest(*m_trackedQuestId);
    if (current->showInLog())
      return current;
  }
  return {};
}

Maybe<QuestIndicator> QuestManager::getQuestIndicator(EntityPtr const& entity) const {
  Maybe<String> indicatorType;
  Vec2F indicatorPos = entity->position() + Vec2F(0, 2.75);
  auto questGiver = as<InteractiveEntity>(entity);

  if (questGiver) {
    if (!indicatorType) {
      for (auto& questId : questGiver->turnInQuests()) {
        if (!isActive(questId))
          continue;
        auto quest = getQuest(questId);
        if (quest->canTurnIn()) {
          indicatorType = quest->questReceiverIndicator();
          break;
        }
      }
    }

    if (!indicatorType) {
      auto questTemplateDatabase = Root::singleton().questTemplateDatabase();
      for (auto& questArc : questGiver->offeredQuests()) {
        if (canStart(questArc) && questArc.quests.size() > 0) {
          auto& questDesc = questArc.quests[0];
          auto questTemplate = questTemplateDatabase->questTemplate(questDesc.templateId);
          indicatorType = questTemplate->questGiverIndicator;
          break;
        }
      }
    }
  }

  if (indicatorType) {
    Json indicators = Root::singleton().assets()->json("/quests/quests.config:indicators");
    String indicatorImage = indicators.get(*indicatorType).getString("image");
    if (questGiver)
      indicatorPos = questGiver->questIndicatorPosition();
    return QuestIndicator{indicatorImage, indicatorPos};
  }

  for (auto const& quest : questIndex().active) {
    if (auto indicatorImage = quest->customIndicator(entity)) {
      if (questGiver)
        indicatorPos = questGiver->questIndicatorPosition();
      return QuestIndicator{ *indicatorImage, indicatorPos };
    }
  }

  return {};
}

StringSet QuestManager::interestingObjects() {
  StringSet result;
  auto scriptQuests = questIndex().scriptQuests;
  for (auto const& quest : scriptQuests) {
    if (auto resp = quest->receiveMessage("interestingObjects", true, JsonArray()))
      if (resp->is<Json>())
        result.addAll(jsonToStringSet(resp->get<Json>()));
  }
  return result;
}

Maybe<ChainableJsonMessageResponse> QuestManager::receiveMessage(String const& message, bool localMessage, JsonArray const& args) {
  starAssert(m_world);
  Maybe<ChainableJsonMessageResponse> result;
  auto scriptQuests = questIndex().scriptQuests;
  for (auto const& quest : scriptQuests)
    result = result.orMaybe(quest->receiveMessage(message, localMessage, args));
  return result;
}

void QuestManager::update(float dt) {
  PerformanceTelemetry::Scope trace("cpu.quest.update");
  startInitialQuests();

  if (m_trackedQuestId && !isActive(*m_trackedQuestId))
    m_trackedQuestId = {};

  if (m_onWorldQuestId) {
    auto active = isActive(*m_onWorldQuestId);
    if (active) {
      auto worldId = getQuest(*m_onWorldQuestId)->worldId();
      if (!worldId || m_player->clientContext()->playerWorldId() != *worldId)
        active = false;
    }
    if (!active)
      m_onWorldQuestId = {};
  } else if (m_trackOnWorldQuests) {
    auto playerWorldId = m_client->clientContext()->playerWorldId();
    auto trackedWorld = currentQuest().sequence([](QuestPtr q) { return q->worldId(); });
    if (!trackedWorld || playerWorldId != *trackedWorld) {
      // the currently tracked quest is not on this world, track another quest on this world
      if (auto quest = activeQuestLog().lastQuestByWorld.maybe(playerWorldId))
        m_onWorldQuestId = (*quest)->questId();
    }
  }

  auto expiredQuests = questIndex().expired;
  for (auto const& entry : expiredQuests)
    entry.second->uninit();
  if (!expiredQuests.empty()) {
    for (auto const& entry : expiredQuests)
      m_quests.remove(entry.first);
    ++m_indexRevisions->membership;
    ++m_indexRevisions->activeLog;
  }

  // Lua can add, replace or finish quests during an update. Iterate a snapshot.
  auto scriptQuests = questIndex().scriptQuests;
  for (auto const& q : scriptQuests) {
    if (questValidOnServer(q))
      q->update(dt);
  }
}

void QuestManager::startInitialQuests() {
  auto startingQuests =
      Root::singleton().assets()->json(strf("/quests/quests.config:initialquests.{}", m_player->species())).toArray();
  for (auto const& questArcJson : startingQuests) {
    QuestArcDescriptor quest = QuestArcDescriptor::fromJson(questArcJson);
    if (canStart(quest))
      offer(make_shared<Quest>(quest, 0, m_player));
  }
}

void QuestManager::setMostRecentQuestCurrent() {
  List<QuestPtr> sortedActiveQuests = listActiveQuests();
  if (sortedActiveQuests.size() > 0)
    setAsTracked(sortedActiveQuests.last()->questId());
}

bool QuestManager::questValidOnServer(QuestPtr q) const {
  return !(q->hideCrossServer() && q->serverUuid().isValid() && *q->serverUuid() != m_player->clientContext()->serverUuid());
}

}
