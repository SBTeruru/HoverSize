#pragma once

#include "core/cache_manager.hpp"
#include "core/path_fetcher.hpp"
#include "core/scanner.hpp"
#include "ui/overlay_window.hpp"
#include "ui/tooltip_suppressor.hpp"

#include <windows.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace hoversize
{

// 常駐アプリ本体。UI スレッドでマウスフック・トレイアイコン・オーバーレイを管理し、
// パス取得と走査はそれぞれのワーカースレッドに任せる。
//
//   マウス移動 ─► 200ms 静止 ─► PathFetcher (UIA + COM) ─► CacheManager ─┬─ Hit ─► Overlay
//                                                                         └─ Miss ─► ScanJob ─► Overlay
class App
{
public:
  App() = default;
  ~App();

  App(const App&) = delete;
  App& operator=(const App&) = delete;

  int Run(HINSTANCE instance);

private:
  static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);
  static LRESULT CALLBACK MouseHookProc(int code, WPARAM wparam, LPARAM lparam);

  LRESULT HandleMessage(UINT message, WPARAM wparam, LPARAM lparam);

  void OnCursorMoved(POINT pt);
  void OnMouseAction();
  void OnDebounceElapsed();
  void OnPathResolved();
  void OnScanUpdate(uint32_t job_id);
  void OnTrayIcon(LPARAM lparam);

  void StartScan();
  void ClearTarget();
  void ReapRetiredScans();
  void ShowOverlay();
  ui::OverlayContent BuildContent() const;

  void AddTrayIcon();
  void RemoveTrayIcon();

  static App* instance_;

  HINSTANCE hinstance_ = nullptr;
  HWND hwnd_ = nullptr;
  HHOOK mouse_hook_ = nullptr;
  UINT taskbar_created_message_ = 0;

  ui::OverlayWindow overlay_;
  ui::TooltipSuppressor tooltip_suppressor_;
  core::CacheManager cache_{ 512, std::chrono::seconds(60) };
  std::unique_ptr<core::PathFetcher> fetcher_;

  POINT cursor_{};
  uint32_t request_seq_ = 0;

  // 現在ホバー中のフォルダーと、その集計状態
  std::optional<core::HoverTarget> target_;
  core::ScanResult stats_;
  bool scanning_ = false;

  uint32_t scan_seq_ = 0;
  std::unique_ptr<core::ScanJob> scan_;
  // 停止要求済みで終了待ちの走査 (UI スレッドで join を待たないよう、終了してから破棄する)
  std::vector<std::unique_ptr<core::ScanJob>> retired_scans_;
};

} // namespace hoversize
