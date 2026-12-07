#include "StarTextComposition.hpp"

#include "gtest/gtest.h"
#include <climits>
#include <cstdlib>
#include <fstream>
#include <sstream>

using namespace Star;

TEST(TextEntry, GraphemePositionsAndByteOffsets) {
  TextBoundaryMap map;
  map.rebuild(u8"a\u304b\u3099\U0001f1ef\U0001f1f5\U0001f469\u200d\U0001f4bb\u8fbb\U000e0100");
  std::vector<size_t> positions{0};
  while (positions.back() < map.size())
    positions.push_back(map.next(positions.back()));
  EXPECT_EQ(positions, (std::vector<size_t>{0, 1, 3, 5, 8, 10}));
  EXPECT_EQ(map.previous(2), 1);
  EXPECT_EQ(map.next(2), 3);
  EXPECT_EQ(map.floor(9), 8);
  EXPECT_EQ(map.ceil(9), 10);
  EXPECT_EQ(map.byteOffset(3), 7);
  EXPECT_EQ(map.byteOffset(10), 33);
  EXPECT_EQ(map.byteOffset(200), map.byteOffset(10));
  map.rebuild("");
  EXPECT_EQ(map.size(), 0);
  EXPECT_EQ(map.next(0), 0);
}

TEST(TextEntry, CompositionSelectionKeepsGraphemesTogether) {
  TextComposition composition;
  composition.set({u8"\u304b\u3099\u306a", 1, 1});
  EXPECT_EQ(composition.caret, 2);
  EXPECT_EQ(composition.selectionStart, 0);
  EXPECT_EQ(composition.selectionEnd, 2);
  composition.set({u8"\u304b\u3099\u306a", -1, -1});
  EXPECT_EQ(composition.caret, 3);
  EXPECT_EQ(composition.selectionStart, composition.selectionEnd);
  composition.set({u8"\u304b\u3099\u306a", 1, 0});
  EXPECT_EQ(composition.selectionStart, 2);
  EXPECT_EQ(composition.selectionEnd, 2);
  composition.set({"abc", INT_MAX, INT_MAX});
  EXPECT_EQ(composition.caret, 3);
  EXPECT_EQ(composition.selectionEnd, 3);
  composition.clear();
  EXPECT_TRUE(composition.text.empty());
}

TEST(TextEntry, CompositionKeysBeforeAndAfterCommit) {
  CompositionKeyGuard guard;
  EXPECT_FALSE(guard.consumes(1));
  guard.editing(true, 10);
  EXPECT_TRUE(guard.consumes(11));
  guard.committed(12);
  guard.editing(false, 13);
  EXPECT_TRUE(guard.consumes(11));
  EXPECT_FALSE(guard.consumes(14));

  guard.editing(true, 20);
  guard.editing(false, 24);
  guard.committed(25);
  EXPECT_TRUE(guard.consumes(23));
  EXPECT_FALSE(guard.consumes(26));
  guard.committed(27);
  EXPECT_FALSE(guard.consumes(26));

  guard.editing(true, 30);
  guard.editing(false, 34);
  EXPECT_TRUE(guard.consumes(33));
  EXPECT_FALSE(guard.consumes(35));
  guard.reset();
  EXPECT_FALSE(guard.consumes(33));
}

TEST(TextEntry, InputValidation) {
  EXPECT_TRUE(validTextEntry(u8"\u304b\u3099\U0001f469\u200d\U0001f4bb\u8fbb\U000e0100", false));
  EXPECT_TRUE(validTextEntry("^red;ABC", false));
  EXPECT_FALSE(validTextEntry("\xe3\x81", false));
  EXPECT_FALSE(validTextEntry("\xed\xa0\x80", false));
  EXPECT_FALSE(validTextEntry(StringView("A\0B", 3), true));
  EXPECT_FALSE(validTextEntry("\x1b", true));
  EXPECT_FALSE(validTextEntry("\xc2\x85", true));
  EXPECT_FALSE(validTextEntry("A\nB", false));
  EXPECT_TRUE(validTextEntry("A\r\nB\t", true));
}

TEST(TextEntry, UnicodeConformanceFile) {
  auto path = std::getenv("OPENSTARBOUND_GRAPHEME_TEST_FILE");
  if (!path)
    return;
  std::ifstream file(path);
  ASSERT_TRUE(file.good());
  std::string line;
  std::getline(file, line);
  ASSERT_EQ(line.find("GraphemeBreakTest-17.0.0.txt"), 2);
  unsigned cases = 0;
  TextBoundaryMap map;
  while (std::getline(file, line)) {
    std::istringstream input(line.substr(0, line.find('#')));
    std::vector<size_t> expected;
    String::WideString codePoints;
    for (std::string token; input >> token;) {
      if (token == "\xc3\xb7")
        expected.push_back(codePoints.size());
      else if (token != "\xc3\x97")
        codePoints.push_back(std::stoul(token, nullptr, 16));
    }
    if (expected.empty())
      continue;
    SCOPED_TRACE(line);
    map.rebuild(String(codePoints.data(), codePoints.size()));
    std::vector<size_t> actual{0};
    while (actual.back() < map.size())
      actual.push_back(map.next(actual.back()));
    EXPECT_EQ(actual, expected);
    ++cases;
  }
  EXPECT_EQ(cases, 766u);
}
