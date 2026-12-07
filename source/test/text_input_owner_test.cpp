#include "StarMainApplication.hpp"

#include "SDL3/SDL.h"
#include "imgui.h"

#include <array>
#include <iostream>
#include <optional>
#include <string_view>

#ifdef STAR_SYSTEM_WINDOWS
#include <windows.h>
#include <imm.h>
#endif

namespace Star {
namespace {

constexpr char ImGuiText[] = u8"\u6F22";
constexpr char GameText[] = u8"\u5B57";
constexpr char NativeText[] = u8"\u65E5\u672C";
constexpr char PreeditText[] = u8"\u306B\u307B\u3093";
constexpr int GameAreaX = 36;
constexpr int GameCaret = 7;

class TextInputOwnerTest : public Application {
public:
  TextInputOwnerTest(bool independent, bool nativeIme, bool& passed)
    : m_independent(independent), m_nativeIme(nativeIme), m_passed(passed) {}

  void applicationInit(ApplicationControllerPtr controller) override {
    Application::applicationInit(controller);
    controller->setApplicationTitle(m_nativeIme ? "OpenStarbound native Japanese IME ownership test" : "Text input owner test");
    controller->setNormalWindow({640, 480});
    controller->setVSyncEnabled(false);
    controller->setTargetUpdateRate(20);
    if (m_independent && !check(controller->setRenderFpsLimit(240, 240), "Independent render clock unavailable"))
      return;

    int count = 0;
    auto windows = SDL_GetWindows(&count);
    if (check(windows && count == 1, "Expected one SDL window")) {
      m_window = windows[0];
      SDL_RaiseWindow(m_window);
    }
    SDL_free(windows);
    ImGui::GetIO().IniFilename = nullptr;
    m_start = SDL_GetTicks();
  }

  void shutdown() override {
#ifdef STAR_SYSTEM_WINDOWS
    if (m_imeInitiallyOpen && m_hwnd) {
      if (auto context = ImmGetContext(m_hwnd)) {
        ImmSetOpenStatus(context, *m_imeInitiallyOpen);
        ImmReleaseContext(m_hwnd, context);
      }
    }
#endif
    Application::shutdown();
  }

  void processInput(InputEvent const& event) override {
    if (auto text = event.ptr<TextInputEvent>())
      m_received += text->text;
    else if (auto edit = event.ptr<TextEditingEvent>(); edit && !edit->text.empty())
      m_receivedPreedit |= edit->text == PreeditText || m_nativeIme;
    else if (auto key = event.ptr<KeyDownEvent>()) {
      if (key->key == Key::Return)
        ++m_returnPresses;
      else if (key->key == Key::Escape || key->key == Key::KeypadEnter || key->key == Key::Up)
        ++m_unexpectedPresses;
    }
  }

  void update() override {
    ++m_updates;
    bool const gameWantsText = m_phase != Phase::StopGameText;
    if (gameWantsText)
      appController()->setTextArea(make_pair(RectI::withSize({GameAreaX, 81}, {120, 24}), GameCaret));
    else
      appController()->setTextArea();
    appController()->setAcceptingTextInput(gameWantsText);

    if (m_phase == Phase::FocusImGui || m_phase == Phase::TypeIntoImGui) {
      ImGui::SetNextWindowPos({225, 90});
      ImGui::SetNextWindowSize({345, 130});
      ImGui::Begin("Text ownership");
      if (!m_requestedFocus) {
        ImGui::SetKeyboardFocusHere();
        m_requestedFocus = true;
      }
      ImGui::InputText("ImGui", m_imguiText.data(), m_imguiText.size());
      m_imguiHasFocus = ImGui::IsItemActive();
      ImGui::End();
    }
  }

  void render() override {
    auto timeout = m_nativeIme ? 240000u : 30000u;
    if (!m_window || !check(SDL_GetTicks() - m_start < timeout, "Timed out waiting for SDL text input ownership"))
      return;

    SDL_Rect area{};
    int caret = 0;
    SDL_GetTextInputArea(m_window, &area, &caret);
    bool const gameArea = area.x == GameAreaX && area.w == 120 && caret == GameCaret;
    bool const active = SDL_TextInputActive(m_window);

    switch (m_phase) {
      case Phase::GameBeforeImGui:
        if (active && (!m_nativeIme || SDL_GetKeyboardFocus() == m_window)
            && check(gameArea, "Game caret area was lost before ImGui focus"))
          m_phase = Phase::FocusImGui;
        break;
      case Phase::FocusImGui:
        if (m_imguiHasFocus && active && !gameArea && (!m_nativeIme || prepareNativeIme())) {
          m_phase = Phase::TypeIntoImGui;
          if (m_nativeIme)
            std::cout << "Native Japanese IME ready for ImGui. Enter nihonn, Space, Return.\n" << std::flush;
          else {
            pushEditing(PreeditText);
            press(SDL_SCANCODE_ESCAPE);
            press(SDL_SCANCODE_RETURN);
            pushEditing("");
            pushText(ImGuiText);
          }
        }
        break;
      case Phase::TypeIntoImGui:
        if (std::string_view(m_imguiText.data()) == expectedImGuiText() && check(m_received.empty(), "ImGui text leaked to the game")
            && check(m_imguiHasFocus, "IME key changed ImGui focus")) {
          if (m_nativeIme)
            std::cout << "ImGui received native commitment: " << m_imguiText.data() << '\n' << std::flush;
          m_handoverTick = m_updates;
          m_phase = Phase::ReturnToGame;
        }
        break;
      case Phase::ReturnToGame:
        if (m_updates >= m_handoverTick + 2
            && check(active && gameArea, "ImGui blur did not restore active game text input and caret")
            && (!m_nativeIme || prepareNativeIme())) {
          m_phase = Phase::TypeIntoGame;
          if (m_nativeIme)
            std::cout << "Native Japanese IME ready for the game. Enter nihonn, Space, Return.\n" << std::flush;
          else {
            pushEditing(PreeditText);
            press(SDL_SCANCODE_UP);
            press(SDL_SCANCODE_KP_ENTER);
            auto commitKey = SDL_GetTicksNS();
            pushEditing("");
            pushText(GameText);
            press(SDL_SCANCODE_RETURN, commitKey);
          }
        }
        break;
      case Phase::TypeIntoGame:
        if (m_received == (m_nativeIme ? NativeText : GameText)
            && check(std::string_view(m_imguiText.data()) == expectedImGuiText(), "Game text leaked to ImGui")
            && check(m_receivedPreedit, "Game never received editing text")
            && check(m_returnPresses == 0 && m_unexpectedPresses == 0, "IME keys reached the game's actions")) {
          if (m_nativeIme)
            std::cout << "Game received native commitment: " << m_received << '\n' << std::flush;
          m_phase = Phase::IndependentReturn;
          if (!m_nativeIme)
            press(SDL_SCANCODE_RETURN);
        }
        break;
      case Phase::IndependentReturn:
        if (m_returnPresses == 1)
          m_phase = Phase::StopGameText;
        break;
      case Phase::StopGameText:
        if (!active) {
          m_passed = true;
          std::cout << "Game and ImGui each received only their text. Game blur stopped SDL text input.\n";
          appController()->quit();
        }
        break;
    }
  }

private:
  enum class Phase { GameBeforeImGui, FocusImGui, TypeIntoImGui, ReturnToGame, TypeIntoGame, IndependentReturn, StopGameText };

  bool check(bool condition, char const* message) {
    if (!condition) {
      std::cerr << message << " (phase " << static_cast<int>(m_phase) << ", tick " << m_updates
                << ", ImGui item active: " << m_imguiHasFocus
                << ", SDL window focused: " << (m_window && SDL_GetKeyboardFocus() == m_window) << ")\n";
      appController()->quit();
    }
    return condition;
  }

  void pushText(char const* message) {
    SDL_Event event{};
    event.type = SDL_EVENT_TEXT_INPUT;
    event.text.windowID = SDL_GetWindowID(m_window);
    event.text.text = message;
    check(SDL_PushEvent(&event), "SDL refused the fixture text event");
  }

  void pushEditing(char const* message) {
    SDL_Event event{};
    event.type = SDL_EVENT_TEXT_EDITING;
    event.edit.windowID = SDL_GetWindowID(m_window);
    event.edit.text = message;
    event.edit.start = -1;
    event.edit.length = -1;
    check(SDL_PushEvent(&event), "SDL refused the fixture editing event");
  }

  void press(SDL_Scancode scancode, Uint64 timestamp = 0) {
    SDL_Event event{};
    event.type = SDL_EVENT_KEY_DOWN;
    event.key.timestamp = timestamp;
    event.key.windowID = SDL_GetWindowID(m_window);
    event.key.scancode = scancode;
    event.key.key = SDL_GetKeyFromScancode(scancode, SDL_KMOD_NONE, false);
    check(SDL_PushEvent(&event), "SDL refused the fixture key down");
    event.type = SDL_EVENT_KEY_UP;
    event.key.timestamp = 0;
    check(SDL_PushEvent(&event), "SDL refused the fixture key up");
  }

  char const* expectedImGuiText() const { return m_nativeIme ? NativeText : ImGuiText; }

  bool prepareNativeIme() {
#ifdef STAR_SYSTEM_WINDOWS
    m_hwnd = static_cast<HWND>(SDL_GetPointerProperty(SDL_GetWindowProperties(m_window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));
    auto layout = GetKeyboardLayout(0);
    if (!m_hwnd || SDL_GetKeyboardFocus() != m_window || GetForegroundWindow() != m_hwnd
        || LOWORD(reinterpret_cast<ULONG_PTR>(layout)) != 0x0411 || !ImmIsIME(layout))
      return false;
    auto context = ImmGetContext(m_hwnd);
    if (!context)
      return false;

    bool const open = ImmGetOpenStatus(context) != FALSE;
    if (!m_imeInitiallyOpen)
      m_imeInitiallyOpen = open;
    bool const ready = open || (ImmSetOpenStatus(context, TRUE) && ImmGetOpenStatus(context));
    ImmReleaseContext(m_hwnd, context);
    return ready;
#else
    return false;
#endif
  }

  bool m_independent;
  bool m_nativeIme;
  bool& m_passed;
  SDL_Window* m_window = nullptr;
  Phase m_phase = Phase::GameBeforeImGui;
  Uint64 m_start = 0;
  unsigned m_updates = 0;
  unsigned m_handoverTick = 0;
  bool m_requestedFocus = false;
  bool m_imguiHasFocus = false;
  bool m_receivedPreedit = false;
  unsigned m_returnPresses = 0;
  unsigned m_unexpectedPresses = 0;
  String m_received;
  std::array<char, 32> m_imguiText{};
#ifdef STAR_SYSTEM_WINDOWS
  HWND m_hwnd = nullptr;
  std::optional<bool> m_imeInitiallyOpen;
#endif
};

}
}

int main(int argc, char** argv) {
  bool passed = false;
  bool independent = true;
  bool nativeIme = false;
  for (int argument = 1; argument < argc; ++argument) {
    auto value = std::string_view(argv[argument]);
    independent &= value != "--legacy";
    nativeIme |= value == "--native-ime";
  }
#ifndef STAR_SYSTEM_WINDOWS
  if (nativeIme) {
    std::cerr << "The native Japanese IME test requires Windows.\n";
    return 1;
  }
#endif
  int result = Star::runMainApplication(Star::make_unique<Star::TextInputOwnerTest>(independent, nativeIme, passed),
    Star::StringList(argc, argv));
  return result != 0 ? result : (passed ? 0 : 1);
}
