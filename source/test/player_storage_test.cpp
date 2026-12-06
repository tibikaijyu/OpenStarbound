#include "StarFile.hpp"
#include "StarPlayer.hpp"
#include "StarPlayerStorage.hpp"
#include "StarRoot.hpp"

#include "gtest/gtest.h"

#include <chrono>
#include <filesystem>

using namespace Star;

namespace {

class PlayerStorageTest : public testing::Test {
protected:
  void SetUp() override {
    directory = File::temporaryDirectory();
  }

  void TearDown() override {
    File::removeDirectoryRecursive(directory);
  }

  String directory;
};

}

TEST_F(PlayerStorageTest, WritesMetadataWhenChangedOrMissing) {
  auto& root = Root::singleton();
  auto first = root.playerFactory()->create();
  auto second = root.playerFactory()->create();
  for (auto const& player : {first, second}) {
    player->finalizeCreation();
    player->setModeType(PlayerMode::Survival);
  }

  auto storagePath = File::relativeTo(directory, "player");
  auto metadataPath = File::relativeTo(storagePath, "metadata");
  auto file = std::filesystem::u8path(metadataPath.utf8());
  auto readMetadata = [&] { return Json::parseJson(File::readFileString(metadataPath)); };
  auto markPreviousWrite = [&] {
    auto oldTime = std::filesystem::last_write_time(file) - std::chrono::hours(48);
    std::filesystem::last_write_time(file, oldTime);
    return std::filesystem::last_write_time(file);
  };

  PlayerStorage storage(storagePath);
  storage.savePlayer(first);
  storage.savePlayer(second);
  storage.moveToFront(first->uuid());
  Json firstOrder = JsonArray{first->uuid().hex(), second->uuid().hex()};
  EXPECT_EQ(readMetadata().get("order"), firstOrder);
  Json initialChat = JsonArray{"first message"};
  storage.setMetadata("chatHistory", initialChat);

  auto previousWrite = markPreviousWrite();
  storage.moveToFront(first->uuid());
  EXPECT_EQ(std::filesystem::last_write_time(file), previousWrite);
  EXPECT_EQ(readMetadata().get("chatHistory"), initialChat);

  storage.moveToFront(second->uuid());
  Json secondOrder = JsonArray{second->uuid().hex(), first->uuid().hex()};
  EXPECT_EQ(readMetadata().get("order"), secondOrder);

  Json updatedChat = JsonArray{"first message", "second message"};
  storage.setMetadata("chatHistory", updatedChat);
  EXPECT_EQ(readMetadata().get("chatHistory"), updatedChat);
  EXPECT_EQ(readMetadata().get("order"), secondOrder);

  File::remove(metadataPath);
  storage.moveToFront(second->uuid());
  EXPECT_EQ(readMetadata().get("order"), secondOrder);
  EXPECT_EQ(readMetadata().get("chatHistory"), updatedChat);

  auto third = root.playerFactory()->create();
  third->finalizeCreation();
  third->setModeType(PlayerMode::Survival);
  storage.savePlayer(third);
  storage.moveToFront(second->uuid());
  Json expandedOrder = JsonArray{second->uuid().hex(), first->uuid().hex(), third->uuid().hex()};
  EXPECT_EQ(readMetadata().get("order"), expandedOrder);
}

TEST_F(PlayerStorageTest, RetriesMetadataAfterWriteFailure) {
  auto storagePath = File::relativeTo(directory, "player");
  auto disconnectedPath = File::relativeTo(directory, "unavailable");
  auto metadataPath = File::relativeTo(storagePath, "metadata");
  Json previous = JsonArray{"previous message"};
  Json updated = JsonArray{"updated message"};

  PlayerStorage storage(storagePath);
  storage.setMetadata("chatHistory", previous);

  File::rename(storagePath, disconnectedPath);
  EXPECT_THROW(storage.setMetadata("chatHistory", updated), IOException);
  File::rename(disconnectedPath, storagePath);

  EXPECT_EQ(Json::parseJson(File::readFileString(metadataPath)).get("chatHistory"), previous);
  storage.setMetadata("chatHistory", updated);
  EXPECT_EQ(Json::parseJson(File::readFileString(metadataPath)).get("chatHistory"), updated);
}
