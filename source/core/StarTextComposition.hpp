#pragma once

#include "StarInputEvent.hpp"
#include "StarTextBoundaryMap.hpp"

namespace Star {

class TextComposition {
public:
  void set(TextEditingEvent const& editing) {
    text = editing.text;
    TextBoundaryMap boundaries;
    boundaries.rebuild(text);
    auto size = boundaries.size();
    if (editing.start < 0) {
      caret = size;
      selectionStart = selectionEnd = size;
    } else {
      auto start = std::min(size, size_t(editing.start));
      auto end = start + std::min(size - start, size_t(std::max(0, editing.length)));
      caret = boundaries.ceil(start);
      selectionStart = start == end ? caret : boundaries.floor(start);
      selectionEnd = boundaries.ceil(end);
    }
  }

  void clear() {
    text.clear();
    caret = selectionStart = selectionEnd = 0;
  }

  String text;
  size_t caret = 0;
  size_t selectionStart = 0;
  size_t selectionEnd = 0;
};

// SDL can report the terminal editing update before publishing the key that
// caused it. In that case its original key timestamp precedes the update.
class CompositionKeyGuard {
public:
  void editing(bool active, uint64_t timestamp) {
    if (active) {
      m_endedAt = 0;
      m_waitingForCommit = false;
    } else if (m_active) {
      m_endedAt = timestamp;
      m_waitingForCommit = true;
    }
    m_active = active;
  }

  bool committed(uint64_t timestamp) {
    bool wasComposing = m_active || m_waitingForCommit;
    if (wasComposing)
      m_endedAt = timestamp;
    m_active = false;
    m_waitingForCommit = false;
    return wasComposing;
  }

  bool consumes(uint64_t timestamp) const {
    return m_active || (m_endedAt && timestamp && timestamp <= m_endedAt);
  }

  void independentKey() {
    if (!m_active)
      m_waitingForCommit = false;
  }

  void reset() {
    m_active = false;
    m_endedAt = 0;
    m_waitingForCommit = false;
  }

private:
  bool m_active = false;
  bool m_waitingForCommit = false;
  uint64_t m_endedAt = 0;
};

}
