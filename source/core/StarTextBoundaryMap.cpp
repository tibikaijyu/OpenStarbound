#include "StarTextBoundaryMap.hpp"

#include <utf8proc.h>

namespace Star {

void TextBoundaryMap::rebuild(StringView text) {
  m_boundaries.resize(1);
  m_bytes.resize(1);
  utf8proc_int32_t previous = 0;
  utf8proc_int32_t state = 0;
  auto bytes = reinterpret_cast<utf8proc_uint8_t const*>(text.utf8().data());
  for (size_t offset = 0; offset < text.utf8Size();) {
    utf8proc_int32_t current;
    auto count = utf8proc_iterate(bytes + offset, text.utf8Size() - offset, &current);
    // Be defensive when opening text from older saves or assets.
    if (count < 0) {
      count = 1;
      current = 0xfffd;
    }
    if (offset && utf8proc_grapheme_break_stateful(previous, current, &state))
      m_boundaries.push_back(size());
    offset += count;
    m_bytes.push_back(offset);
    previous = current;
  }
  if (size())
    m_boundaries.push_back(size());
}

size_t TextBoundaryMap::previous(size_t codePoint) const {
  auto it = std::lower_bound(m_boundaries.begin(), m_boundaries.end(), std::min(codePoint, size()));
  return it == m_boundaries.begin() ? 0 : *std::prev(it);
}

size_t TextBoundaryMap::next(size_t codePoint) const {
  auto it = std::upper_bound(m_boundaries.begin(), m_boundaries.end(), codePoint);
  return it == m_boundaries.end() ? size() : *it;
}

size_t TextBoundaryMap::floor(size_t codePoint) const {
  return *std::prev(std::upper_bound(m_boundaries.begin(), m_boundaries.end(), codePoint));
}

size_t TextBoundaryMap::ceil(size_t codePoint) const {
  return *std::lower_bound(m_boundaries.begin(), m_boundaries.end(), std::min(codePoint, size()));
}

size_t TextBoundaryMap::size() const {
  return m_bytes.size() - 1;
}

size_t TextBoundaryMap::byteOffset(size_t codePoint) const {
  return m_bytes[std::min(codePoint, size())];
}

bool validTextEntry(StringView text, bool allowLineBreaks) {
  if (!text.isValid())
    return false;
  for (auto c : text) {
    if (allowLineBreaks && (c == '\n' || c == '\v' || c == '\r' || c == '\t'))
      continue;
    if (c < 0x20 || (c >= 0x7f && c <= 0x9f))
      return false;
  }
  return true;
}

}
