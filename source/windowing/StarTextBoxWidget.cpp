#include "StarTextBoxWidget.hpp"
#include "StarRoot.hpp"
#include "StarJsonExtra.hpp"
#include "StarAssets.hpp"

namespace Star {

TextBoxWidget::TextBoxWidget(String const& startingText, String const& hint, WidgetCallbackFunc callback)
  : m_text(startingText), m_hint(hint), m_callback(callback) {
  auto assets = Root::singleton().assets();
  m_textHidden = false;
  m_regex = "[\\s\\S]*";
  m_repeatKeyThreshold = 0;
  m_repeatCode = SpecialRepeatKeyCodes::None;
  m_isPressed = false;
  m_isHover = false;
  m_boundaries.rebuild(m_text);
  m_cursorOffset = m_boundaries.size();
  m_hAnchor = HorizontalAnchor::LeftAnchor;
  m_vAnchor = VerticalAnchor::BottomAnchor;
  m_drawBorder = false;
  m_cursorHoriz = Vec2I();
  m_cursorVert = Vec2I();
  m_overfillMode = true;

  m_maxWidth = assets->json("/interface.config:textBoxDefaultWidth").toInt();
  auto fontConfig = assets->json("/interface.config:textBoxTextStyle");
  m_textStyle = fontConfig;
  m_textStyle.japaneseFallback = true;

  // Meh, padding is hard-coded here
  setSize({m_maxWidth + 6, m_textStyle.fontSize + 2});
  m_cursorHoriz = jsonToVec2I(assets->json("/interface.config:textboxCursorHorizontal"));
  m_cursorVert = jsonToVec2I(assets->json("/interface.config:textboxCursorVertical"));
}

void TextBoxWidget::renderImpl() {
  float blueRate = m_isHover && !m_isPressed ? 0.2f : 0.0f;
  auto& line = layout();
  Vec2F origin = textOrigin(line);
  float scale = context()->interfaceScale();
  auto cursor = origin + Vec2F(line.metrics.caretX / scale, 0);
  auto preedit = visibleComposition();

  context()->setTextStyle(m_textStyle);
  auto color = Color::rgba(m_textStyle.color).mix(Color::Blue, blueRate);
  if (line.body.empty() && preedit.empty()) {
    Vec2F pos(screenPosition());
    if (m_hAnchor == HorizontalAnchor::HMidAnchor)
      pos[0] += size()[0] / 2.0f;
    else if (m_hAnchor == HorizontalAnchor::RightAnchor)
      pos[0] += size()[0];
    context()->setFontColor(color.mix(Color::rgbf(0.3f, 0.3f, 0.3f), 0.8f).toRgba());
    context()->renderInterfaceText(m_hint, {pos, m_hAnchor, m_vAnchor});
  } else {
    context()->setFontColor(color.toRgba());
    auto const& metrics = line.metrics;
    if (metrics.selectionEndX > metrics.selectionStartX) {
      auto min = origin + Vec2F(metrics.selectionStartX / scale, 0);
      context()->drawInterfaceQuad(RectF::withSize(min,
          {(metrics.selectionEndX - metrics.selectionStartX) / scale, float(m_textStyle.fontSize)}),
          {57, 91, 139, 230});
    }
    context()->textPainter()->textEntryLine(line.body, line.insertionByte, preedit,
        m_composition.caret, m_composition.selectionStart, m_composition.selectionEnd, origin * scale);
    if (!preedit.empty())
      context()->drawInterfaceLine(origin + Vec2F(metrics.insertionX / scale, 0),
          origin + Vec2F(metrics.compositionEndX / scale, 0), color.toRgba(), 1.0f / scale);
  }
  context()->clearTextStyle();

  if (hasFocus()) {
    float cc = preedit.empty() ? 0.6f + 0.4f * std::sin((double)Time::monotonicMilliseconds() / 300.0) : 1.0f;
    auto cursorColor = Color::rgbf(cc, cc, cc).toRgba();
    float fontSize = m_textStyle.fontSize;
    context()->drawInterfaceLine(
        cursor + Vec2F(0, fontSize * m_cursorVert[0]),
        cursor + Vec2F(0, fontSize * m_cursorVert[1]), cursorColor);
    context()->drawInterfaceLine(
        cursor + Vec2F(fontSize * m_cursorHoriz[0], fontSize * m_cursorVert[0]),
        cursor + Vec2F(fontSize * m_cursorHoriz[1], fontSize * m_cursorVert[0]), cursorColor);
  }

  if (hasFocus() && Time::monotonicMilliseconds() < m_inputErrorUntil) {
    auto bounds = screenBoundRect();
    context()->drawInterfaceQuad(RectF(bounds), {40, 14, 14, 230});
    context()->setFontSize(m_textStyle.fontSize);
    context()->setFontColor({255, 182, 166, 255});
    context()->renderInterfaceText(m_inputError, {Vec2F(screenPosition()) + Vec2F(2, 0)});
    context()->clearTextStyle();
  } else if (m_drawBorder) {
    context()->drawInterfacePolyLines(PolyF(screenBoundRect()), Color::White.toRgba());
  }
}

StringView TextBoxWidget::visibleComposition() const {
  return m_textHidden ? StringView() : StringView(m_composition.text);
}

TextBoxWidget::Layout const& TextBoxWidget::layout() const {
  auto scale = context()->interfaceScale();
  auto fontGeneration = context()->textPainter()->fontGeneration();
  if (!m_layout || m_layoutScale != scale || m_layoutFontGeneration != fontGeneration) {
    Layout line;
    size_t anchor = m_composition.text.empty() ? size_t(m_cursorOffset) : m_compositionAnchor.value(m_cursorOffset);
    if (m_textHidden) {
      line.body = String('*', m_boundaries.size());
      line.insertionByte = anchor;
    } else {
      line.body = m_text.replace("\n", "↵").replace("\v", "↵").replace("\r", "↵");
      line.insertionByte = line.body.substr(0, anchor).utf8Size();
    }
    context()->setTextStyle(m_textStyle);
    line.metrics = context()->textPainter()->textEntryLine(line.body, line.insertionByte, visibleComposition(),
        m_composition.caret, m_composition.selectionStart, m_composition.selectionEnd);
    if (visibleComposition().empty())
      line.metrics.caretX = line.metrics.insertionX;
    context()->clearTextStyle();
    m_layout = std::move(line);
    m_layoutScale = scale;
    m_layoutFontGeneration = fontGeneration;
  }
  return *m_layout;
}

Vec2F TextBoxWidget::textOrigin(Layout const& line) const {
  Vec2F origin(screenPosition());
  float scale = context()->interfaceScale();
  auto width = line.metrics.width / scale;
  if (m_hAnchor == HorizontalAnchor::HMidAnchor)
    origin[0] += size()[0] / 2.0f - std::floor(line.metrics.width / 2.0f) / scale;
  else if (m_hAnchor == HorizontalAnchor::RightAnchor)
    origin[0] += size()[0] - width;
  if (m_maxWidth != -1 && m_overfillMode && size()[0] > 0) {
    float left = screenPosition()[0];
    float right = left + size()[0] - 1.0f / scale;
    float x = origin[0] + line.metrics.caretX / scale;
    origin[0] += clamp(x, left, max(left, right)) - x;
  }
  return origin;
}

int TextBoxWidget::getCursorDrawOffset() const {
  auto& line = layout();
  return round((textOrigin(line)[0] - screenPosition()[0]) * context()->interfaceScale() + line.metrics.caretX);
}

void TextBoxWidget::update(float dt) {
  Widget::update(dt);
  if (m_repeatCode != SpecialRepeatKeyCodes::None && Time::monotonicMilliseconds() >= m_repeatKeyThreshold) {
    m_repeatKeyThreshold += 50;
    editAtCursor(m_repeatCode);
  }
}

String const& TextBoxWidget::getText() const {
  return m_text;
}

bool TextBoxWidget::setText(String const& text, bool callback, bool moveCursor) {
  if (m_text == text)
    return true;

  if (!validationError(text).empty())
    return false;

  clearComposition(true);
  m_text = text;
  m_boundaries.rebuild(m_text);
  m_layout.reset();
  m_inputErrorUntil = 0;
  size_t size = m_boundaries.size();
  if (moveCursor || (size_t)m_cursorOffset > size)
    m_cursorOffset = size;

  m_repeatCode = SpecialRepeatKeyCodes::None;
  if (callback)
    m_callback(this);
  return true;
}

String const& TextBoxWidget::getHint() const {
  return m_hint;
}

void TextBoxWidget::setHint(String const& hint) {
  m_hint = hint;
}

int const& TextBoxWidget::getCursorPosition() const {
  return m_cursorOffset;
}

void TextBoxWidget::setCursorPosition(int cursorPosition) {
  m_cursorOffset = clamp(cursorPosition, 0, (int)m_boundaries.size());
  m_layout.reset();
}

bool TextBoxWidget::getHidden() const {
  return m_textHidden;
}

void TextBoxWidget::setHidden(bool hidden) {
  if (m_textHidden != hidden) {
    clearComposition(true);
    m_textHidden = hidden;
    m_layout.reset();
  }
}

String TextBoxWidget::getRegex() {
  return m_regex;
}

void TextBoxWidget::setRegex(String const& regex) {
  m_regex = regex;
}

void TextBoxWidget::setColor(Color const& color) {
  m_textStyle.color = color.toRgba();
}

void TextBoxWidget::setDirectives(String const& directives) {
  m_textStyle.directives = directives;
}

void TextBoxWidget::setFontSize(int fontSize) {
  m_textStyle.fontSize = fontSize;
  m_layout.reset();
}

void TextBoxWidget::setFont(String const& font) {
  m_textStyle.font = font;
  m_layout.reset();
}

void TextBoxWidget::setMaxWidth(int maxWidth) {
  m_maxWidth = maxWidth;
  setSize({m_maxWidth + 6, m_textStyle.fontSize + 2});
}

void TextBoxWidget::setOverfillMode(bool overtype) {
  m_overfillMode = overtype;
}

void TextBoxWidget::setOnBlurCallback(WidgetCallbackFunc onBlur) {
  m_onBlur = onBlur;
}

void TextBoxWidget::setOnEnterKeyCallback(WidgetCallbackFunc onEnterKey) {
  m_onEnterKey = onEnterKey;
}

void TextBoxWidget::setOnEscapeKeyCallback(WidgetCallbackFunc onEscapeKey) {
  m_onEscapeKey = onEscapeKey;
}

void TextBoxWidget::setNextFocus(Maybe<String> nextFocus) {
  m_nextFocus = nextFocus;
}

void TextBoxWidget::setPrevFocus(Maybe<String> prevFocus) {
  m_prevFocus = prevFocus;
}

void TextBoxWidget::mouseOver() {
  Widget::mouseOver();
  m_isHover = true;
}

void TextBoxWidget::mouseOut() {
  Widget::mouseOut();
  m_isHover = false;
  m_isPressed = false;
}

void TextBoxWidget::mouseReturnStillDown() {
  Widget::mouseReturnStillDown();
  m_isHover = true;
  m_isPressed = true;
}

void TextBoxWidget::blur() {
  Widget::blur();
  clearComposition();
  m_inputErrorUntil = 0;
  if (m_onBlur)
    m_onBlur(this);
  m_repeatCode = SpecialRepeatKeyCodes::None;
}

KeyboardCaptureMode TextBoxWidget::keyboardCaptureMode() const {
  if (active() && hasFocus())
    return KeyboardCaptureMode::TextInput;
  return KeyboardCaptureMode::None;
}

Maybe<pair<RectI, int>> TextBoxWidget::keyboardCaptureArea() const {
  if (active() && hasFocus()) {
    float scale = context()->interfaceScale();
    auto rect = RectI::withSize({int(round(screenPosition()[0] * scale)) + getCursorDrawOffset(),
        int(round(screenPosition()[1] * scale))}, {1, max(1, int(round(m_textStyle.fontSize * scale)))});
    return make_pair(rect, 0);
  }
  return {};
}

bool TextBoxWidget::sendEvent(InputEvent const& event) {
  if (!hasFocus())
    return false;

  if (auto editing = event.ptr<TextEditingEvent>()) {
    if (editing->text.empty() && !editing->windowId) {
      clearComposition();
    } else if (editing->text.empty() || !validTextEntry(editing->text, false)) {
      // The following SDL commit can still belong to the composition that just ended.
      m_composition.clear();
      m_repeatCode = SpecialRepeatKeyCodes::None;
      m_layout.reset();
    } else {
      if (m_composition.text.empty())
        m_compositionAnchor = m_boundaries.ceil(m_cursorOffset);
      m_composition.set(*editing);
      m_repeatCode = SpecialRepeatKeyCodes::None;
      m_layout.reset();
      m_inputErrorUntil = 0;
    }
    return true;
  }

  if (event.is<KeyUpEvent>()) {
    m_repeatCode = SpecialRepeatKeyCodes::None;
    if (m_composition.text.empty())
      m_callback(this);
    return false;
  }

  if (innerSendEvent(event)) {
    m_callback(this);
    return true;
  }

  return false;
}

bool TextBoxWidget::innerSendEvent(InputEvent const& event) {
  if (auto keyDown = event.ptr<KeyDownEvent>()) {
    if (!m_composition.text.empty())
      return true;
    m_compositionAnchor.reset();
    m_repeatKeyThreshold = Time::monotonicMilliseconds() + 300LL;

    if (keyDown->key == Key::Escape) {
      if (m_onEscapeKey) {
        m_onEscapeKey(this);
        return true;
      }
      return false;
    }
    if (keyDown->key == Key::Return || keyDown->key == Key::KeypadEnter) {
      if ((keyDown->mods & (KeyMod::LShift | KeyMod::RShift)) != KeyMod::NoMod) {
        insertText("\n", true);
        return true;
      }
      if (m_onEnterKey) {
        m_onEnterKey(this);
        return true;
      }
      return false;
    }
    if (keyDown->key == Key::Tab) {
      if ((KeyMod::LShift & keyDown->mods) == KeyMod::LShift || (KeyMod::RShift & keyDown->mods) == KeyMod::RShift) {
        if (m_prevFocus) {
          if (auto prevWidget = parent()->fetchChild(*m_prevFocus)) {
            prevWidget->focus();
            return true;
          }
        }
      } else {
        if (m_nextFocus) {
          if (auto nextWidget = parent()->fetchChild(*m_nextFocus)) {
            nextWidget->focus();
            return true;
          }
        }
      }
      return false;
    }
    if ((keyDown->mods & (KeyMod::LCtrl | KeyMod::RCtrl)) != KeyMod::NoMod) {
      if (keyDown->key == Key::C) {
        context()->setClipboard(m_text);
        return true;
      }
      if (keyDown->key == Key::X) {
        context()->setClipboard(m_text);
        modText("", 0);
        return true;
      }
      if (keyDown->key == Key::V) {
        insertText(context()->getClipboard(), true);
        return true;
      }
    }

    switch (keyDown->key) {
      case Key::Backspace: m_repeatCode = SpecialRepeatKeyCodes::Backspace; break;
      case Key::Delete: m_repeatCode = SpecialRepeatKeyCodes::Delete; break;
      case Key::Left: m_repeatCode = SpecialRepeatKeyCodes::Left; break;
      case Key::Right: m_repeatCode = SpecialRepeatKeyCodes::Right; break;
      case Key::Home: setCursorPosition(0); return true;
      case Key::End: setCursorPosition(m_boundaries.size()); return true;
      default: return false;
    }
    bool byWord = (keyDown->mods & (KeyMod::LCtrl | KeyMod::RCtrl | KeyMod::LAlt | KeyMod::RAlt)) != KeyMod::NoMod;
    editAtCursor(m_repeatCode, byWord);
    return true;
  }

  if (auto textInput = event.ptr<TextInputEvent>()) {
    insertText(textInput->text, false, textInput->compositionCommit);
    return true;
  }

  return false;
}

void TextBoxWidget::setDrawBorder(bool drawBorder) {
  m_drawBorder = drawBorder;
}

void TextBoxWidget::setTextAlign(HorizontalAnchor hAnchor) {
  m_hAnchor = hAnchor;
}

void TextBoxWidget::editAtCursor(SpecialRepeatKeyCodes operation, bool byWord) {
  size_t caret = m_cursorOffset;
  auto left = m_boundaries.previous(caret);
  auto right = m_boundaries.next(caret);
  if (byWord) {
    left = min(left, m_boundaries.floor(m_text.findNextBoundary(caret, true)));
    right = max(right, m_boundaries.ceil(m_text.findNextBoundary(caret)));
  }
  switch (operation) {
    case SpecialRepeatKeyCodes::Left:
      setCursorPosition(left);
      break;
    case SpecialRepeatKeyCodes::Right:
      setCursorPosition(right);
      break;
    case SpecialRepeatKeyCodes::Backspace:
    case SpecialRepeatKeyCodes::Delete: {
      auto start = m_boundaries.floor(caret);
      auto end = m_boundaries.ceil(caret);
      if (start == end) {
        if (operation == SpecialRepeatKeyCodes::Backspace)
          start = left;
        else
          end = right;
      }
      if (start != end)
        modText(m_text.substr(0, start) + m_text.substr(end), start);
      break;
    }
    case SpecialRepeatKeyCodes::None:
      break;
  }
}

void TextBoxWidget::insertText(String const& text, bool allowLineBreaks, bool compositionCommit) {
  auto anchor = m_boundaries.ceil(m_cursorOffset);
  if (compositionCommit || !m_composition.text.empty())
    anchor = m_compositionAnchor.value(anchor);
  if (m_compositionAnchor)
    clearComposition(allowLineBreaks);
  if (text.empty())
    return;
  if (!validTextEntry(text, allowLineBreaks)) {
    m_inputError = "Invalid text";
    m_inputErrorUntil = Time::monotonicMilliseconds() + 1500;
    return;
  }
  modText(m_text.substr(0, anchor) + text + m_text.substr(anchor), anchor + text.size());
}

void TextBoxWidget::clearComposition(bool cancelPlatform) {
  if (m_compositionAnchor) {
    m_compositionAnchor.reset();
    m_composition.clear();
    m_layout.reset();
    if (cancelPlatform)
      context()->applicationController()->cancelTextComposition();
  }
  m_repeatCode = SpecialRepeatKeyCodes::None;
}

bool TextBoxWidget::modText(String const& text, size_t caret) {
  if (m_text == text)
    return false;
  auto error = validationError(text);
  if (!error.empty()) {
    m_inputError = std::move(error);
    m_inputErrorUntil = Time::monotonicMilliseconds() + 1500;
    return false;
  }
  m_text = text;
  m_boundaries.rebuild(m_text);
  setCursorPosition(m_boundaries.ceil(caret));
  m_inputErrorUntil = 0;
  return true;
}

String TextBoxWidget::validationError(String const& text) const {
  if (!text.isValid() || text.utf8().find('\0') != std::string::npos)
    return "Invalid text";
  if (!text.regexMatch(m_regex))
    return "Text not allowed";
  if (m_maxWidth != -1 && !m_overfillMode) {
    context()->setTextStyle(m_textStyle);
    bool fits = context()->stringInterfaceWidth(text) <= m_maxWidth;
    context()->clearTextStyle();
    if (!fits)
      return "Text too wide";
  }
  return {};
}

}
