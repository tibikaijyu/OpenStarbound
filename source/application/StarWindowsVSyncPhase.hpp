#pragma once

#include "StarFixedFrameClock.hpp"
#include "StarLogging.hpp"

#include "SDL3/SDL.h"
#include <d3dkmthk.h>

#include <algorithm>
#include <cmath>
#include <optional>
#include <vector>

namespace Star {

// Only presentation deadlines are delayed. QPC-based simulation deadlines
// continue independently, including when a frame crosses a vertical blank.
class WindowsVSyncPhase {
public:
  using Time = FixedFrameClock::Time;

  explicit WindowsVSyncPhase(bool enabled) {
    if (!enabled)
      return;
    HMODULE gdi = GetModuleHandleW(L"gdi32.dll");
    if (!gdi)
      return;
    m_open = reinterpret_cast<decltype(m_open)>(GetProcAddress(gdi, "D3DKMTOpenAdapterFromGdiDisplayName"));
    m_close = reinterpret_cast<decltype(m_close)>(GetProcAddress(gdi, "D3DKMTCloseAdapter"));
    m_scan = reinterpret_cast<decltype(m_scan)>(GetProcAddress(gdi, "D3DKMTGetScanLine"));
  }

  WindowsVSyncPhase(WindowsVSyncPhase const&) = delete;
  WindowsVSyncPhase& operator=(WindowsVSyncPhase const&) = delete;
  ~WindowsVSyncPhase() { close(); }

  void reset() {
    close();
    m_validateAt = 0;
    m_deferred = false;
  }

  Time target(SDL_Window* window, unsigned cap, bool focused, Time now) {
    if (!m_open || !m_close || !m_scan)
      return 0;
    if (!focused) {
      reset();
      return 0;
    }
    if (m_deferred) {
      m_deferred = false;
      return 0;
    }
    if (now >= m_validateAt) {
      m_validateAt = now + 2'000'000'000;
      updateOutput(window, cap);
    }
    if (!m_adapter)
      return 0;

    D3DKMT_GETSCANLINE scan{};
    scan.hAdapter = m_adapter;
    scan.VidPnSourceId = m_source;
    if (m_scan(&scan) != 0) {
      close();
      return 0;
    }
    if (scan.InVerticalBlank || scan.ScanLine >= m_activeLines)
      return 0;
    auto untilBlank = static_cast<Time>((m_activeLines - scan.ScanLine) * m_lineNs);
    if (untilBlank > RiskWindowNs)
      return 0;

    int interval = 0;
    if (!SDL_GL_GetSwapInterval(&interval) || interval != 1) {
      close();
      return 0;
    }
    m_deferred = true;
    return static_cast<Time>(SDL_GetTicksNS()) + untilBlank + AfterBlankNs;
  }

private:
  static constexpr Time RiskWindowNs = 4'000'000;
  static constexpr Time AfterBlankNs = 1'500'000;

  void updateOutput(SDL_Window* window, unsigned cap) {
    int interval = 0;
    auto properties = SDL_GetWindowProperties(window);
    auto hwnd = static_cast<HWND>(SDL_GetPointerProperty(properties, SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));
    auto monitor = hwnd ? MonitorFromWindow(hwnd, MONITOR_DEFAULTTONULL) : nullptr;
    if (!SDL_GL_GetSwapInterval(&interval) || interval != 1 || !monitor) {
      close();
      return;
    }

    bool changed = monitor != m_monitor || !m_adapter;
    if (changed && !open(monitor))
      return;
    auto signal = targetSignal(m_luid, m_source);
    if (!signal || !signal->activeSize.cy || signal->totalSize.cy < signal->activeSize.cy
        || !signal->vSyncFreq.Numerator || !signal->vSyncFreq.Denominator) {
      close();
      return;
    }
    auto refresh = static_cast<double>(signal->vSyncFreq.Numerator) / signal->vSyncFreq.Denominator;
    if (std::abs(refresh - cap) > 0.25) {
      close();
      return;
    }
    m_activeLines = signal->activeSize.cy;
    m_lineNs = 1e9 / refresh / signal->totalSize.cy;
    if (changed)
      Logger::info("Application: aligning fixed VSync rendering to display source {} ({} Hz)", m_source, refresh);
  }

  bool open(HMONITOR monitor) {
    close();
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(monitor, reinterpret_cast<MONITORINFO*>(&info)))
      return false;
    D3DKMT_OPENADAPTERFROMGDIDISPLAYNAME adapter{};
    std::copy_n(info.szDevice, CCHDEVICENAME, adapter.DeviceName);
    if (m_open(&adapter) != 0)
      return false;
    m_adapter = adapter.hAdapter;
    m_luid = adapter.AdapterLuid;
    m_source = adapter.VidPnSourceId;
    m_monitor = monitor;
    return true;
  }

  static std::optional<DISPLAYCONFIG_VIDEO_SIGNAL_INFO> targetSignal(LUID luid, UINT source) {
    UINT32 pathCount = 0;
    UINT32 modeCount = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pathCount, &modeCount) != ERROR_SUCCESS)
      return {};
    std::vector<DISPLAYCONFIG_PATH_INFO> paths(pathCount);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(modeCount);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &pathCount, paths.data(), &modeCount, modes.data(), nullptr) != ERROR_SUCCESS)
      return {};
    paths.resize(pathCount);
    std::optional<DISPLAYCONFIG_VIDEO_SIGNAL_INFO> result;
    for (auto const& path : paths) {
      auto const& adapter = path.sourceInfo.adapterId;
      if (adapter.HighPart != luid.HighPart || adapter.LowPart != luid.LowPart || path.sourceInfo.id != source)
        continue;
      // A cloned source cannot identify one independent display clock.
      auto index = path.targetInfo.modeInfoIdx;
      if (result || index >= modeCount || modes[index].infoType != DISPLAYCONFIG_MODE_INFO_TYPE_TARGET)
        return {};
      result = modes[index].targetMode.targetVideoSignalInfo;
    }
    return result;
  }

  void close() {
    if (m_adapter) {
      D3DKMT_CLOSEADAPTER adapter{};
      adapter.hAdapter = m_adapter;
      m_close(&adapter);
      m_adapter = 0;
    }
    m_monitor = nullptr;
  }

  NTSTATUS (APIENTRY* m_open)(D3DKMT_OPENADAPTERFROMGDIDISPLAYNAME*) = nullptr;
  NTSTATUS (APIENTRY* m_close)(D3DKMT_CLOSEADAPTER const*) = nullptr;
  NTSTATUS (APIENTRY* m_scan)(D3DKMT_GETSCANLINE*) = nullptr;
  HMONITOR m_monitor = nullptr;
  D3DKMT_HANDLE m_adapter = 0;
  LUID m_luid{};
  UINT m_source = 0;
  UINT32 m_activeLines = 0;
  double m_lineNs = 0;
  Time m_validateAt = 0;
  bool m_deferred = false;
};

}
