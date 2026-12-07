#pragma once

#include "StarStringView.hpp"

namespace Star {

// Positions at the public editing API are code point offsets.
class TextBoundaryMap {
public:
  void rebuild(StringView text);
  size_t previous(size_t codePoint) const;
  size_t next(size_t codePoint) const;
  size_t floor(size_t codePoint) const;
  size_t ceil(size_t codePoint) const;
  size_t size() const;
  size_t byteOffset(size_t codePoint) const;

private:
  std::vector<size_t> m_boundaries{0};
  std::vector<size_t> m_bytes{0};
};

bool validTextEntry(StringView text, bool allowLineBreaks);

}
