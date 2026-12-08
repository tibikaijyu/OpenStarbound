#include "StarMainApplication.hpp"
#include "StarLogging.hpp"
#include "StarSignalHandler.hpp"
#include "StarTickRateMonitor.hpp"
#include "StarFixedFrameClock.hpp"
#include "StarRenderer_opengl.hpp"
#include "StarTtlCache.hpp"
#include "StarImage.hpp"
#include "StarImageProcessing.hpp"
#include "StarMap.hpp"
#include "StarPerformanceTelemetry.hpp"
#include "StarTextComposition.hpp"

#include <array>
#include <bitset>
#include <mutex>
#include <optional>

#include "SDL3/SDL.h"
#include "StarPlatformServices_pc.hpp"

#ifdef STAR_SYSTEM_WINDOWS
#include <dwmapi.h>
#include <objidl.h>
#include <powerbase.h>
#include <powrprof.h>
#include <ShlObj_core.h>
#include "StarWindowsVSyncPhase.hpp"
#endif

#include "imgui.h"
#include "imgui_internal.h"
#include "imgui_impl_sdl3.h"
#include "imgui_impl_opengl3.h"

namespace Star {

#ifdef STAR_SYSTEM_WINDOWS
static bool copyDibToClipboard(const uint8_t* buf, unsigned int width, unsigned int height) {
  size_t size = (size_t)(width * height * 4u);

  BITMAPV5HEADER hV5{};
  hV5.bV5Size = sizeof(hV5);
  hV5.bV5SizeImage = size;
  hV5.bV5Width = width;
  hV5.bV5Height = height;
  hV5.bV5Planes = 1;
  hV5.bV5BitCount = 32;
  hV5.bV5Compression = BI_RGB;
  hV5.bV5RedMask   = 0x00FF0000;
  hV5.bV5GreenMask = 0x0000FF00;
  hV5.bV5BlueMask  = 0x000000FF;
  hV5.bV5AlphaMask = 0xFF000000;
  hV5.bV5CSType = LCS_WINDOWS_COLOR_SPACE;
  hV5.bV5Intent = LCS_GM_GRAPHICS;
  if (HGLOBAL handle = GlobalAlloc(GMEM_MOVEABLE, sizeof(hV5) + size)) {
    if (auto dst = (char*)GlobalLock(handle)) {
      memcpy(dst, &hV5, sizeof(hV5));
      unsigned int sizeI = width * height;
      unsigned int* data = (unsigned int*)buf;
      unsigned int* rgba = (unsigned int*)(dst + sizeof(hV5));
      for (unsigned int x = 0; x != sizeI; ++x) {
        unsigned int c = data[x];
        unsigned int v = c & 0xFF00FF00; // a and g
        v |= c << 16 & 0x00FF0000;       // r
        v |= c >> 16 & 0x000000FF;       // b
        rgba[x] = v;
      }
      GlobalUnlock(handle);
    }

    SetClipboardData(CF_DIBV5, handle);
    return true;
  }

  return false;
}

static bool copyPngToClipboard(void* buf, size_t size) {
  if (HGLOBAL handle = GlobalAlloc(GMEM_MOVEABLE, size)) {
    if (auto dst = (char*)GlobalLock(handle)) {
      memcpy(dst, buf, size);
      GlobalUnlock(handle);
    }
    SetClipboardData(RegisterClipboardFormatA("PNG"), handle);
    return true;
  }
  return false;
}

static bool duringClipboard(SDL_Window* window, std::function<void()> task) {
  auto props = SDL_GetWindowProperties(window);
  auto handle = (HWND)SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WIN32_HWND_POINTER, NULL);
  if (!handle || !OpenClipboard(handle))
    return false;
  EmptyClipboard();
  task();
  CloseClipboard();
  return true;
}

static bool copyFileToClipboard(String const& path) {
  DROPFILES drop{};
  drop.pFiles = sizeof(DROPFILES);
  drop.pt = {0, 0};
  drop.fNC = false;
  drop.fWide = true;
  auto wide = path.wstring();
  wide.push_back(0);
  wide.push_back(0);
  size_t wideSize = wide.size() * sizeof(std::wstring::value_type);
  if (HGLOBAL handle = GlobalAlloc(GMEM_MOVEABLE, sizeof(DROPFILES) + wideSize)) {
    if (auto dst = (char*)GlobalLock(handle)) {
      memcpy(dst, &drop, sizeof(drop));
      memcpy(dst + sizeof(DROPFILES), wide.data(), wideSize);
      GlobalUnlock(handle);
    }
    SetClipboardData(CF_HDROP, handle);
    return true;
  }
  return false;
}
#endif

Maybe<Key> keyFromSdlKeyCode(SDL_Keycode sym) {
  static HashMap<int, Key> KeyCodeMap{
    {SDLK_BACKSPACE, Key::Backspace},
    {SDLK_TAB, Key::Tab},
    {SDLK_CLEAR, Key::Clear},
    {SDLK_RETURN, Key::Return},
    {SDLK_PAUSE, Key::Pause},
    {SDLK_ESCAPE, Key::Escape},
    {SDLK_SPACE, Key::Space},
    {SDLK_EXCLAIM, Key::Exclaim},
    {SDLK_DBLAPOSTROPHE, Key::QuotedBL},
    {SDLK_HASH, Key::Hash},
    {SDLK_DOLLAR, Key::Dollar},
    {SDLK_AMPERSAND, Key::Ampersand},
    {SDLK_APOSTROPHE, Key::Quote},
    {SDLK_LEFTPAREN, Key::LeftParen},
    {SDLK_RIGHTPAREN, Key::RightParen},
    {SDLK_ASTERISK, Key::Asterisk},
    {SDLK_PLUS, Key::Plus},
    {SDLK_COMMA, Key::Comma},
    {SDLK_MINUS, Key::Minus},
    {SDLK_PERIOD, Key::Period},
    {SDLK_SLASH, Key::Slash},
    {SDLK_0, Key::Zero},
    {SDLK_1, Key::One},
    {SDLK_2, Key::Two},
    {SDLK_3, Key::Three},
    {SDLK_4, Key::Four},
    {SDLK_5, Key::Five},
    {SDLK_6, Key::Six},
    {SDLK_7, Key::Seven},
    {SDLK_8, Key::Eight},
    {SDLK_9, Key::Nine},
    {SDLK_COLON, Key::Colon},
    {SDLK_SEMICOLON, Key::Semicolon},
    {SDLK_LESS, Key::Less},
    {SDLK_EQUALS, Key::Equals},
    {SDLK_GREATER, Key::Greater},
    {SDLK_QUESTION, Key::Question},
    {SDLK_AT, Key::At},
    {SDLK_LEFTBRACKET, Key::LeftBracket},
    {SDLK_BACKSLASH, Key::Backslash},
    {SDLK_RIGHTBRACKET, Key::RightBracket},
    {SDLK_CARET, Key::Caret},
    {SDLK_UNDERSCORE, Key::Underscore},
    {SDLK_GRAVE, Key::Backquote},
    {SDLK_A, Key::A},
    {SDLK_B, Key::B},
    {SDLK_C, Key::C},
    {SDLK_D, Key::D},
    {SDLK_E, Key::E},
    {SDLK_F, Key::F},
    {SDLK_G, Key::G},
    {SDLK_H, Key::H},
    {SDLK_I, Key::I},
    {SDLK_J, Key::J},
    {SDLK_K, Key::K},
    {SDLK_L, Key::L},
    {SDLK_M, Key::M},
    {SDLK_N, Key::N},
    {SDLK_O, Key::O},
    {SDLK_P, Key::P},
    {SDLK_Q, Key::Q},
    {SDLK_R, Key::R},
    {SDLK_S, Key::S},
    {SDLK_T, Key::T},
    {SDLK_U, Key::U},
    {SDLK_V, Key::V},
    {SDLK_W, Key::W},
    {SDLK_X, Key::X},
    {SDLK_Y, Key::Y},
    {SDLK_Z, Key::Z},
    {SDLK_DELETE, Key::Delete},
    {SDLK_KP_0, Key::Keypad0},
    {SDLK_KP_1, Key::Keypad1},
    {SDLK_KP_2, Key::Keypad2},
    {SDLK_KP_3, Key::Keypad3},
    {SDLK_KP_4, Key::Keypad4},
    {SDLK_KP_5, Key::Keypad5},
    {SDLK_KP_6, Key::Keypad6},
    {SDLK_KP_7, Key::Keypad7},
    {SDLK_KP_8, Key::Keypad8},
    {SDLK_KP_9, Key::Keypad9},
    {SDLK_KP_PERIOD, Key::KeypadPeriod},
    {SDLK_KP_DIVIDE, Key::KeypadDivide},
    {SDLK_KP_MULTIPLY, Key::KeypadMultiply},
    {SDLK_KP_MINUS, Key::KeypadMinus},
    {SDLK_KP_PLUS, Key::KeypadPlus},
    {SDLK_KP_ENTER, Key::KeypadEnter},
    {SDLK_KP_EQUALS, Key::KeypadEquals},
    {SDLK_UP, Key::Up},
    {SDLK_DOWN, Key::Down},
    {SDLK_RIGHT, Key::Right},
    {SDLK_LEFT, Key::Left},
    {SDLK_INSERT, Key::Insert},
    {SDLK_HOME, Key::Home},
    {SDLK_END, Key::End},
    {SDLK_PAGEUP, Key::PageUp},
    {SDLK_PAGEDOWN, Key::PageDown},
    {SDLK_F1, Key::F1},
    {SDLK_F2, Key::F2},
    {SDLK_F3, Key::F3},
    {SDLK_F4, Key::F4},
    {SDLK_F5, Key::F5},
    {SDLK_F6, Key::F6},
    {SDLK_F7, Key::F7},
    {SDLK_F8, Key::F8},
    {SDLK_F9, Key::F9},
    {SDLK_F10, Key::F10},
    {SDLK_F11, Key::F11},
    {SDLK_F12, Key::F12},
    {SDLK_F13, Key::F13},
    {SDLK_F14, Key::F14},
    {SDLK_F15, Key::F15},
    {SDLK_F16, Key::F16},
    {SDLK_F17, Key::F17},
    {SDLK_F18, Key::F18},
    {SDLK_F19, Key::F19},
    {SDLK_F20, Key::F20},
    {SDLK_F21, Key::F21},
    {SDLK_F22, Key::F22},
    {SDLK_F23, Key::F23},
    {SDLK_F24, Key::F24},
    {SDLK_NUMLOCKCLEAR, Key::NumLock},
    {SDLK_CAPSLOCK, Key::CapsLock},
    {SDLK_SCROLLLOCK, Key::ScrollLock},
    {SDLK_RSHIFT, Key::RShift},
    {SDLK_LSHIFT, Key::LShift},
    {SDLK_RCTRL, Key::RCtrl},
    {SDLK_LCTRL, Key::LCtrl},
    {SDLK_RALT, Key::RAlt},
    {SDLK_LALT, Key::LAlt},
    {SDLK_RGUI, Key::RGui},
    {SDLK_LGUI, Key::LGui},
    {SDLK_MODE, Key::AltGr},
    {SDLK_APPLICATION, Key::Compose},
    {SDLK_HELP, Key::Help},
    {SDLK_PRINTSCREEN, Key::PrintScreen},
    {SDLK_SYSREQ, Key::SysReq},
    {SDLK_PAUSE, Key::Pause},
    {SDLK_MENU, Key::Menu},
    {SDLK_POWER, Key::Power}
  };

  return KeyCodeMap.maybe(sym);
}

Maybe<Key> keyFromSdlScancode(SDL_Scancode scancode) {
  static HashMap<int, Key> ScanCodeMap{
  {SDL_SCANCODE_A, Key::A},
  {SDL_SCANCODE_B, Key::B},
  {SDL_SCANCODE_C, Key::C},
  {SDL_SCANCODE_D, Key::D},
  {SDL_SCANCODE_E, Key::E},
  {SDL_SCANCODE_F, Key::F},
  {SDL_SCANCODE_G, Key::G},
  {SDL_SCANCODE_H, Key::H},
  {SDL_SCANCODE_I, Key::I},
  {SDL_SCANCODE_J, Key::J},
  {SDL_SCANCODE_K, Key::K},
  {SDL_SCANCODE_L, Key::L},
  {SDL_SCANCODE_M, Key::M},
  {SDL_SCANCODE_N, Key::N},
  {SDL_SCANCODE_O, Key::O},
  {SDL_SCANCODE_P, Key::P},
  {SDL_SCANCODE_Q, Key::Q},
  {SDL_SCANCODE_R, Key::R},
  {SDL_SCANCODE_S, Key::S},
  {SDL_SCANCODE_T, Key::T},
  {SDL_SCANCODE_U, Key::U},
  {SDL_SCANCODE_V, Key::V},
  {SDL_SCANCODE_W, Key::W},
  {SDL_SCANCODE_X, Key::X},
  {SDL_SCANCODE_Y, Key::Y},
  {SDL_SCANCODE_Z, Key::Z},
  {SDL_SCANCODE_0, Key::Zero},
  {SDL_SCANCODE_1, Key::One},
  {SDL_SCANCODE_2, Key::Two},
  {SDL_SCANCODE_3, Key::Three},
  {SDL_SCANCODE_4, Key::Four},
  {SDL_SCANCODE_5, Key::Five},
  {SDL_SCANCODE_6, Key::Six},
  {SDL_SCANCODE_7, Key::Seven},
  {SDL_SCANCODE_8, Key::Eight},
  {SDL_SCANCODE_9, Key::Nine},
  {SDL_SCANCODE_MINUS, Key::Minus},
  {SDL_SCANCODE_EQUALS, Key::Equals},
  {SDL_SCANCODE_LEFTBRACKET, Key::LeftBracket},
  {SDL_SCANCODE_RIGHTBRACKET, Key::RightBracket},
  {SDL_SCANCODE_BACKSLASH, Key::Backslash},
  {SDL_SCANCODE_SEMICOLON, Key::Semicolon},
  {SDL_SCANCODE_APOSTROPHE, Key::Quote},
  {SDL_SCANCODE_GRAVE, Key::Backquote},
  {SDL_SCANCODE_COMMA, Key::Comma},
  {SDL_SCANCODE_PERIOD, Key::Period},
  {SDL_SCANCODE_SLASH, Key::Slash},
  {SDL_SCANCODE_BACKSPACE, Key::Backspace},
  {SDL_SCANCODE_TAB, Key::Tab},
  {SDL_SCANCODE_RETURN, Key::Return},
  {SDL_SCANCODE_ESCAPE, Key::Escape},
  {SDL_SCANCODE_SPACE, Key::Space},
  {SDL_SCANCODE_DELETE, Key::Delete},
  {SDL_SCANCODE_INSERT, Key::Insert},
  {SDL_SCANCODE_HOME, Key::Home},
  {SDL_SCANCODE_END, Key::End},
  {SDL_SCANCODE_PAGEUP, Key::PageUp},
  {SDL_SCANCODE_PAGEDOWN, Key::PageDown},
  {SDL_SCANCODE_UP, Key::Up},
  {SDL_SCANCODE_DOWN, Key::Down},
  {SDL_SCANCODE_LEFT, Key::Left},
  {SDL_SCANCODE_RIGHT, Key::Right},
  {SDL_SCANCODE_F1, Key::F1},
  {SDL_SCANCODE_F2, Key::F2},
  {SDL_SCANCODE_F3, Key::F3},
  {SDL_SCANCODE_F4, Key::F4},
  {SDL_SCANCODE_F5, Key::F5},
  {SDL_SCANCODE_F6, Key::F6},
  {SDL_SCANCODE_F7, Key::F7},
  {SDL_SCANCODE_F8, Key::F8},
  {SDL_SCANCODE_F9, Key::F9},
  {SDL_SCANCODE_F10, Key::F10},
  {SDL_SCANCODE_F11, Key::F11},
  {SDL_SCANCODE_F12, Key::F12},
  {SDL_SCANCODE_F13, Key::F13},
  {SDL_SCANCODE_F14, Key::F14},
  {SDL_SCANCODE_F15, Key::F15},
  {SDL_SCANCODE_F16, Key::F16},
  {SDL_SCANCODE_F17, Key::F17},
  {SDL_SCANCODE_F18, Key::F18},
  {SDL_SCANCODE_F19, Key::F19},
  {SDL_SCANCODE_F20, Key::F20},
  {SDL_SCANCODE_F21, Key::F21},
  {SDL_SCANCODE_F22, Key::F22},
  {SDL_SCANCODE_F23, Key::F23},
  {SDL_SCANCODE_F24, Key::F24},
  {SDL_SCANCODE_KP_0, Key::Keypad0},
  {SDL_SCANCODE_KP_1, Key::Keypad1},
  {SDL_SCANCODE_KP_2, Key::Keypad2},
  {SDL_SCANCODE_KP_3, Key::Keypad3},
  {SDL_SCANCODE_KP_4, Key::Keypad4},
  {SDL_SCANCODE_KP_5, Key::Keypad5},
  {SDL_SCANCODE_KP_6, Key::Keypad6},
  {SDL_SCANCODE_KP_7, Key::Keypad7},
  {SDL_SCANCODE_KP_8, Key::Keypad8},
  {SDL_SCANCODE_KP_9, Key::Keypad9},
  {SDL_SCANCODE_KP_PERIOD, Key::KeypadPeriod},
  {SDL_SCANCODE_KP_DIVIDE, Key::KeypadDivide},
  {SDL_SCANCODE_KP_MULTIPLY, Key::KeypadMultiply},
  {SDL_SCANCODE_KP_MINUS, Key::KeypadMinus},
  {SDL_SCANCODE_KP_PLUS, Key::KeypadPlus},
  {SDL_SCANCODE_KP_ENTER, Key::KeypadEnter},
  {SDL_SCANCODE_KP_EQUALS, Key::KeypadEquals},
  {SDL_SCANCODE_LCTRL, Key::LCtrl},
  {SDL_SCANCODE_RCTRL, Key::RCtrl},
  {SDL_SCANCODE_LSHIFT, Key::LShift},
  {SDL_SCANCODE_RSHIFT, Key::RShift},
  {SDL_SCANCODE_LALT, Key::LAlt},
  {SDL_SCANCODE_RALT, Key::RAlt},
  {SDL_SCANCODE_LGUI, Key::LGui},
  {SDL_SCANCODE_RGUI, Key::RGui},
  {SDL_SCANCODE_MODE, Key::AltGr},
  {SDL_SCANCODE_CAPSLOCK, Key::CapsLock},
  {SDL_SCANCODE_NUMLOCKCLEAR, Key::NumLock},
  {SDL_SCANCODE_SCROLLLOCK, Key::ScrollLock},
  {SDL_SCANCODE_PRINTSCREEN, Key::PrintScreen},
  {SDL_SCANCODE_PAUSE, Key::Pause},
  {SDL_SCANCODE_MENU, Key::Menu},
  {SDL_SCANCODE_APPLICATION, Key::Compose},
  {SDL_SCANCODE_POWER, Key::Power},
  {SDL_SCANCODE_HELP, Key::Help},
  {SDL_SCANCODE_SYSREQ, Key::SysReq},
  };

  return ScanCodeMap.maybe(scancode);
}

KeyMod keyModsFromSdlKeyMods(uint16_t mod) {
  return static_cast<KeyMod>(mod);
}

MouseButton mouseButtonFromSdlMouseButton(uint8_t button) {
  switch (button) {
    case SDL_BUTTON_LEFT: return MouseButton::Left;
    case SDL_BUTTON_MIDDLE: return MouseButton::Middle;
    case SDL_BUTTON_RIGHT: return MouseButton::Right;
    case SDL_BUTTON_X1: return MouseButton::FourthButton;
    default: return MouseButton::FifthButton;
  }
}

WindowMode windowModeFromSdlFlags(SDL_WindowFlags flags) {
  if (flags & SDL_WINDOW_MAXIMIZED)
    return WindowMode::Maximized;
  if (flags & SDL_WINDOW_FULLSCREEN)
    return WindowMode::Fullscreen;
  if (flags & SDL_WINDOW_BORDERLESS)
    return WindowMode::Borderless;
  return WindowMode::Normal;
}

ControllerAxis controllerAxisFromSdlControllerAxis(uint8_t axis) {
  switch (axis) {
    case SDL_GAMEPAD_AXIS_LEFTX : return ControllerAxis::LeftX;
    case SDL_GAMEPAD_AXIS_LEFTY : return ControllerAxis::LeftY;
    case SDL_GAMEPAD_AXIS_RIGHTX : return ControllerAxis::RightX;
    case SDL_GAMEPAD_AXIS_RIGHTY : return ControllerAxis::RightY;
    case SDL_GAMEPAD_AXIS_LEFT_TRIGGER : return ControllerAxis::TriggerLeft;
    case SDL_GAMEPAD_AXIS_RIGHT_TRIGGER : return ControllerAxis::TriggerRight;
    default: return ControllerAxis::Invalid;
  }
}

ControllerButton controllerButtonFromSdlControllerButton(uint8_t button) {
  switch (button) {
    case SDL_GAMEPAD_BUTTON_SOUTH : return ControllerButton::A;
    case SDL_GAMEPAD_BUTTON_EAST : return ControllerButton::B;
    case SDL_GAMEPAD_BUTTON_WEST : return ControllerButton::X;
    case SDL_GAMEPAD_BUTTON_NORTH : return ControllerButton::Y;
    case SDL_GAMEPAD_BUTTON_BACK : return ControllerButton::Back;
    case SDL_GAMEPAD_BUTTON_GUIDE : return ControllerButton::Guide;
    case SDL_GAMEPAD_BUTTON_START : return ControllerButton::Start;
    case SDL_GAMEPAD_BUTTON_LEFT_STICK : return ControllerButton::LeftStick;
    case SDL_GAMEPAD_BUTTON_RIGHT_STICK : return ControllerButton::RightStick;
    case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER : return ControllerButton::LeftShoulder;
    case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER : return ControllerButton::RightShoulder;
    case SDL_GAMEPAD_BUTTON_DPAD_UP : return ControllerButton::DPadUp;
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN : return ControllerButton::DPadDown;
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT : return ControllerButton::DPadLeft;
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT : return ControllerButton::DPadRight;
    case SDL_GAMEPAD_BUTTON_MISC1 : return ControllerButton::Misc1;
    case SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1 : return ControllerButton::Paddle1;
    case SDL_GAMEPAD_BUTTON_LEFT_PADDLE1 : return ControllerButton::Paddle2;
    case SDL_GAMEPAD_BUTTON_RIGHT_PADDLE2 : return ControllerButton::Paddle3;
    case SDL_GAMEPAD_BUTTON_LEFT_PADDLE2 : return ControllerButton::Paddle4;
    case SDL_GAMEPAD_BUTTON_TOUCHPAD : return ControllerButton::Touchpad;
    default: return ControllerButton::Invalid;
  }
}

namespace {

class PerformanceGpuTimer {
public:
  explicit PerformanceGpuTimer(bool enabled) {
    if (!enabled || !(GLEW_VERSION_3_3 || GLEW_ARB_timer_query))
      return;
    GLint bits = 0;
    glGetQueryiv(GL_TIMESTAMP, GL_QUERY_COUNTER_BITS, &bits);
    if (bits == 0)
      return;
    glGenQueries(m_queries.size(), m_queries.data());
    m_supported = true;
  }

  ~PerformanceGpuTimer() {
    if (m_supported)
      glDeleteQueries(m_queries.size(), m_queries.data());
  }

  void begin(std::uint64_t frame) {
    if (!m_supported)
      return;
    auto const index = frame % m_frames.size();
    if (m_frames[index]) {
      GLint ready = GL_FALSE;
      glGetQueryObjectiv(m_queries[2 * index + 1], GL_QUERY_RESULT_AVAILABLE, &ready);
      if (ready != GL_TRUE)
        return;
      GLuint64 start = 0;
      GLuint64 end = 0;
      glGetQueryObjectui64v(m_queries[2 * index], GL_QUERY_RESULT, &start);
      glGetQueryObjectui64v(m_queries[2 * index + 1], GL_QUERY_RESULT, &end);
      if (end >= start)
        PerformanceTelemetry::recordGpuTime(*m_frames[index], end - start);
    }
    glQueryCounter(m_queries[2 * index], GL_TIMESTAMP);
    m_frames[index] = frame;
  }

  void end(std::uint64_t frame) {
    auto const index = frame % m_frames.size();
    if (m_supported && m_frames[index] && *m_frames[index] == frame)
      glQueryCounter(m_queries[2 * index + 1], GL_TIMESTAMP);
  }

private:
  std::array<std::optional<std::uint64_t>, 16> m_frames{};
  std::array<GLuint, 2 * 16> m_queries{};
  bool m_supported = false;
};

class FrameSubmissionQueue {
public:
  ~FrameSubmissionQueue() { clear(); }

  bool ready(bool allowSynchronousFallback = true) {
    if (m_synchronous)
      return allowSynchronousFallback;
    if (m_count < m_fences.size())
      return true;
    auto status = glClientWaitSync(m_fences[m_head], 0, 0);
    if (status == GL_TIMEOUT_EXPIRED || (status == GL_WAIT_FAILED && !allowSynchronousFallback))
      return false;
    if (status == GL_WAIT_FAILED) {
      useSynchronousFallback();
    } else {
      glDeleteSync(m_fences[m_head]);
      m_head = (m_head + 1) % m_fences.size();
      --m_count;
    }
    return true;
  }

  void submitted() {
    if (m_synchronous) {
      glFinish();
      return;
    }
    auto fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    if (!fence) {
      useSynchronousFallback();
      return;
    }
    m_fences[(m_head + m_count) % m_fences.size()] = fence;
    ++m_count;
    glFlush();
  }

private:
  void clear() {
    while (m_count) {
      glDeleteSync(m_fences[m_head]);
      m_head = (m_head + 1) % m_fences.size();
      --m_count;
    }
  }

  void useSynchronousFallback() {
    Logger::warn("Application: GPU fence failed; synchronizing frame submissions");
    glFinish();
    clear();
    m_synchronous = true;
  }

  std::array<GLsync, 2> m_fences{};
  size_t m_head = 0;
  size_t m_count = 0;
  bool m_synchronous = false;
};

#ifdef STAR_SYSTEM_WINDOWS
class PowerNotifications {
public:
  explicit PowerNotifications(bool enabled) {
    if (enabled) {
      DWORD status = PowerRegisterSuspendResumeNotification(DEVICE_NOTIFY_CALLBACK, &m_subscription, &m_handle);
      if (status != ERROR_SUCCESS)
        Logger::warn("Application: could not register suspend/resume notifications ({})", status);
    }
  }

  ~PowerNotifications() {
    if (m_handle)
      PowerUnregisterSuspendResumeNotification(m_handle);
  }

  struct State {
    bool suspended;
    std::optional<std::pair<FixedFrameClock::Time, FixedFrameClock::Time>> interval;
  };

  State poll() {
    std::lock_guard<std::mutex> lock(m_mutex);
    return {m_suspendedAt.has_value(), std::exchange(m_interval, std::nullopt)};
  }

private:
  static ULONG CALLBACK notify(void* context, ULONG event, void*) {
    auto& state = *static_cast<PowerNotifications*>(context);
    auto now = static_cast<FixedFrameClock::Time>(SDL_GetTicksNS());
    std::lock_guard<std::mutex> lock(state.m_mutex);
    if (event == PBT_APMSUSPEND) {
      if (!state.m_suspendedAt)
        state.m_suspendedAt = now;
    } else if ((event == PBT_APMRESUMEAUTOMATIC || event == PBT_APMRESUMESUSPEND) && state.m_suspendedAt) {
      state.m_interval.emplace(*state.m_suspendedAt, now);
      state.m_suspendedAt.reset();
    }
    return ERROR_SUCCESS;
  }

  std::mutex m_mutex;
  std::optional<FixedFrameClock::Time> m_suspendedAt;
  std::optional<std::pair<FixedFrameClock::Time, FixedFrameClock::Time>> m_interval;
  DEVICE_NOTIFY_SUBSCRIBE_PARAMETERS m_subscription{&notify, this};
  HPOWERNOTIFY m_handle = nullptr;
};
#endif

}

class SdlPlatform {
public:
  SdlPlatform(ApplicationUPtr application, StringList cmdLineArgs) {
    m_application = std::move(application);

    // extract application path from command line args
    String applicationPath = cmdLineArgs.first();
    cmdLineArgs = cmdLineArgs.slice(1);

    StringList platformArguments;
    eraseWhere(cmdLineArgs, [&platformArguments](String& argument) {
        if (argument.beginsWith("+platform")) {
          platformArguments.append(std::move(argument));
          return true;
        }
        return false;
      });

    SDL_SetAppMetadataProperty(SDL_PROP_APP_METADATA_NAME_STRING, "OpenStarbound");
    SDL_SetAppMetadataProperty(SDL_PROP_APP_METADATA_IDENTIFIER_STRING, "io.github.openstarbound.openstarbound");
    SDL_SetAppMetadataProperty(SDL_PROP_APP_METADATA_URL_STRING, "https://github.com/OpenStarbound/OpenStarbound");
    SDL_SetAppMetadataProperty(SDL_PROP_APP_METADATA_TYPE_STRING, "game");

    SDL_SetHint(SDL_HINT_IME_IMPLEMENTED_UI, "composition");
    Logger::info("Application: SDL compile version {}, runtime version {}", SDL_VERSION, SDL_GetVersion());
    Logger::info("Application: Initializing SDL");
    if (!SDL_Init(0))
      throw ApplicationException(strf("Couldn't initialize SDL: {}", SDL_GetError()));

    if (auto basePath = SDL_GetBasePath())
      File::changeDirectory(basePath);

    m_signalHandler.setHandleInterrupt(true);
    m_signalHandler.setHandleFatal(true);

    try {
      Logger::info("Application: startup...");
      m_application->startup(cmdLineArgs);
    } catch (std::exception const& e) {
      throw ApplicationException("Application threw exception during startup", e);
    }

#ifdef STAR_SYSTEM_LINUX
    SDL_SetHint(SDL_HINT_VIDEO_WAYLAND_SCALE_TO_DISPLAY, "1");
#endif
    
    Logger::info("Application: Initializing SDL Video");
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO))
      throw ApplicationException(strf("Couldn't initialize SDL Video: {}", SDL_GetError()));

    m_videoDriver = SDL_GetCurrentVideoDriver();
    Logger::info("Application: using Video Driver '{}'", m_videoDriver);

    Logger::info("Application: Initializing SDL Controller");
    if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD))
      throw ApplicationException(strf("Couldn't initialize SDL Controller: {}", SDL_GetError()));

    Logger::info("Application: Initializing SDL Audio");
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO))
      throw ApplicationException(strf("Couldn't initialize SDL Audio: {}", SDL_GetError()));

    m_audioDriver = SDL_GetCurrentAudioDriver();
    Logger::info("Application: using Audio Driver '{}'", m_audioDriver);

    SDL_SetJoystickEventsEnabled(true);

    m_platformServices = PcPlatformServices::create(applicationPath, platformArguments);
    if (!m_platformServices)
      Logger::info("Application: No platform services available");

    Logger::info("Application: Creating SDL window");
#ifdef STAR_SYSTEM_MACOS
    m_sdlWindow = SDL_CreateWindow(m_windowTitle.utf8Ptr(), m_windowSize[0], m_windowSize[1], SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE);
#else
    m_sdlWindow = SDL_CreateWindow(m_windowTitle.utf8Ptr(), m_windowSize[0], m_windowSize[1], SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
#endif
    if (!m_sdlWindow)
      throw ApplicationException::format("Application: Could not create SDL Window: {}", SDL_GetError());
    
#ifndef STAR_SYSTEM_MACOS
    m_displayScale = SDL_GetWindowDisplayScale(m_sdlWindow);
#endif
    
#ifdef STAR_SYSTEM_LINUX
    if (File::isFile(".icon/openstarbound.png")) {
      auto device = File::open(".icon/openstarbound.png", IOMode::Read);
      if (device && Image::isPng(device)) {
        Image img = Image::readPng(device);

        Image conv = img.convert(PixelFormat::RGBA32);

        Image flipped = processImageOperations(
          List<ImageOperation>{ FlipImageOperation{ FlipImageOperation::Mode::FlipY } },
          conv
        );

        SDL_PixelFormat sdlFmt = static_cast<SDL_PixelFormat>(SDL_PIXELFORMAT_ABGR8888);

        int w = static_cast<int>(flipped.width());
        int h = static_cast<int>(flipped.height());
        int pitch = static_cast<int>(flipped.bytesPerPixel() * flipped.width());

        SDL_Surface* iconSurface = SDL_CreateSurfaceFrom(
          w,
          h,
          sdlFmt,
          (void*)flipped.data(),
          pitch
        );

        if (iconSurface) {
          SDL_SetWindowIcon(m_sdlWindow, iconSurface);
          SDL_DestroySurface(iconSurface);
        } else {
          Logger::warn("Could not create SDL surface for icon '{}': {}", ".icon/openstarbound.png", SDL_GetError());
        }
      }

      // Get XDG Icons Directory following XDG Base Directory Specification
      String XdgIconsPath;
      const char* XdgDataHome = getenv("XDG_DATA_HOME");
      const char* Home = getenv("HOME");

      if (XdgDataHome && XdgDataHome[0] != '\0') {
        XdgIconsPath = String::joinWith("", XdgDataHome, "/icons");
      } else if (Home && Home[0] != '\0') {
        XdgIconsPath = String::joinWith("", Home, "/.local/share/icons");
      }

      // Install Icon if not Installed
      if (!XdgIconsPath.empty() && File::isDirectory(XdgIconsPath)) {
        const String XdgIcon = String::joinWith("", XdgIconsPath, "/openstarbound.png");
        if (!File::isFile(XdgIcon)) {
          File::copy(".icon/openstarbound.png", XdgIcon);
          Logger::info("Application: Installed Icon to XDG Icons Directory");
        }
      }
    }

    SDL_SetHint(SDL_HINT_AUDIO_DEVICE_APP_ICON_NAME, "openstarbound");
#endif

    Logger::info("Application: Creating SDL OpenGL context");
    static const std::pair<int,int> versions[] = {{4,6},{4,5},{4,4},{4,3},{4,2},{4,1},{4,0},{3,3},{3,2},{3,1}};
    for (auto& [majorVersion, minorVersion] : versions) {
      SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
      SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
      SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, majorVersion);
      SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, minorVersion);
      m_sdlGlContext = SDL_GL_CreateContext(m_sdlWindow);
      if (m_sdlGlContext) break;
    }
    if (!m_sdlGlContext)
      throw ApplicationException::format("Application: Could not create OpenGL context: {}", SDL_GetError());

    SDL_ShowWindow(m_sdlWindow);
    SDL_RaiseWindow(m_sdlWindow);

    int width;
    int height;
    SDL_GetWindowSizeInPixels(m_sdlWindow, &width, &height);
    m_windowSize = Vec2U(width, height);

    SDL_GL_SwapWindow(m_sdlWindow);
    setVSyncEnabled(m_windowVSync, m_preferAdaptiveVSync);

    m_textWindowFocused = (SDL_GetWindowFlags(m_sdlWindow) & SDL_WINDOW_INPUT_FOCUS) != 0;
    if (SDL_TextInputActive(m_sdlWindow) && !SDL_StopTextInput(m_sdlWindow))
      Logger::warn("Application: could not stop initial SDL text input: {}", SDL_GetError());

    Logger::info("Application: Opening audio device");
    m_audioOutputData.clear();
    SDL_AudioSpec desired = {SDL_AUDIO_S16, 2, 44100};
    m_sdlAudioOutputStream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &desired,
    [](void* userdata, SDL_AudioStream* stream, int len, int) {
      if (len > 0) {
        auto sdlPlatform = ((SdlPlatform*)(userdata));
        sdlPlatform->m_audioOutputData.resize(len);
        sdlPlatform->getAudioData(sdlPlatform->m_audioOutputData.data(), len);
        SDL_PutAudioStreamData(stream, sdlPlatform->m_audioOutputData.data(), len);
      }
    }, this);
    if (!m_sdlAudioOutputStream) {
      Logger::error("Application: Could not open audio device, no sound available!");
    } else {
      Logger::info("Application: Opened default audio device with 44.1khz / 16 bit stereo audio");
      SDL_ResumeAudioDevice(SDL_GetAudioStreamDevice(m_sdlAudioOutputStream));
    }

    m_renderer = make_shared<OpenGlRenderer>();
    m_renderer->setScreenSize(m_windowSize);

    m_cursorCache.setTimeToLive(30000);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigNavCaptureKeyboard = false;

    ImGui::StyleColorsDark();
    ImGuiStyle& style = ImGui::GetStyle();
    float main_scale = SDL_GetDisplayContentScale(SDL_GetPrimaryDisplay());
    style.ScaleAllSizes(main_scale);

    ImGui_ImplSDL3_InitForOpenGL(m_sdlWindow, m_sdlGlContext);
    ImGui_ImplOpenGL3_Init(nullptr);

    // The game and ImGui share one SDL text input session.
    auto& platformIo = ImGui::GetPlatformIO();
    platformIo.Platform_ImeUserData = this;
    platformIo.Platform_SetImeDataFn = [](ImGuiContext*, ImGuiViewport*, ImGuiPlatformImeData* data) {
      auto platform = static_cast<SdlPlatform*>(ImGui::GetPlatformIO().Platform_ImeUserData);
      platform->m_imguiImeData = *data;
    };
  }

  ~SdlPlatform() {
    closeAudioOutputDevice();
    closeAudioInputDevice();

    m_renderer.reset();

    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();

    Logger::info("Application: Destroying SDL Window");
    SDL_GL_DestroyContext(m_sdlGlContext);
    SDL_DestroyWindow(m_sdlWindow);

    SDL_Quit();
  }

  typedef std::function<void(uint8_t*, int)> AudioCallback;
  bool openAudioInputDevice(SDL_AudioDeviceID deviceId, int freq, int channels, AudioCallback callback) {
    closeAudioInputDevice();
    m_audioInputCallback = std::move(callback);
    SDL_AudioSpec desired = {SDL_AUDIO_S16, channels, freq};
    m_sdlAudioInputStream = SDL_OpenAudioDeviceStream(deviceId, &desired,
    [](void* userdata, SDL_AudioStream* stream, int len, int) {
      if (len > 0) {
        auto sdlPlatform = ((SdlPlatform*)(userdata));
        sdlPlatform->m_audioInputData.resize(len);
        SDL_GetAudioStreamData(stream, sdlPlatform->m_audioInputData.data(), len);
        sdlPlatform->m_audioInputCallback(sdlPlatform->m_audioInputData.data(), len);
      }
    }, this);

    if (m_sdlAudioInputStream) {
        Logger::info("Opened audio input device '{}'", SDL_GetAudioDeviceName(SDL_GetAudioStreamDevice(m_sdlAudioInputStream)));
      SDL_ResumeAudioDevice(SDL_GetAudioStreamDevice(m_sdlAudioInputStream));
    }
    else
      Logger::info("Failed to open audio input device: {}", SDL_GetError());

    return m_sdlAudioInputStream != 0;
  }

  bool closeAudioInputDevice() {
    if (m_sdlAudioInputStream) {
      Logger::info("Closing audio input device");
      SDL_CloseAudioDevice(SDL_GetAudioStreamDevice(m_sdlAudioInputStream));
      m_sdlAudioInputStream = 0;
      return true;
    }
    return false;
  }

  void cleanup() {
    m_cursorCache.ptr(m_currentCursor);
    m_cursorCache.cleanup();
  }

  void run() {
    try {
      Logger::info("Application: initialization...");
      m_application->applicationInit(make_shared<Controller>(this));

      Logger::info("Application: renderer initialization...");
      m_application->renderInit(m_renderer);

      Logger::info("Application: main update loop...");

      m_updateTicker.reset();
      m_renderTicker.reset();

      bool const trace = PerformanceTelemetry::enabled();
      PerformanceGpuTimer gpuTimer(trace);
      FrameSubmissionQueue submissions;
      std::uint64_t frameId = 0;
      std::uint64_t tickId = 0;
      PerformanceTelemetry::Frame frame;
      auto drawFrame = [&](bool finishImGuiFrame) {
        if (trace) {
          frame.id = frameId++;
          frame.tickId = tickId;
          frame.render = PerformanceTelemetry::now();
          if (frame.updateCount == 0)
            frame.update = frame.render;
          PerformanceTelemetry::renderCounters() = {};
          gpuTimer.begin(frame.id);
        }

        m_renderer->startFrame();
        m_application->render();
        m_renderer->finishFrame();

        if (finishImGuiFrame) {
          drawImGuiComposition();
          ImGui::Render();
        }
        updateSDLTextInput();
        if (auto drawData = ImGui::GetDrawData()) {
          if (trace)
            frame.imguiDrawLists = drawData->CmdListsCount;
          ImGui_ImplOpenGL3_RenderDrawData(drawData);
        }

        if (trace) {
          gpuTimer.end(frame.id);
          frame.swapIntervalKnown = SDL_GL_GetSwapInterval(&frame.swapInterval);
          frame.targetUpdateHz = m_updateTicker.targetTickRate();
          frame.submit = PerformanceTelemetry::now();
        }
        if (!finishImGuiFrame)
          submissions.submitted();
        if (trace)
          frame.swapBegin = PerformanceTelemetry::now();
        SDL_GL_SwapWindow(m_sdlWindow);
        if (trace) {
          frame.swapReturn = PerformanceTelemetry::now();
          frame.renderCounters = PerformanceTelemetry::renderCounters();
          frame.visualEvents = PerformanceTelemetry::visualEventCounters();
          PerformanceTelemetry::recordFrame(frame);
          PerformanceTelemetry::visualEventCounters() = {};
          frame = {};
        }
        m_renderRate = m_renderTicker.tick();
      };

      auto update = [&] {
        PerformanceTelemetry::Scope updateTiming("cpu.application.update");
        if (trace) {
          if (frame.updateCount == 0)
            frame.update = PerformanceTelemetry::now();
          ++frame.updateCount;
          ++tickId;
        }
        m_application->update();
        m_updateRate = m_updateTicker.tick();
      };

      auto updatePlatformServices = [&] {
        if (m_platformServices) {
          m_platformServices->update();
          if (m_cursorVisible || m_platformServices->overlayActive())
            SDL_ShowCursor();
          else
            SDL_HideCursor();
        }
      };

      std::optional<FixedFrameClock> clock;
      if (m_renderFpsLimit)
        clock.emplace(SDL_GetTicksNS(), m_updateTicker.targetTickRate(), m_renderFpsLimit);
      List<QueuedInput> pendingInput;
      Uint64 resumedAt = 0;
#ifdef STAR_SYSTEM_WINDOWS
      PowerNotifications powerNotifications(clock.has_value());
      WindowsVSyncPhase vsyncPhase(clock && m_renderPacing.alignFixedVSyncPhase);
#endif

      while (true) {
        if (trace && frame.begin == 0)
          frame.begin = PerformanceTelemetry::now();
        cleanup();

#ifdef STAR_SYSTEM_WINDOWS
        if (clock) {
          auto [suspended, interval] = powerNotifications.poll();
          if (interval) {
            auto [start, end] = *interval;
            auto elapsed = end - start;
            resumedAt = static_cast<Uint64>(end);
            clock->excludeSuspendedTime(start, end);
            vsyncPhase.reset();
            pendingInput.clear();
            m_gameKeys.clear();
            m_gameMouseButtons.reset();
            m_imguiKeys.clear();
            cancelSDLComposition(/* discardQueuedText = */ false);
            m_textSessionStart = resumedAt;
            m_application->processInput(TextEditingEvent{});
            auto& io = ImGui::GetIO();
            io.ClearEventsQueue();
            io.ClearInputKeys();
            io.ClearInputMouse();
            io.AddFocusEvent((SDL_GetWindowFlags(m_sdlWindow) & SDL_WINDOW_INPUT_FOCUS) != 0);
            m_application->systemResumed();
            Logger::info("Application: resumed after {} ms; restarting local render timing", elapsed / 1'000'000);
            if (trace) {
              auto stamp = PerformanceTelemetry::now();
              PerformanceTelemetry::recordSpan("event.system.suspend", stamp - elapsed, stamp);
            }
          }
          if (suspended) {
            // Windows can leave the main thread runnable before sending the resume callback.
            SDL_Delay(10);
            continue;
          }
        }
#endif
        auto events = processEvents(resumedAt);
        if (clock)
          pendingInput.appendAll(std::move(events));
        else
          for (auto const& event : events)
            dispatchInput(event);

        if (clock) {
          auto flags = SDL_GetWindowFlags(m_sdlWindow);
          bool visible = !(flags & (SDL_WINDOW_HIDDEN | SDL_WINDOW_MINIMIZED));
          bool focused = (flags & SDL_WINDOW_INPUT_FOCUS) && !(flags & SDL_WINDOW_MINIMIZED);
          auto renderLimit = focused ? m_renderFpsLimit : m_unfocusedFpsLimit;
          auto now = static_cast<FixedFrameClock::Time>(SDL_GetTicksNS());
          auto wasTickPhaseAligned = clock->renderPhaseAligned();
          clock->setRenderRate(now, renderLimit, m_renderPacing.alignTickPhase && visible && m_swapIntervalOff);
          if (trace && wasTickPhaseAligned != clock->renderPhaseAligned()) {
            auto stamp = PerformanceTelemetry::now();
            PerformanceTelemetry::recordSpan(clock->renderPhaseAligned()
                ? "event.render.tick_phase_enabled" : "event.render.tick_phase_disabled", stamp, stamp);
          }
          auto phaseAllowsPresentation = [&] {
#ifdef STAR_SYSTEM_WINDOWS
            if (auto target = vsyncPhase.target(m_sdlWindow, renderLimit, focused, now)) {
              auto skipped = clock->deferFrame(now, target);
              if (trace) {
                frame.skippedRenderSlots += skipped;
                auto stamp = PerformanceTelemetry::now();
                PerformanceTelemetry::recordSpan("event.render.phase_deferral_requested", stamp, stamp + (target - now));
              }
              return false;
            }
#endif
            return true;
          };
          bool submissionReadyBeforeLastTick = false;
          for (unsigned i = 0; i <= m_maxFrameSkip && clock->tickDue(now); ++i) {
            for (auto const& event : pendingInput)
              dispatchInput(event);
            pendingInput.clear();
            updatePlatformServices();

            ImGui_ImplOpenGL3_NewFrame();
            ImGui_ImplSDL3_NewFrame();
            ImGui::NewFrame();
            update();
            drawImGuiComposition();
            ImGui::Render();
            updateSDLTextInput();

            clock->finishTick();
            now = SDL_GetTicksNS();
            int swapInterval = 0;
            if (m_renderPacing.presentDuringCatchup && visible && i < m_maxFrameSkip && clock->frameDue(now)
                && clock->exactlyOneTickDue(now) && SDL_GL_GetSwapInterval(&swapInterval)
                && swapInterval >= -1 && swapInterval <= 1
                && submissions.ready(/*allowSynchronousFallback=*/false) && phaseAllowsPresentation()) {
              // The due tick keeps its deadline and executes on the next pass.
              submissionReadyBeforeLastTick = true;
              break;
            }
          }
          if (clock->frameDue(now) && (submissionReadyBeforeLastTick || phaseAllowsPresentation())) {
            m_application->setRenderInterpolation(clock->interpolation(now));
            auto skippedSlots = clock->beginFrame(now);
            if (trace) {
              frame.skippedRenderSlots += skippedSlots;
              frame.overdueTickNs = max(frame.overdueTickNs, clock->overdueTickNs(now));
              frame.targetRenderFps = renderLimit;
            }
            if (submissionReadyBeforeLastTick || submissions.ready()) {
              if (trace && submissionReadyBeforeLastTick) {
                auto stamp = PerformanceTelemetry::now();
                PerformanceTelemetry::recordSpan("event.render.yielded_last_catchup_tick", stamp, stamp);
              }
              drawFrame(false);
            } else if (trace) {
              ++frame.gpuQueueSkips;
            }
          }
        } else {
          updatePlatformServices();
          ImGui_ImplOpenGL3_NewFrame();
          ImGui_ImplSDL3_NewFrame();

          int updatesBehind = max<int>(round(m_updateTicker.ticksBehind()), 1);
          updatesBehind = min<int>(updatesBehind, m_maxFrameSkip + 1);
          for (int i = 0; i < updatesBehind; ++i) {
            if (i != 0)
              ImGui::EndFrame();
            ImGui::NewFrame();
            update();
          }
          drawFrame(true);
        }

        if (m_quitRequested)
          Logger::info("Application: quit requested");
        bool interrupted = m_signalHandler.interruptCaught();
        if (interrupted)
          Logger::info("Application: Interrupt caught");
        if (m_quitRequested || interrupted) {
          closeAudioOutputDevice();
          Logger::info("Application: quitting...");
          break;
        }

        if (clock) {
          auto remaining = clock->nextDeadline() - static_cast<FixedFrameClock::Time>(SDL_GetTicksNS());
          if (remaining >= static_cast<FixedFrameClock::Time>(SDL_NS_PER_MS)) {
            SDL_WaitEventTimeout(nullptr, static_cast<int>(remaining / SDL_NS_PER_MS));
          } else if (remaining > 0) {
            SDL_DelayNS(remaining);
          }
        } else {
          int64_t spareMilliseconds = round(m_updateTicker.spareTime() * 1000);
          if (spareMilliseconds > 0)
            Thread::sleepPrecise(spareMilliseconds);
        }
      }
    } catch (std::exception const& e) {
      closeAudioOutputDevice();
      Logger::error("Application: exception thrown!");
      fatalException(e, true);
    }

    try {
      Logger::info("Application: shutdown...");
      m_application->shutdown();
    } catch (std::exception const& e) {
      Logger::error("Application: threw exception during shutdown: {}", outputException(e, true));
    }
    if (!PerformanceTelemetry::finish())
      Logger::warn("Performance telemetry could not write its output");

    m_SdlControllers.clear();

    SDL_SetCursor(NULL);
    m_cursorCache.clear();

    m_application.reset();
  }

private:
  void closeAudioOutputDevice() {
    if (auto* stream = std::exchange(m_sdlAudioOutputStream, nullptr)) {
      SDL_DestroyAudioStream(stream);
      Logger::info("Application: Closed audio output stream");
    }
  }

  void requestQuit() {
    m_quitRequested = true;
    closeAudioOutputDevice();
  }

  struct Controller : public ApplicationController {
    Controller(SdlPlatform* parent)
      : parent(parent) {}

    bool hasClipboard() override {
      return SDL_HasClipboardText();
    }

    Maybe<String> getClipboard() override {
      Maybe<String> string;
      if (SDL_HasClipboardText()) {
        if (auto text = SDL_GetClipboardText()) {
          if (*text != '\0')
            string.emplace(text);
          SDL_free(text);
        }
      }
      return string;
    }

    bool setClipboard(String text) override {
      return SDL_SetClipboardText(text.utf8Ptr());
    }

    bool setClipboardData(StringMap<ByteArray> data) override {
      return parent->setClipboardData(std::move(data));
    }

    bool setClipboardImage(Image const& image, ByteArray* png, String const* path) override {
      return parent->setClipboardImage(image, png, path);
    }

    bool setClipboardFile(String const& path) override {
      return parent->setClipboardFile(path);
    }

    bool isFocused() const override {
      return (SDL_GetWindowFlags(parent->m_sdlWindow) & SDL_WINDOW_INPUT_FOCUS) != 0;
    }

    void setTargetUpdateRate(float targetUpdateRate) override {
      parent->m_updateTicker.setTargetTickRate(targetUpdateRate);
    }

    bool setRenderFpsLimit(unsigned focusedFps, unsigned unfocusedFps, RenderPacingOptions options) override {
      if (focusedFps && !(GLEW_VERSION_3_2 || GLEW_ARB_sync)) {
        Logger::warn("Application: independent rendering requires OpenGL sync objects; using the legacy loop");
        return false;
      }
      parent->m_renderFpsLimit = focusedFps;
      parent->m_unfocusedFpsLimit = unfocusedFps;
      parent->m_renderPacing = options;
      return true;
    }

    void setUpdateTrackWindow(float updateTrackWindow) override {
      parent->m_updateTicker.setWindow(updateTrackWindow);
    }

    void setApplicationTitle(String title) override {
      parent->m_windowTitle = std::move(title);
      if (parent->m_sdlWindow)
        SDL_SetWindowTitle(parent->m_sdlWindow, parent->m_windowTitle.utf8Ptr());
    }

    void setFullscreenWindow(Vec2U fullScreenResolution) override {
      if (parent->m_windowMode == WindowMode::Fullscreen && parent->m_windowSize == fullScreenResolution)
        return;

      auto window = parent->m_sdlWindow;
      auto currentDisplay = SDL_GetDisplayForWindow(window);
      SDL_DisplayMode closestDisplayMode;
      if (!SDL_GetClosestFullscreenDisplayMode(currentDisplay, (int)fullScreenResolution[0], (int)fullScreenResolution[1], 0.f, true, &closestDisplayMode)) {
        Logger::warn("Application: no fullscreen mode for {}x{}: {}", fullScreenResolution[0], fullScreenResolution[1], SDL_GetError());
        parent->notifyWindowModeChanged();
        return;
      }
      if (!SDL_SetWindowFullscreenMode(window, &closestDisplayMode)) {
        Logger::warn("Application: could not select fullscreen mode {}x{}: {}", closestDisplayMode.w, closestDisplayMode.h, SDL_GetError());
        parent->notifyWindowModeChanged();
        return;
      }

      if (parent->m_windowMode == WindowMode::Fullscreen)
        SDL_SetWindowFullscreen(window, false);
      else if (parent->m_windowMode == WindowMode::Borderless)
        SDL_SetWindowBordered(window, true);
      else if (parent->m_windowMode == WindowMode::Maximized)
        SDL_RestoreWindow(window);

      if (!SDL_SetWindowFullscreen(window, true)) {
        Logger::warn("Application: could not enter fullscreen at {}x{}: {}", closestDisplayMode.w, closestDisplayMode.h, SDL_GetError());
        parent->notifyWindowModeChanged();
        return;
      }
      parent->m_windowMode = WindowMode::Fullscreen;

      if (auto displayMode = SDL_GetWindowFullscreenMode(window)) {
        parent->m_windowSize = {(unsigned)displayMode->w, (unsigned)displayMode->h};

        // call these manually since no SDL_WindowEvent is triggered when changing between fullscreen resolutions for some reason
        parent->m_renderer->setScreenSize(parent->m_windowSize);
        parent->m_application->windowChanged(parent->m_windowMode, parent->m_windowSize);
      } else {
        Logger::error("Couldn't get window display mode!");
      }
    }

    void setNormalWindow(Vec2U windowSize) override {
      auto window = parent->m_sdlWindow;
      if (parent->m_windowMode != WindowMode::Normal || parent->m_windowSize != windowSize) {
        if (parent->m_windowMode == WindowMode::Fullscreen)
          SDL_SetWindowFullscreen(window, 0);
        else if (parent->m_windowMode == WindowMode::Borderless)
          SDL_SetWindowBordered(window, true);
        else if (parent->m_windowMode == WindowMode::Maximized)
          SDL_RestoreWindow(window);

        SDL_SetWindowBordered(window, true);
        SDL_SetWindowSize(window, windowSize[0], windowSize[1]);
        SDL_SetWindowPosition(window, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);

        parent->m_windowMode = WindowMode::Normal;
        parent->m_windowSize = windowSize;
      }
    }

    void setMaximizedWindow() override {
      if (parent->m_windowMode != WindowMode::Maximized) {
        if (parent->m_windowMode == WindowMode::Fullscreen)
          SDL_SetWindowFullscreen(parent->m_sdlWindow, 0);
        else if (parent->m_windowMode == WindowMode::Borderless)
          SDL_SetWindowBordered(parent->m_sdlWindow, true);

        SDL_RestoreWindow(parent->m_sdlWindow);
        SDL_MaximizeWindow(parent->m_sdlWindow);
        parent->m_windowMode = WindowMode::Maximized;
      }
    }

    void setBorderlessWindow() override {
      if (parent->m_windowMode != WindowMode::Borderless) {
        if (parent->m_windowMode == WindowMode::Fullscreen)
          SDL_SetWindowFullscreen(parent->m_sdlWindow, 0);
        else if (parent->m_windowMode == WindowMode::Maximized)
          SDL_RestoreWindow(parent->m_sdlWindow);

        SDL_SetWindowBordered(parent->m_sdlWindow, false);
        parent->m_windowMode = WindowMode::Borderless;

        if (auto displayMode = SDL_GetDesktopDisplayMode(SDL_GetDisplayForWindow(parent->m_sdlWindow))) {
          parent->m_windowSize = {(unsigned)displayMode->w, (unsigned)displayMode->h};
          #ifdef STAR_SYSTEM_WINDOWS
          if (m_borderlessWorkaround) { // breaks brightness on some setups god what the fuck fuck microsoft fuck nvidia
            auto handle = (HWND)SDL_GetPointerProperty(SDL_GetWindowProperties(parent->m_sdlWindow), SDL_PROP_WINDOW_WIN32_HWND_POINTER, NULL);
            SetWindowLongPtr(handle, GWL_STYLE, WS_OVERLAPPED);
            SetWindowLongPtr(handle, GWL_EXSTYLE, WS_EX_APPWINDOW);
            SetWindowPos(handle, HWND_TOP, 0, 0, displayMode->w, displayMode->h, SWP_FRAMECHANGED | SWP_NOOWNERZORDER | SWP_SHOWWINDOW);
          } // fuck everything dude it's all so fucked. everything is so fucked
          #endif
          SDL_SetWindowPosition(parent->m_sdlWindow, 0, 0);
          SDL_SetWindowSize(parent->m_sdlWindow, parent->m_windowSize[0], parent->m_windowSize[1]);
          parent->m_renderer->setScreenSize(parent->m_windowSize);
          parent->m_application->windowChanged(parent->m_windowMode, parent->m_windowSize);
        } else {
          Logger::error("Couldn't get desktop display mode!");
        }
      }
    }

    #ifdef STAR_SYSTEM_WINDOWS
    bool m_borderlessWorkaround = false;
    void setBorderlessWorkaround(bool enabled) override {
      m_borderlessWorkaround = enabled;
    }
    #endif

    void setVSyncEnabled(bool vSync, bool preferAdaptive) override {
      if (parent->m_windowVSync != vSync || parent->m_preferAdaptiveVSync != preferAdaptive) {
        parent->setVSyncEnabled(vSync, preferAdaptive);
        parent->m_windowVSync = vSync;
        parent->m_preferAdaptiveVSync = preferAdaptive;
      }
    }

    void setMaxFrameSkip(unsigned maxFrameSkip) override {
      parent->m_maxFrameSkip = maxFrameSkip;
    }

    void setCursorVisible(bool cursorVisible) override {
      parent->m_cursorVisible = cursorVisible;
    }

    void setCursorPosition(Vec2I cursorPosition) override {
      auto point = Vec2F(cursorPosition).piecewiseMultiply(parent->windowCoordinatesPerPixel());
      SDL_WarpMouseInWindow(parent->m_sdlWindow, point.x(), point.y());
    }

    void setCursorHardware(bool hardware) override {
      parent->m_cursorHardware = hardware;
    }

    bool setCursorImage(const String& id, const ImageConstPtr& image, unsigned scale, const Vec2I& offset) override {
      return parent->setCursorImage(id, image, scale, offset);
    }

    void setAcceptingTextInput(bool acceptingTextInput) override {
      parent->m_acceptingTextInput = acceptingTextInput;
    }

    void setTextInputTarget(uint64_t target) override {
      parent->m_gameTextTarget = target;
    }

    void cancelTextComposition() override {
      if (parent->m_textInputOwner == TextInputOwner::Game)
        parent->cancelSDLComposition();
    }

    void setTextArea(Maybe<pair<RectI, int>> area) override {
      parent->m_textInputArea = std::move(area);
    }

    AudioFormat enableAudio() override {
      parent->m_audioEnabled = true;
      if (parent->m_sdlAudioOutputStream)
        SDL_ResumeAudioStreamDevice(parent->m_sdlAudioOutputStream);
      return AudioFormat{44100, 2};
    }

    void disableAudio() override {
      parent->m_audioEnabled = false;
      if (parent->m_sdlAudioOutputStream)
        SDL_PauseAudioStreamDevice(parent->m_sdlAudioOutputStream);
    }

    bool openAudioInputDevice(uint32_t deviceId, int freq, int channels, AudioCallback callback) override {
      return parent->openAudioInputDevice(deviceId, freq, channels, callback);
    };

    bool closeAudioInputDevice() override {
      return parent->closeAudioInputDevice();
    };

    float updateRate() const override {
      return parent->m_updateRate;
    }

    float renderFps() const override {
      return parent->m_renderRate;
    }

  float getDisplayScale() const override {
    return parent->m_displayScale;
  }

    StatisticsServicePtr statisticsService() const override {
      if (parent->m_platformServices)
        return parent->m_platformServices->statisticsService();
      return {};
    }

    P2PNetworkingServicePtr p2pNetworkingService() const override {
      if (parent->m_platformServices)
        return parent->m_platformServices->p2pNetworkingService();
      return {};
    }

    UserGeneratedContentServicePtr userGeneratedContentService() const override {
      if (parent->m_platformServices)
        return parent->m_platformServices->userGeneratedContentService();
      return {};
    }

    DesktopServicePtr desktopService() const override {
      if (parent->m_platformServices)
        return parent->m_platformServices->desktopService();
      return {};
    }

    void quit() override {
      parent->requestQuit();
    }

    SdlPlatform* parent;
  };

  enum class TextInputOwner { None, Game, ImGui };

  using PhysicalKey = std::pair<SDL_Scancode, SDL_Keycode>;

  struct QueuedInput {
    InputEvent event;
    uint64_t textSession = 0;
  };

  void dispatchInput(QueuedInput const& input) {
    if (input.textSession && (input.textSession != m_textSession || m_gameTextTarget != m_appliedGameTextTarget
        || !m_acceptingTextInput))
      return;
    m_application->processInput(input.event);
  }

  void cancelSDLComposition(bool discardQueuedText = true) {
    if (SDL_TextInputActive(m_sdlWindow) && !SDL_ClearComposition(m_sdlWindow))
      Logger::warn("Application: could not clear SDL composition: {}", SDL_GetError());
    m_compositionGuard.reset();
    m_imguiComposition.clear();
    m_imguiCompositionCaret.reset();
    ++m_textSession;
    m_textSessionStart = SDL_GetTicksNS();
    // There is one SDL window. Discard text already queued for the previous field.
    if (discardQueuedText)
      SDL_FlushEvents(SDL_EVENT_TEXT_EDITING, SDL_EVENT_TEXT_INPUT);
  }

  Maybe<pair<RectI, int>> gameTextInputArea() const {
    if (!m_textInputArea)
      return {};
    auto const& [rect, cursor] = *m_textInputArea;
    auto ratio = windowCoordinatesPerPixel();
    auto sx = ratio.x();
    auto sy = ratio.y();
    return make_pair(RectI::withSize(
        {int(round(rect.xMin() * sx)), int(round((int(m_windowSize.y()) - rect.yMax()) * sy))},
        {max(1, int(round(rect.width() * sx))), max(1, int(round(rect.height() * sy)))}),
        int(round(cursor * sx)));
  }

  Vec2F windowCoordinatesPerPixel() const {
    int width, height, pixelWidth, pixelHeight;
    if (SDL_GetWindowSize(m_sdlWindow, &width, &height) && width > 0 && height > 0
        && SDL_GetWindowSizeInPixels(m_sdlWindow, &pixelWidth, &pixelHeight) && pixelWidth > 0 && pixelHeight > 0)
      return {float(width) / pixelWidth, float(height) / pixelHeight};
    return {1, 1};
  }

  void updateSDLTextInput() {
    auto owner = TextInputOwner::None;
    if (m_textWindowFocused) {
      if (m_imguiImeData.WantVisible || m_imguiImeData.WantTextInput)
        owner = TextInputOwner::ImGui;
      else if (m_acceptingTextInput)
        owner = TextInputOwner::Game;
    }
    auto imguiTarget = owner == TextInputOwner::ImGui ? ImGui::GetActiveID() : 0;
    bool const changed = owner != m_textInputOwner || imguiTarget != m_imguiTextTarget
        || (owner == TextInputOwner::Game && m_gameTextTarget != m_appliedGameTextTarget);
    if (changed) {
      if (m_textInputOwner == TextInputOwner::Game)
        m_application->processInput(TextEditingEvent{});
      cancelSDLComposition();
      m_textInputOwner = TextInputOwner::None;
      m_imguiTextTarget = imguiTarget;
      m_appliedGameTextTarget = m_gameTextTarget;
      m_appliedTextInputArea.reset();
    }

    bool const active = SDL_TextInputActive(m_sdlWindow);
    if (owner == TextInputOwner::None) {
      if (active && !SDL_StopTextInput(m_sdlWindow))
        Logger::warn("Application: could not stop SDL text input: {}", SDL_GetError());
      return;
    }

    if (!active && !SDL_StartTextInput(m_sdlWindow)) {
      Logger::warn("Application: could not start SDL text input: {}", SDL_GetError());
      return;
    }
    m_textInputOwner = owner;

    Maybe<pair<RectI, int>> area;
    if (owner == TextInputOwner::ImGui && m_imguiImeData.WantVisible) {
      auto const& pos = m_imguiCompositionCaret ? *m_imguiCompositionCaret : m_imguiImeData.InputPos;
      area = make_pair(RectI::withSize({int(pos.x), int(pos.y)}, {1, max(1, int(m_imguiImeData.InputLineHeight))}), 0);
    } else if (owner == TextInputOwner::Game) {
      area = gameTextInputArea();
    }

    if (!active || changed || area != m_appliedTextInputArea) {
      bool applied;
      if (area) {
        auto const& [rect, cursor] = *area;
        SDL_Rect sdlRect{rect.xMin(), rect.yMin(), rect.width(), rect.height()};
        applied = SDL_SetTextInputArea(m_sdlWindow, &sdlRect, cursor);
      } else {
        applied = SDL_SetTextInputArea(m_sdlWindow, nullptr, 0);
      }
      if (applied)
        m_appliedTextInputArea = std::move(area);
    }
  }

  void drawImGuiComposition() {
    m_imguiCompositionCaret.reset();
    if (m_textInputOwner != TextInputOwner::ImGui || m_imguiComposition.text.empty())
      return;
    auto& g = *ImGui::GetCurrentContext();
    auto const& ime = g.PlatformImeData;
    auto state = ImGui::GetInputTextState(g.ActiveId);
    if (!ime.WantVisible || g.ActiveId != m_imguiTextTarget || !state || (state->Flags & ImGuiInputTextFlags_Password))
      return;

    float height = ime.InputLineHeight;
    auto viewport = ImGui::GetMainViewport();
    auto draw = ImGui::GetForegroundDrawList(viewport);
    auto font = ImGui::GetIO().FontDefault ? ImGui::GetIO().FontDefault : ImGui::GetIO().Fonts->Fonts[0];
    auto widthOf = [&](StringView part) {
      auto data = part.utf8();
      return font->CalcTextSizeA(height, FLT_MAX, 0, data.data(), data.data() + data.size()).x;
    };
    auto const& text = m_imguiComposition.text;
    float width = widthOf(text);
    auto position = ime.InputPos;
    position.x = max(viewport->Pos.x, min(position.x, viewport->Pos.x + viewport->Size.x - width));
    auto bottom = position.y + height;
    draw->AddRectFilled(position, {position.x + width, bottom}, IM_COL32(27, 29, 34, 255));
    if (m_imguiComposition.selectionStart != m_imguiComposition.selectionEnd) {
      float start = widthOf(StringView(text).substr(0, m_imguiComposition.selectionStart));
      float end = widthOf(StringView(text).substr(0, m_imguiComposition.selectionEnd));
      draw->AddRectFilled({position.x + start, position.y}, {position.x + end, bottom}, IM_COL32(57, 91, 139, 255));
    }
    draw->AddText(font, height, position, IM_COL32_WHITE, text.utf8Ptr());
    draw->AddLine({position.x, bottom}, {position.x + width, bottom}, IM_COL32_WHITE);
    float caret = position.x + widthOf(StringView(text).substr(0, m_imguiComposition.caret));
    draw->AddLine({caret, position.y}, {caret, bottom}, IM_COL32_WHITE);
    m_imguiCompositionCaret = ImVec2(caret, position.y);
  }

  void notifyWindowModeChanged() {
    m_windowMode = windowModeFromSdlFlags(SDL_GetWindowFlags(m_sdlWindow));
    m_application->windowChanged(m_windowMode, m_windowSize);
  }

  static bool isResumeSensitiveEvent(Uint32 type) {
    return (type >= SDL_EVENT_KEY_DOWN && type <= SDL_EVENT_TEXT_INPUT)
        || type == SDL_EVENT_TEXT_EDITING_CANDIDATES
        || (type >= SDL_EVENT_MOUSE_MOTION && type <= SDL_EVENT_MOUSE_WHEEL)
        || (type >= SDL_EVENT_GAMEPAD_AXIS_MOTION && type <= SDL_EVENT_GAMEPAD_BUTTON_UP)
        || type == SDL_EVENT_WINDOW_FOCUS_GAINED || type == SDL_EVENT_WINDOW_FOCUS_LOST;
  }

  List<QueuedInput> processEvents(Uint64 resumedAt) {
    List<QueuedInput> inputEvents;
    auto windowId = SDL_GetWindowID(m_sdlWindow);

    ImGuiIO& io = ImGui::GetIO();
    Maybe<Vec2F> pixelScale;
    auto mousePosition = [&](float x, float y) {
      if (!pixelScale) {
        auto ratio = windowCoordinatesPerPixel();
        pixelScale = Vec2F(1 / ratio.x(), 1 / ratio.y());
      }
      return Vec2F(x * pixelScale->x(), m_windowSize.y() - y * pixelScale->y());
    };
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
      // SDL event timestamps and the power callback both use SDL_GetTicksNS().
      if (event.common.timestamp < resumedAt && isResumeSensitiveEvent(event.type))
        continue;
      bool const imguiOwnsText = m_textInputOwner == TextInputOwner::ImGui;
      Maybe<InputEvent> starEvent;
      if (event.type == SDL_EVENT_TEXT_EDITING || event.type == SDL_EVENT_TEXT_INPUT) {
        auto textWindowId = event.type == SDL_EVENT_TEXT_EDITING ? event.edit.windowID : event.text.windowID;
        if (textWindowId != windowId || !m_textWindowFocused || m_textInputOwner == TextInputOwner::None
            || event.common.timestamp < m_textSessionStart)
          continue;
        if (event.type == SDL_EVENT_TEXT_EDITING) {
          String text = event.edit.text ? String(event.edit.text) : String();
          if (!validTextEntry(text, false))
            continue;
          m_compositionGuard.editing(!text.empty(), event.edit.timestamp);
          TextEditingEvent editing{std::move(text), event.edit.start, event.edit.length, event.edit.windowID, event.edit.timestamp};
          if (imguiOwnsText)
            m_imguiComposition.set(editing);
          else
            inputEvents.append({std::move(editing), m_textSession});
        } else {
          auto compositionCommit = m_compositionGuard.committed(event.text.timestamp);
          if (event.text.text && validTextEntry(event.text.text, false)) {
            if (imguiOwnsText)
              ImGui_ImplSDL3_ProcessEvent(&event);
            else
              inputEvents.append({TextInputEvent{String(event.text.text), compositionCommit}, m_textSession});
          } else if (!imguiOwnsText) {
            inputEvents.append({TextEditingEvent{}, m_textSession});
          }
          m_imguiComposition.clear();
        }
        continue;
      }

      if (event.type == SDL_EVENT_WINDOW_FOCUS_LOST && event.window.windowID == windowId) {
        m_textWindowFocused = false;
        // The already queued game text still belongs to the old field. This
        // ordered event clears its inline state after those edits are delivered.
        inputEvents.append({TextEditingEvent{}});
        for (auto& entry : m_gameKeys)
          inputEvents.append({KeyUpEvent{entry.second}});
        m_gameKeys.clear();
        m_imguiKeys.clear();
        m_compositionGuard.reset();
        m_imguiComposition.clear();
      } else if (event.type == SDL_EVENT_WINDOW_FOCUS_GAINED && event.window.windowID == windowId) {
        m_textWindowFocused = true;
        m_textSessionStart = event.window.timestamp;
      }

      if (event.type != SDL_EVENT_KEY_DOWN && event.type != SDL_EVENT_KEY_UP)
        ImGui_ImplSDL3_ProcessEvent(&event);
      if (event.type == SDL_EVENT_WINDOW_MAXIMIZED || event.type == SDL_EVENT_WINDOW_RESTORED) {
        notifyWindowModeChanged();
      } else if (event.type == SDL_EVENT_WINDOW_RESIZED || event.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) {
        int width, height;
        if (SDL_GetWindowSizeInPixels(m_sdlWindow, &width, &height)) {
          m_windowSize = Vec2U(width, height);
          m_renderer->setScreenSize(m_windowSize);
          m_application->windowChanged(m_windowMode, m_windowSize);
        }
        pixelScale.reset();
      }
#ifndef STAR_SYSTEM_MACOS
      else if (event.type == SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED) {
        m_displayScale = SDL_GetWindowDisplayScale(m_sdlWindow);
      }
#endif
      else if (event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_KEY_UP) {
        // Keep the game's key mapping from the press even if capture or the keyboard layout changes.
        PhysicalKey keyIdentity{event.key.scancode,
          event.key.scancode == SDL_SCANCODE_UNKNOWN ? event.key.key : SDLK_UNKNOWN};
        if (event.type == SDL_EVENT_KEY_UP) {
          if (m_imguiKeys.remove(keyIdentity))
            ImGui_ImplSDL3_ProcessEvent(&event);
          if (auto key = m_gameKeys.maybeTake(keyIdentity))
            starEvent.set(KeyUpEvent{*key});
        } else if (!event.key.repeat && m_textWindowFocused && !m_compositionGuard.consumes(event.key.timestamp)) {
          m_compositionGuard.independentKey();
          m_imguiKeys.add(keyIdentity);
          ImGui_ImplSDL3_ProcessEvent(&event);
          if (!io.WantCaptureKeyboard && !imguiOwnsText) {
            auto key = keyFromSdlKeyCode(event.key.key);
            if (!key)
              key = keyFromSdlScancode(event.key.scancode);
            if (key && m_gameKeys.emplace(keyIdentity, *key).second)
              starEvent.set(KeyDownEvent{*key, keyModsFromSdlKeyMods(event.key.mod)});
          }
        }
      } else if (event.type == SDL_EVENT_MOUSE_MOTION) {
        auto position = mousePosition(event.motion.x, event.motion.y);
        starEvent.set(MouseMoveEvent{
          {event.motion.xrel * pixelScale->x(), -event.motion.yrel * pixelScale->y()}, position});
      } else if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN && !io.WantCaptureMouse) {
        m_gameMouseButtons.set(event.button.button);
        starEvent.set(MouseButtonDownEvent{mouseButtonFromSdlMouseButton(event.button.button),
          mousePosition(event.button.x, event.button.y)});
      } else if (event.type == SDL_EVENT_MOUSE_BUTTON_UP && m_gameMouseButtons.test(event.button.button)) {
        // Keep the release paired with the game press even if ImGui now captures the mouse.
        m_gameMouseButtons.reset(event.button.button);
        starEvent.set(MouseButtonUpEvent{mouseButtonFromSdlMouseButton(event.button.button),
          mousePosition(event.button.x, event.button.y)});
      } else if (event.type == SDL_EVENT_MOUSE_WHEEL && !io.WantCaptureMouse) {
        starEvent.set(MouseWheelEvent{event.wheel.y < 0 ? MouseWheel::Down : MouseWheel::Up,
          mousePosition(event.wheel.mouse_x, event.wheel.mouse_y)});
      } else if (event.type == SDL_EVENT_GAMEPAD_AXIS_MOTION) {
        starEvent.set(ControllerAxisEvent{
          (ControllerId)event.gaxis.which,
          controllerAxisFromSdlControllerAxis(event.gaxis.axis),
          (float)event.gaxis.value / 32768.0f
        });
      } else if (event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
        starEvent.set(ControllerButtonDownEvent{ (ControllerId)event.gbutton.which, controllerButtonFromSdlControllerButton(event.gbutton.button) });
      } else if (event.type == SDL_EVENT_GAMEPAD_BUTTON_UP) {
        starEvent.set(ControllerButtonUpEvent{ (ControllerId)event.gbutton.which, controllerButtonFromSdlControllerButton(event.gbutton.button) });
      } else if (event.type == SDL_EVENT_GAMEPAD_ADDED) {
        auto insertion = m_SdlControllers.insert_or_assign(event.gdevice.which, SDLGameControllerUPtr(SDL_OpenGamepad(event.gdevice.which), SDL_CloseGamepad));
        if (SDL_Gamepad* controller = insertion.first->second.get())
          Logger::info("Controller device '{}' added", SDL_GetGamepadName(controller));
      } else if (event.type == SDL_EVENT_GAMEPAD_REMOVED) {
        auto find = m_SdlControllers.find(event.gdevice.which);
        if (find != m_SdlControllers.end()) {
          if (SDL_Gamepad* controller = find->second.get())
            Logger::info("Controller device '{}' removed", SDL_GetGamepadName(controller));
          m_SdlControllers.erase(event.gdevice.which);
        }
      } else if (event.type == SDL_EVENT_QUIT) {
        requestQuit();
        starEvent.reset();
      }

      if (starEvent)
        inputEvents.append({starEvent.take()});
    }

    return inputEvents;
  }

  void getAudioData(Uint8* stream, int len) {
    if (m_audioEnabled) {
      m_application->getAudioData((int16_t*)stream, len / 4);
    } else {
      for (int i = 0; i < len; ++i)
        stream[i] = 0;
    }
  }

  void setVSyncEnabled(bool vsyncEnabled, bool preferAdaptive) {
    int requested = vsyncEnabled ? (preferAdaptive ? -1 : 1) : 0;
    if (!SDL_GL_SetSwapInterval(requested)) {
      Logger::warn("Application: could not set swap interval {}: {}", requested, SDL_GetError());
      if (requested == -1 && !SDL_GL_SetSwapInterval(1))
        Logger::warn("Application: could not fall back to swap interval 1: {}", SDL_GetError());
    }
    int actual = 0;
    auto known = SDL_GL_GetSwapInterval(&actual);
    m_swapIntervalOff = known && actual == 0;
    if (known)
      Logger::info("Application: OpenGL swap interval {} (requested {})", actual, requested);
    else
      Logger::warn("Application: could not read the effective swap interval: {}", SDL_GetError());
  }

  inline static const size_t MaxCursorSize = 128;
  bool setCursorImage(const String& id, const ImageConstPtr& image, unsigned scale, const Vec2I& offset) {
    auto imageSize = image->size().piecewiseMultiply(Vec2U::filled(scale));
    if (!m_cursorHardware || !scale || imageSize.max() > MaxCursorSize || imageSize.product() > square(MaxCursorSize)) {
      if (auto defaultCursor = SDL_GetDefaultCursor()) {
        if (SDL_GetCursor() != defaultCursor)
          SDL_SetCursor(defaultCursor);
      }
      return m_cursorVisible = false;
    }

    auto& entry = m_cursorCache.get(m_currentCursor = { scale, offset, id }, [&](auto const&) {
      auto entry = std::make_shared<CursorEntry>();
      List<ImageOperation> operations;
      if (scale != 1)
        operations = {
          FlipImageOperation{ FlipImageOperation::Mode::FlipY }, // SDL wants an Australian cursor.
          BorderImageOperation{ 1, Vec4B(), Vec4B(), false, false }, // Nearest scaling fucks up and clips half off the edges, work around this with border+crop for now.
          ScaleImageOperation{ ScaleImageOperation::Mode::Nearest, Vec2F::filled(scale) },
          CropImageOperation{ RectI::withSize(Vec2I::filled(ceilf((float)scale / 2)), Vec2I(imageSize)) }
        };
      else
        operations = { FlipImageOperation{ FlipImageOperation::Mode::FlipY } };

      auto newImage = std::make_shared<Image>(processImageOperations(operations, *image));
      // Fix fully transparent pixels inverting the underlying display pixel on Windows (allowing this could be made configurable per cursor later!)
      newImage->forEachPixel([](unsigned /*x*/, unsigned /*y*/, Vec4B& pixel) { if (!pixel[3]) pixel[0] = pixel[1] = pixel[2] = 0; });
      entry->image = std::move(newImage);


      auto size = entry->image->size();
      SDL_PixelFormat pixelFormat;
      switch (entry->image->pixelFormat()) {
        case PixelFormat::RGB24: // I know this conversion looks wrong, but it's correct. I'm confused too.
          pixelFormat = SDL_PIXELFORMAT_XBGR8888;
          break;
        case PixelFormat::RGBA32:
          pixelFormat = SDL_PIXELFORMAT_ABGR8888;
          break;
        case PixelFormat::BGR24:
          pixelFormat = SDL_PIXELFORMAT_XRGB8888;
          break;
        case PixelFormat::BGRA32:
          pixelFormat = SDL_PIXELFORMAT_ARGB8888;
          break;
        default:
          pixelFormat = SDL_PIXELFORMAT_UNKNOWN;
      }

      entry->sdlSurface.reset(SDL_CreateSurfaceFrom(
        size[0], size[1],
        pixelFormat,
        (void*)entry->image->data(),
        entry->image->bytesPerPixel() * size[0])
      );
      entry->sdlCursor.reset(SDL_CreateColorCursor(entry->sdlSurface.get(), offset[0] * scale, offset[1] * scale));

      return entry;
    });

    SDL_SetCursor(entry->sdlCursor.get());
    return m_cursorVisible = true;
  }

  bool setClipboardData(StringMap<ByteArray> data) {
    auto heldData = new StringMap<ByteArray>(std::move(data));
    std::vector<const char*> types;
    for (auto& entry : *heldData)
      types.push_back(entry.first.utf8Ptr());
    auto request = [](void* userdata, const char* mime_type, size_t* size) -> const void* {
      if (auto entry = ((StringMap<ByteArray>*)userdata)->ptr(mime_type)) {
        *size = entry->size();
        return entry->ptr();
      }
      *size = 0;
      return NULL;
    };
    auto cleanup = [](void* userdata) { delete ((StringMap<ByteArray>*)userdata); };
    if (SDL_SetClipboardData(request, cleanup, heldData, types.data(), types.size()))
      return true;

    cleanup(heldData);
    return false;
  }

  bool setClipboardImage(Image const& image, ByteArray* png, String const* path) {
    #ifdef STAR_SYSTEM_WINDOWS // wow, SDL3's implementation is so bad!!
    return duringClipboard(m_sdlWindow, [&]() {
      if (path)
        copyFileToClipboard(*path);
      copyPngToClipboard(png->ptr(), png->size());
      auto converted = image.convert(PixelFormat::RGBA32);
      copyDibToClipboard(converted.data(), converted.width(), converted.height());
    });
    #else
    _unused(image);
    _unused(path);
    if (png) {
      StringMap<ByteArray> clipboardData = {{"image/png", std::move(*png)}};
      return setClipboardData(std::move(clipboardData));
    }
    return false;
    #endif
  }

  bool setClipboardFile(String const& path) {
    #ifdef STAR_SYSTEM_WINDOWS
    return duringClipboard(m_sdlWindow, [&]() {
      return copyFileToClipboard(path);
    });
    #else
    _unused(path);
    return false;
    #endif
  }

  SignalHandler m_signalHandler;

  TickRateApproacher m_updateTicker = TickRateApproacher(60.0f, 1.0f);
  float m_updateRate = 0.0f;
  TickRateMonitor m_renderTicker = TickRateMonitor(1.0f);
  float m_renderRate = 0.0f;
  unsigned m_renderFpsLimit = 0;
  unsigned m_unfocusedFpsLimit = 30;
  RenderPacingOptions m_renderPacing;
  bool m_swapIntervalOff = false;

  SDL_Window* m_sdlWindow = nullptr;
  SDL_GLContext m_sdlGlContext = nullptr;
  SDL_AudioStream* m_sdlAudioOutputStream = 0;
  SDL_AudioStream* m_sdlAudioInputStream = 0;
  AudioCallback m_audioInputCallback;
  std::vector<uint8_t> m_audioInputData;
  std::vector<uint8_t> m_audioOutputData;
  Maybe<pair<RectI, int>> m_textInputArea;
  Maybe<pair<RectI, int>> m_appliedTextInputArea;
  ImGuiPlatformImeData m_imguiImeData;
  TextComposition m_imguiComposition;
  Maybe<ImVec2> m_imguiCompositionCaret;
  CompositionKeyGuard m_compositionGuard;
  ImGuiID m_imguiTextTarget = 0;
  uint64_t m_gameTextTarget = 0;
  uint64_t m_appliedGameTextTarget = 0;
  uint64_t m_textSession = 1;
  uint64_t m_textSessionStart = 0;
  bool m_textWindowFocused = false;
  TextInputOwner m_textInputOwner = TextInputOwner::None;

  typedef std::unique_ptr<SDL_Gamepad, decltype(&SDL_CloseGamepad)> SDLGameControllerUPtr;
  StableHashMap<int, SDLGameControllerUPtr> m_SdlControllers;

  typedef std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> SDLSurfaceUPtr;
  typedef std::unique_ptr<SDL_Cursor, decltype(&SDL_DestroyCursor)> SDLCursorUPtr;
  struct CursorEntry {
    ImageConstPtr image = nullptr;
    SDLSurfaceUPtr sdlSurface;
    SDLCursorUPtr sdlCursor;

    CursorEntry() : image(nullptr), sdlSurface(nullptr, SDL_DestroySurface), sdlCursor(nullptr, SDL_DestroyCursor) {};
  };

  typedef tuple<unsigned, Vec2I, String> CursorDescriptor;

  HashTtlCache<CursorDescriptor, std::shared_ptr<CursorEntry>> m_cursorCache;
  CursorDescriptor m_currentCursor;

  Vec2U m_windowSize = {800, 600};
  WindowMode m_windowMode = WindowMode::Normal;
  Map<PhysicalKey, Key> m_gameKeys;
  Set<PhysicalKey> m_imguiKeys;
  std::bitset<256> m_gameMouseButtons; // Indexed by SDL's Uint8 button IDs.

  String m_windowTitle = "Starbound";
  bool m_windowVSync = true;
  bool m_preferAdaptiveVSync = true;
  unsigned m_maxFrameSkip = 5;
  bool m_cursorVisible = true;
  bool m_cursorHardware = true;
  bool m_acceptingTextInput = false;
  bool m_audioEnabled = false;
  bool m_quitRequested = false;
  float m_displayScale = 1.0f;
  const char* m_videoDriver;
  const char* m_audioDriver;

  OpenGlRendererPtr m_renderer;
  ApplicationUPtr m_application;
  PcPlatformServicesUPtr m_platformServices;
};

int runMainApplication(ApplicationUPtr application, StringList cmdLineArgs) {
  try {
    {
      SdlPlatform platform(std::move(application), std::move(cmdLineArgs));
      platform.run();
    }
    Logger::info("Application: stopped gracefully");
    return 0;
  } catch (std::exception const& e) {
    fatalException(e, true);
  } catch (...) {
    fatalError("Unknown Exception", true);
  }
  return 1;
}

}
