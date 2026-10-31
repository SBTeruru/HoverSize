#pragma once

#include "core/cache_manager.hpp"
#include "core/path_fetcher.hpp"
#include "core/scanner.hpp"
#include "core/usn_monitor.hpp"
#include "ui/overlay.hpp"
#include "ui/tooltip_suppressor.hpp"

#include <windows.h>

#include <cstdint>
#include <memory>
#include <optional>

namespace hoversize
{

// 常駐アプリ本体。UI スレッドでマウスフック・トレイアイコン・オーバーレイを管理し、
// パス取得と走査はそれぞれのワーカースレッドに任せる。
//
//   マウス移動 ─► 200ms 静止 ─► PathFetcher (UIA + COM) ─► CacheManager ─┬─ Hit ─► Overlay
//                                                                         └─ Miss ─► ScanJob ─► Overlay
//   UsnMonitor (USN ジャーナル) ─► 変更のあったフォルダーとその祖先のキャッシュを無効化 (次のホバーで走査し直す)
class App
{
public:
  App() = default;
  ~App();

  App(const App&) = delete;
  App& operator=(const App&) = delete;

  int Run(HINSTANCE instance, ui::OverlayRenderer renderer);

private:
  static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);
  static LRESULT CALLBACK MouseHookProc(int code, WPARAM wparam, LPARAM lparam);

  LRESULT HandleMessage(UINT message, WPARAM wparam, LPARAM lparam);

  void OnCursorMoved(POINT pt);
  void OnMouseAction();
  void OnDebounceElapsed();
  void OnPathResolved();
  void OnScanUpdate(uint32_t job_id);
  void OnCacheInvalidated();
  void OnMaintenance();
  void OnTrayIcon(LPARAM lparam);

  void StartScan();
  [[nodiscard]] std::chrono::milliseconds CacheTtlFor(uint64_t volume_serial) const;
  void ClearTarget();
  void ShowOverlay();
  [[nodiscard]] ui::OverlayContent BuildContent() const;

  void AddTrayIcon();
  void RemoveTrayIcon();

  static App* instance_;

  HINSTANCE hinstance_ = nullptr;
  HWND hwnd_ = nullptr;
  HHOOK mouse_hook_ = nullptr;
  UINT taskbar_created_message_ = 0;

  std::unique_ptr<ui::Overlay> overlay_;
  ui::TooltipSuppressor tooltip_suppressor_;
  // TTL を指定しない Store() は、変更を追跡していないボリューム向けの短い TTL になる
  core::CacheManager cache_{ 512, std::chrono::seconds(60) };
  std::unique_ptr<core::PathFetcher> fetcher_;
  std::unique_ptr<core::UsnMonitor> usn_monitor_;
  bool maintenance_timer_ = false;

  POINT cursor_{};
  uint32_t request_seq_ = 0;

  // 現在ホバー中のフォルダーと、その集計状態
  std::optional<core::HoverTarget> target_;
  core::ScanResult stats_;
  bool scanning_ = false;
  bool scan_stale_ = false; // 走査中に中身が変わった (結果をキャッシュしない)
  uint64_t scan_start_tick_ = 0;

  uint32_t scan_seq_ = 0;
  // scan_ より先に宣言する (scan_ の破棄後にプールを止める)
  core::ScanPool scan_pool_;
  std::unique_ptr<core::ScanJob> scan_;
};

} // namespace hoversize
