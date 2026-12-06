#include "StarAssetPath.hpp"

#include "gtest/gtest.h"

using namespace Star;

TEST(AssetPath, CachedParsingPreservesComponentsAndCallerOwnership) {
  List<String> paths = {"", "/plain.png", "/test.png:", "/test.png:sub:frame?", "?invalid",
      u8"/背景/窓.png:idle?crop=0;0;8;8?replace;ffffff=000000"};
  for (auto const& path : paths) {
    auto expected = AssetPath::split(path);
    EXPECT_EQ(AssetPath::splitCached(path), expected);
    auto mutableCopy = AssetPath::splitCached(String(path.utf8()));
    mutableCopy.basePath = "/other.png";
    mutableCopy.directives.clear();
    EXPECT_EQ(AssetPath::splitCached(path), expected);
  }
}

TEST(AssetPath, CachedParsingPreservesOversizeAndEvictedEntries) {
  String path("/source.png:frame?replace;000000=ffffff");
  auto expected = AssetPath::split(path);
  EXPECT_EQ(AssetPath::splitCached(path), expected);
  for (unsigned i = 0; i < 80; ++i) {
    auto entry = strf("/tile{}.png?flipx", i);
    EXPECT_EQ(AssetPath::splitCached(entry), AssetPath::split(entry));
  }
  EXPECT_EQ(AssetPath::splitCached(path), expected);

  String large = path + String(std::string(1024, 'x'));
  EXPECT_EQ(AssetPath::splitCached(large), AssetPath::split(large));
}
