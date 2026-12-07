#include "StarMainApplication.hpp"
#include "StarPerformanceTelemetry.hpp"

#include "SDL3/SDL.h"
#include "imgui.h"

#include <filesystem>
#include <iostream>
#include <string>
#include <string_view>

namespace Star {
namespace {

constexpr char TestText[] = u8"\u56FA\u5B9A\u66F4\u65B0";
constexpr float TestMouseX = 83.0f;

enum class TestVSync { Off, Fixed, Adaptive };

class FixedFrameInputTest : public Application {
public:
  FixedFrameInputTest(bool& passed, bool presentDuringCatchup, bool alignTickPhase, TestVSync vsync)
    : m_passed(passed), m_presentDuringCatchup(presentDuringCatchup), m_alignTickPhase(alignTickPhase), m_vsync(vsync) {}

  void applicationInit(ApplicationControllerPtr controller) override {
    Application::applicationInit(controller);
    controller->setApplicationTitle("Fixed-frame input test");
    controller->setNormalWindow({640, 480});
    controller->setVSyncEnabled(m_vsync != TestVSync::Off, m_vsync == TestVSync::Adaptive);
    // Leave a wide window for observing a presentation-only frame.
    controller->setTargetUpdateRate(10);
    controller->setMaxFrameSkip(5);
    controller->setAcceptingTextInput(true);
    RenderPacingOptions pacing;
    pacing.presentDuringCatchup = m_presentDuringCatchup;
    pacing.alignTickPhase = m_alignTickPhase;
    if (!check(controller->setRenderFpsLimit(240, 120, pacing), "Independent render clock unavailable"))
      return;
    int count = 0;
    auto windows = SDL_GetWindows(&count);
    if (check(count == 1, "Expected a single SDL window"))
      m_windowId = SDL_GetWindowID(windows[0]);
    SDL_free(windows);
    ImGui::GetIO().IniFilename = nullptr;
    m_start = SDL_GetTicks();
  }

  void processInput(InputEvent const& event) override {
    if (auto key = event.ptr<KeyDownEvent>()) {
      if (key->key == Key::F9)
        m_events += 'd';
      else if (key->key == Key::F10)
        m_events += 'h';
      else if (key->key == Key::F11)
        m_events += 'i';
    } else if (auto key = event.ptr<KeyUpEvent>()) {
      if (key->key == Key::F9)
        m_events += 'u';
      else if (key->key == Key::F10)
        m_events += 'k';
      else if (key->key == Key::F11)
        m_events += 'j';
    } else if (auto text = event.ptr<TextInputEvent>(); text && text->text == TestText)
      m_events += 't';
    else if (auto mouse = event.ptr<MouseButtonDownEvent>(); mouse && std::abs(mouse->mousePosition.x() - m_testMousePixelX) < 0.01f)
      m_events += mouse->mouseButton == MouseButton::Left ? 'l' : '+';
    else if (auto mouse = event.ptr<MouseButtonUpEvent>(); mouse && std::abs(mouse->mousePosition.x() - m_testMousePixelX) < 0.01f)
      m_events += mouse->mouseButton == MouseButton::Left ? 'r' : '-';
  }

  void update() override {
    ++m_updates;
    if (!m_events.empty() && m_firstInputTick == 0)
      m_firstInputTick = m_updates;
    if (!m_released) {
      ImGui::SetNextFrameWantCaptureMouse(m_events.find('l') != std::string::npos);
      ImGui::SetNextFrameWantCaptureKeyboard(m_events.find('h') != std::string::npos);
    }
  }

  void render() override {
    if (!m_windowId || !check(SDL_GetTicks() - m_start < 3000, "Timed out waiting for the required frame sequence"))
      return;

    if (m_startTick == 0) {
      m_startTick = m_updates;
      pushKey(SDL_EVENT_KEY_DOWN);
      pushKey(SDL_EVENT_KEY_UP);
      SDL_Event text{};
      text.type = SDL_EVENT_TEXT_INPUT;
      text.text.windowID = m_windowId;
      text.text.text = TestText;
      push(text);
      pushMouse(SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_BUTTON_LEFT);
      pushKey(SDL_EVENT_KEY_DOWN, SDLK_F10, SDL_SCANCODE_F10);
    } else if (!m_delayed) {
      if (!check(m_updates == m_startTick && m_events.empty(), "Input was consumed before the next tick"))
        return;
      m_delayed = true;
      std::cout << "Observed an input-bearing poll followed by a zero-tick presentation.\n";
      SDL_Delay(350);
    } else if (!m_released) {
      unsigned minimumCatchup = m_presentDuringCatchup ? 2 : 3;
      if (!check(m_updates >= m_startTick + minimumCatchup, "Expected catch-up updates before drawing")
          || !check(m_events == "dutlh" && m_firstInputTick == m_startTick + 1, "Wrong input order or duplicate input during catch-up")
          || !check(ImGui::GetIO().WantCaptureMouse && ImGui::GetIO().WantCaptureKeyboard, "ImGui has not taken mouse and keyboard capture"))
        return;
      m_released = true;
      m_releaseTick = m_updates;
      std::cout << "First catch-up tick received both key edges, the ordered UTF-8 text, and the mouse press once.\n";
      pushMouse(SDL_EVENT_MOUSE_BUTTON_UP, SDL_BUTTON_LEFT);
      pushMouse(SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_BUTTON_RIGHT);
      pushKey(SDL_EVENT_KEY_UP, SDLK_F10, SDL_SCANCODE_F10);
      pushKey(SDL_EVENT_KEY_DOWN, SDLK_F11, SDL_SCANCODE_F11);
      ImGui::SetNextFrameWantCaptureMouse(false);
      ImGui::SetNextFrameWantCaptureKeyboard(false);
    } else if (m_updates > m_releaseTick && !m_uiButtonReleased) {
      if (!check(m_events == "dutlhrk", "Game presses did not pair with releases, or an ImGui press reached the game")
          || !check(!ImGui::GetIO().WantCaptureMouse && !ImGui::GetIO().WantCaptureKeyboard, "ImGui capture did not reset"))
        return;
      m_uiButtonReleased = true;
      m_releaseTick = m_updates;
      pushMouse(SDL_EVENT_MOUSE_BUTTON_UP, SDL_BUTTON_RIGHT);
      pushMouse(SDL_EVENT_MOUSE_BUTTON_UP, SDL_BUTTON_LEFT);
      pushKey(SDL_EVENT_KEY_UP, SDLK_F11, SDL_SCANCODE_F11);
      pushKey(SDL_EVENT_KEY_UP, SDLK_F10, SDL_SCANCODE_F10);
    } else if (m_updates > m_releaseTick) {
      if (check(m_events == "dutlhrk", "An ImGui-owned or duplicate release reached the game")) {
        m_passed = true;
        std::cout << "Game received its mouse and key releases; ImGui-owned presses and releases stayed with ImGui.\n";
        appController()->quit();
      }
    }
  }

private:
  bool check(bool condition, char const* message) {
    if (!condition) {
      std::cerr << message << " (events: " << m_events << ")\n";
      appController()->quit();
    }
    return condition;
  }

  void push(SDL_Event event) {
    if (!SDL_PushEvent(&event))
      check(false, SDL_GetError());
  }

  void pushKey(SDL_EventType type, SDL_Keycode key = SDLK_F9, SDL_Scancode scancode = SDL_SCANCODE_F9) {
    SDL_Event event{};
    event.type = type;
    event.key.windowID = m_windowId;
    event.key.key = key;
    event.key.scancode = scancode;
    event.key.down = type == SDL_EVENT_KEY_DOWN;
    push(event);
  }

  void pushMouse(SDL_EventType type, Uint8 button) {
    int width, height, pixelWidth, pixelHeight;
    auto window = SDL_GetWindowFromID(m_windowId);
    if (SDL_GetWindowSize(window, &width, &height) && width > 0
        && SDL_GetWindowSizeInPixels(window, &pixelWidth, &pixelHeight))
      m_testMousePixelX = TestMouseX * pixelWidth / width;
    SDL_Event event{};
    event.type = type;
    event.button.windowID = m_windowId;
    event.button.button = button;
    event.button.down = type == SDL_EVENT_MOUSE_BUTTON_DOWN;
    event.button.x = TestMouseX;
    event.button.y = 64.0f;
    push(event);
  }

  bool& m_passed;
  bool const m_presentDuringCatchup;
  bool const m_alignTickPhase;
  TestVSync const m_vsync;
  SDL_WindowID m_windowId = 0;
  float m_testMousePixelX = TestMouseX;
  Uint64 m_start = 0;
  unsigned m_updates = 0;
  unsigned m_startTick = 0;
  unsigned m_firstInputTick = 0;
  unsigned m_releaseTick = 0;
  bool m_delayed = false;
  bool m_released = false;
  bool m_uiButtonReleased = false;
  std::string m_events;
};

}
}

int main(int argc, char** argv) {
  bool passed = false;
  bool presentDuringCatchup = argc > 1 && std::string_view(argv[1]) == "--present-during-catchup";
  bool alignTickPhase = argc > 1 && std::string_view(argv[1]) == "--tick-phase-alignment";
  Star::TestVSync vsync = Star::TestVSync::Off;
  if (presentDuringCatchup || alignTickPhase) {
    if (presentDuringCatchup && argc == 4 && std::string_view(argv[3]) == "fixed")
      vsync = Star::TestVSync::Fixed;
    else if (presentDuringCatchup && argc == 4 && std::string_view(argv[3]) == "adaptive")
      vsync = Star::TestVSync::Adaptive;
    if (argc < 3 || argc > 4 || (argc == 4 && vsync == Star::TestVSync::Off)
        || !Star::PerformanceTelemetry::start(std::filesystem::u8path(argv[2]))) {
      std::cerr << "Expected --present-during-catchup <new capture directory> [fixed|adaptive] or "
                   "--tick-phase-alignment <new capture directory>.\n";
      return 1;
    }
  }
  int result = Star::runMainApplication(Star::make_unique<Star::FixedFrameInputTest>(passed, presentDuringCatchup, alignTickPhase, vsync),
      Star::StringList(argc, argv));
  return result != 0 ? result : (passed ? 0 : 1);
}
