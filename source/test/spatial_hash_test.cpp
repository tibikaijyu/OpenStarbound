#include "StarSpatialHash2D.hpp"

#include "gtest/gtest.h"

using namespace Star;

TEST(SpatialHash2D, SetsAndUpdatesSingleBounds) {
  SpatialHash2D<int, float, int> entries(16.0f);
  auto origin = RectF::withSize({0.0f, 0.0f}, {8.0f, 8.0f});
  auto destination = RectF::withSize({40.0f, 40.0f}, {8.0f, 8.0f});
  entries.set(1, origin);
  entries.set(2, Vec2F(44.0f, 44.0f));
  EXPECT_EQ(entries.size(), 2u);
  EXPECT_EQ(entries.queryValues(origin), List<int>{0});
  EXPECT_EQ(entries.queryValues(destination), List<int>{0});

  entries.set(1, Vec2F(44.0f, 44.0f), 5);
  entries.set(2, origin, 9);
  EXPECT_EQ(entries.size(), 2u);
  EXPECT_EQ(entries.queryValues(origin), List<int>{9});
  EXPECT_EQ(entries.queryValues(destination), List<int>{5});

  entries.set(1, origin);
  EXPECT_EQ(entries.get(1), 5);
  EXPECT_TRUE(entries.queryValues(destination).empty());
}

TEST(SpatialHash2D, RebuildsSectorsAndRemovesEveryBounds) {
  SpatialHash2D<int, float, int> entries(16.0f);
  auto large = RectF::withSize({-24.0f, -24.0f}, {48.0f, 48.0f});
  auto separate = RectF::withSize({60.0f, 60.0f}, {8.0f, 8.0f});
  entries.set(1, List<RectF>{large, separate}, 12);
  auto entire = RectF::withSize({-32.0f, -32.0f}, {104.0f, 104.0f});
  EXPECT_EQ(entries.queryValues(entire), List<int>{12});
  entries.setSectorSize(64.0f);
  EXPECT_EQ(entries.queryValues(large), List<int>{12});
  EXPECT_EQ(entries.queryValues(separate), List<int>{12});
  EXPECT_EQ(entries.queryValues(entire), List<int>{12});
  EXPECT_EQ(entries.remove(1), Maybe<int>(12));
  EXPECT_TRUE(entries.queryValues(entire).empty());
}
