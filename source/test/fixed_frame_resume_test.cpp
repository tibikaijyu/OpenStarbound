#include "StarMainApplication.hpp"

#include "SDL3/SDL.h"
#include "imgui.h"

#include <windows.h>
#include <powerbase.h>
#include <powrprof.h>

#include <chrono>
#include <future>
#include <iostream>
#include <mutex>
#include <string>
#include <string_view>

namespace {

DEVICE_NOTIFY_SUBSCRIBE_PARAMETERS subscription{};
std::mutex subscriptionMutex;

void sendPowerEvent(ULONG event) {
  std::lock_guard<std::mutex> lock(subscriptionMutex);
  if (subscription.Callback)
    subscription.Callback(subscription.Context, event, nullptr);
}

}

// Capture the real application's callback at its Win32 registration boundary.
extern "C" DWORD WINAPI PowerRegisterSuspendResumeNotification(DWORD flags, HANDLE recipient, PHPOWERNOTIFY handle) {
  if (flags != DEVICE_NOTIFY_CALLBACK || !recipient || !handle)
    return ERROR_INVALID_PARAMETER;
  std::lock_guard<std::mutex> lock(subscriptionMutex);
  subscription = *static_cast<DEVICE_NOTIFY_SUBSCRIBE_PARAMETERS*>(recipient);
  *handle = &subscription;
  return ERROR_SUCCESS;
}

extern "C" DWORD WINAPI PowerUnregisterSuspendResumeNotification(HPOWERNOTIFY handle) {
  if (handle != &subscription)
    return ERROR_INVALID_HANDLE;
  std::lock_guard<std::mutex> lock(subscriptionMutex);
  subscription = {};
  return ERROR_SUCCESS;
}

namespace Star {
namespace {

constexpr char OldText[] = u8"\u53E4";
constexpr char NewText[] = u8"\u65B0";

class FixedFrameResumeTest : public Application {
public:
  FixedFrameResumeTest(bool& passed, bool delayedResume) : m_passed(passed), m_delayedResume(delayedResume) {}

  void applicationInit(ApplicationControllerPtr controller) override {
    Application::applicationInit(controller);
    controller->setApplicationTitle("Fixed-frame resume test");
    controller->setNormalWindow({640, 480});
    controller->setVSyncEnabled(false);
    controller->setTargetUpdateRate(8);
    controller->setMaxFrameSkip(5);
    controller->setAcceptingTextInput(true);
    if (!check(controller->setRenderFpsLimit(240, 240), "Independent render clock unavailable"))
      return;
    int count = 0;
    auto windows = SDL_GetWindows(&count);
    if (check(count == 1, "Expected a single SDL window"))
      m_windowId = SDL_GetWindowID(windows[0]);
    SDL_free(windows);
    ImGui::GetIO().IniFilename = nullptr;
  }

  void processInput(InputEvent const& event) override {
    if (auto key = event.ptr<KeyDownEvent>()) {
      if (key->key == Key::F8 || key->key == Key::F9)
        m_received += 'o';
      else if (key->key == Key::F10)
        m_received += 'd';
    } else if (auto key = event.ptr<KeyUpEvent>(); key && key->key == Key::F10) {
      m_received += 'u';
    } else if (auto text = event.ptr<TextInputEvent>()) {
      if (text->text == OldText)
        m_received += 'o';
      else if (text->text == NewText)
        m_received += 't';
    }
  }

  void systemResumed() override { ++m_resumes; }

  void update() override { ++m_updates; }

  void render() override {
    if (!m_windowId)
      return;
    if (m_resumeTask.valid()) {
      if (m_resumeTask.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
        if (m_resumes == 0)
          ++m_drawsBeforeResume;
        return;
      }
      m_resumeSentAt = m_resumeTask.get();
      if (!check(m_resumeSentAt != 0, "Could not queue fresh input from the power thread"))
        return;
    }
    if (m_resumeSentAt) {
      if (!check(m_resumes == 1, "Expected one resume reset before drawing")
          || !check(m_drawsBeforeResume == 0, "Rendered while waiting for the power resume callback")
          || !check(SDL_GetTicks() - m_resumeSentAt < 2500, "Timed out waiting for the first update after resume"))
        return;
      if (m_updates == m_beforeSuspend)
        return;
      if (check(m_updates == m_beforeSuspend + 1 && m_received == "dtu",
          "Expected one update with fresh input and no catch-up through suspension")
          && check(!ImGui::IsKeyDown(ImGuiKey_F8) && !ImGui::IsKeyDown(ImGuiKey_F9), "Stale input reached ImGui after resume")) {
        m_passed = true;
        std::cout << "One resume reset, no catch-up through suspension, and the first fresh key and text reached the next update.\n";
        appController()->quit();
      }
      return;
    }
    if (!m_beforeSuspend) {
      m_beforeSuspend = m_updates;
      check(pushKey(SDL_EVENT_KEY_DOWN, SDLK_F8, SDL_SCANCODE_F8), "Could not queue the pending key");
      return;
    }
    if (!check(m_updates == m_beforeSuspend && m_received.empty(), "Expected old input to be pending before suspension")
        || !check(subscription.Callback, "Application did not register a power callback"))
      return;

    if (!check(pushKey(SDL_EVENT_KEY_DOWN, SDLK_F9, SDL_SCANCODE_F9) && pushText(OldText), "Could not queue input before suspension"))
      return;
    sendPowerEvent(PBT_APMSUSPEND);
    auto resume = [this]() -> Uint64 {
      SDL_Delay(650);
      sendPowerEvent(PBT_APMRESUMEAUTOMATIC);
      sendPowerEvent(PBT_APMRESUMESUSPEND);
      if (pushKey(SDL_EVENT_KEY_DOWN, SDLK_F10, SDL_SCANCODE_F10) && pushText(NewText)
          && pushKey(SDL_EVENT_KEY_UP, SDLK_F10, SDL_SCANCODE_F10))
        return SDL_GetTicks();
      return 0;
    };
    if (m_delayedResume) {
      m_resumeTask = std::async(std::launch::async, resume);
    } else {
      m_resumeSentAt = resume();
      check(m_resumeSentAt != 0, "Could not queue fresh input after resume");
    }
  }

private:
  bool check(bool condition, char const* message) {
    if (!condition) {
      std::cerr << message << " (events: " << m_received << ", resumes: " << m_resumes << ", updates: " << m_updates << ")\n";
      appController()->quit();
    }
    return condition;
  }

  bool pushKey(SDL_EventType type, SDL_Keycode key, SDL_Scancode scancode) const {
    SDL_Event event{};
    event.type = type;
    event.key.windowID = m_windowId;
    event.key.key = key;
    event.key.scancode = scancode;
    event.key.down = type == SDL_EVENT_KEY_DOWN;
    return SDL_PushEvent(&event);
  }

  bool pushText(char const* text) const {
    SDL_Event event{};
    event.type = SDL_EVENT_TEXT_INPUT;
    event.text.windowID = m_windowId;
    event.text.text = text;
    return SDL_PushEvent(&event);
  }

  bool& m_passed;
  bool const m_delayedResume;
  SDL_WindowID m_windowId = 0;
  unsigned m_resumes = 0;
  unsigned m_updates = 0;
  unsigned m_beforeSuspend = 0;
  unsigned m_drawsBeforeResume = 0;
  Uint64 m_resumeSentAt = 0;
  std::string m_received;
  std::future<Uint64> m_resumeTask;
};

}
}

int main(int argc, char** argv) {
  bool passed = false;
  bool delayedResume = argc > 1 && std::string_view(argv[1]) == "--delayed-resume";
  int result = Star::runMainApplication(Star::make_unique<Star::FixedFrameResumeTest>(passed, delayedResume), Star::StringList(argc, argv));
  return result != 0 ? result : (passed ? 0 : 1);
}
