#pragma once

#include "StarWidget.hpp"
#include "StarTextComposition.hpp"

namespace Star {

enum class SpecialRepeatKeyCodes : String::Char { None, Delete, Backspace, Left, Right };

STAR_CLASS(TextBoxWidget);
class TextBoxWidget : public Widget {
public:
  TextBoxWidget(String const& startingText, String const& hint, WidgetCallbackFunc callback);

  virtual void update(float dt) override;

  String const& getText() const;
  bool setText(String const& text, bool callback = true, bool moveCursor = true);

  String const& getHint() const;
  void setHint(String const& hint);

  int const& getCursorPosition() const;
  void setCursorPosition(int cursorPosition);


  bool getHidden() const;
  void setHidden(bool hidden);

  // Set the regex that the text-box must match.  Defaults to .*
  String getRegex();
  void setRegex(String const& regex);

  void setColor(Color const& color);
  void setDirectives(String const& directives);
  void setFontSize(int fontSize);
  void setMaxWidth(int maxWidth);
  void setOverfillMode(bool overfillMode);

  void setOnBlurCallback(WidgetCallbackFunc onBlur);
  void setOnEnterKeyCallback(WidgetCallbackFunc onEnterKey);
  void setOnEscapeKeyCallback(WidgetCallbackFunc onEscapeKey);

  void setNextFocus(Maybe<String> nextFocus);
  void setPrevFocus(Maybe<String> prevFocus);

  void setFont(String const& font);

  bool sendEvent(InputEvent const& event) override;

  void setDrawBorder(bool drawBorder);
  void setTextAlign(HorizontalAnchor hAnchor);
  int getCursorDrawOffset() const;

  virtual void mouseOver() override;
  virtual void mouseOut() override;
  virtual void mouseReturnStillDown() override;

  virtual void blur() override;

  virtual KeyboardCaptureMode keyboardCaptureMode() const override;
  virtual Maybe<pair<RectI, int>> keyboardCaptureArea() const override;

protected:
  virtual void renderImpl() override;

private:
  struct Layout {
    String body;
    size_t insertionByte;
    TextPainter::EntryLineMetrics metrics;
  };

  bool innerSendEvent(InputEvent const& event);
  void editAtCursor(SpecialRepeatKeyCodes operation, bool byWord = false);
  void insertText(String const& text, bool allowLineBreaks, bool compositionCommit = false);
  void clearComposition(bool cancelPlatform = false);
  bool modText(String const& text, size_t caret);
  String validationError(String const& text) const;
  Layout const& layout() const;
  Vec2F textOrigin(Layout const& layout) const;
  StringView visibleComposition() const;

  bool m_textHidden;
  String m_text;
  TextBoundaryMap m_boundaries;
  TextComposition m_composition;
  Maybe<size_t> m_compositionAnchor;
  mutable Maybe<Layout> m_layout;
  mutable float m_layoutScale = 0;
  mutable uint64_t m_layoutFontGeneration = 0;
  String m_inputError;
  int64_t m_inputErrorUntil = 0;
  String m_hint;
  String m_regex;
  HorizontalAnchor m_hAnchor;
  VerticalAnchor m_vAnchor;
  TextStyle m_textStyle;
  int m_maxWidth;
  int m_cursorOffset;
  bool m_isHover;
  bool m_isPressed;
  SpecialRepeatKeyCodes m_repeatCode;
  int64_t m_repeatKeyThreshold;
  WidgetCallbackFunc m_callback;
  WidgetCallbackFunc m_onBlur;
  WidgetCallbackFunc m_onEnterKey;
  WidgetCallbackFunc m_onEscapeKey;
  Maybe<String> m_nextFocus;
  Maybe<String> m_prevFocus;
  bool m_drawBorder;
  Vec2I m_cursorHoriz;
  Vec2I m_cursorVert;
  bool m_overfillMode;
};

}
