#pragma once

#include "core/cache_manager.hpp"
#include "core/path_fetcher.hpp"
#include "core/scanner.hpp"
#include "core/settings.hpp"
#include "core/usn_monitor.hpp"
#include "ui/overlay.hpp"
#include "ui/tooltip_suppressor.hpp"

#include <windows.h>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>

namespace hoversize
{

// 常駐アプリ本体。UI スレッドでマウスフック・トレイアイコン・オーバーレイを管理し、
// パス取得と走査はそれぞれのワーカースレッドに任せる。
//
//   マウス移動 ─► 静止 (debounce_ms) ─► PathFetcher (UIA + COM) ─► CacheManager ─┬─ Hit ─► Overlay
//                                                                                 └─ Miss ─► ScanJob (100ms ごとに経過を表示) ─► Overlay
//   UsnMonitor (USN ジャーナル) ─► 変更のあったフォルダーとその祖先のキャッシュを無効化 (次のホバーで走査し直す)
//   SettingsWatcher ─► config.json の変更を読み直す
class App
{
public:
  App() = default;
  ~App();

  App(const App&) = delete;
  App& operator=(const App&) = delete;

  // renderer_override: 起動引数で描画方式を指定されたとき (指定が無ければ config.json の renderer)
  int Run(HINSTANCE instance, std::optional<ui::OverlayRenderer> renderer_override);

private:
  static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);
  static LRESULT CALLBACK MouseHookProc(int code, WPARAM wparam, LPARAM lparam);

  LRESULT HandleMessage(UINT message, WPARAM wparam, LPARAM lparam);

  void OnCursorMoved(POINT pt);
  void OnMouseAction();
  // エクスプローラーが標準のツールチップを出した (root はそれを出したトップレベルウィンドウ)
  void OnExplorerTooltipShown(HWND root);
  void OnDebounceElapsed();
  void OnPathResolved();
  void OnScanUpdate(uint32_t job_id);
  void OnScanTick();
  void OnCacheInvalidated();
  void OnMaintenance();
  void OnTrayIcon(LPARAM lparam);
  void ReloadSettings();

  // トレイメニューの各項目
  void ShowAbout();
  void OpenSettingsFile();
  void ClearCache();
  void ToggleStartup();
  void SetPaused(bool paused);

  void StartScan();
  // 走査で読み終えた直下の子フォルダーの結果をキャッシュする (走査中に中身が変わった子は入れない)
  void StoreCompletedChildren();
  // 今の走査が、変更を追跡しているボリュームで、追跡を始めた後に始まったか (結果をそのまま信頼できるか)
  [[nodiscard]] bool IsTrackedScan(uint64_t volume_serial) const;
  [[nodiscard]] std::chrono::milliseconds CacheTtlFor(uint64_t volume_serial) const;
  void ClearTarget();
  void ShowOverlay();
  [[nodiscard]] ui::OverlayContent BuildContent() const;
  // --trace のときだけ、表示の仕方 (cache / scan / file / same) と要求からの時間、走査の終わり方と時間を書き出す
  void TraceShown(const wchar_t* how) const;
  void TraceScanEnded(const wchar_t* how) const;
  // 占有率 (%) の分母 (ドライブのルートなら使用量の行) を content に設定する
  void SetShareBase(const core::HoverTarget& target, ui::OverlayContent& content) const;
  void RestartDebounceTimer();

  bool InstallMouseHook();
  void RemoveMouseHook();
  void AddTrayIcon();
  void UpdateTrayIcon();
  void RemoveTrayIcon();

  static App* instance_;

  HINSTANCE hinstance_ = nullptr;
  HWND hwnd_ = nullptr;
  HHOOK mouse_hook_ = nullptr;
  HICON tray_icon_ = nullptr;
  UINT taskbar_created_message_ = 0;
  bool paused_ = false;

  std::filesystem::path settings_path_;
  core::Settings settings_;
  std::unique_ptr<core::SettingsWatcher> settings_watcher_;

  std::unique_ptr<ui::Overlay> overlay_;
  ui::TooltipSuppressor tooltip_suppressor_;
  std::unique_ptr<ui::TooltipWatcher> tooltip_watcher_;
  // TTL は CacheTtlFor() で決めて Store() に渡す
  core::CacheManager cache_{ 512, std::chrono::seconds(60) };
  std::unique_ptr<core::PathFetcher> fetcher_;
  std::unique_ptr<core::UsnMonitor> usn_monitor_;
  bool maintenance_timer_ = false;

  POINT cursor_{};
  // 待機 (debounce_ms) を始めた位置と、そこから「止まっている」とみなす範囲 (Windows のホバー判定の設定)
  POINT hover_anchor_{};
  SIZE hover_area_{};
  uint32_t request_seq_ = 0;

  // 現在ホバー中の項目と、その集計状態
  std::optional<core::HoverTarget> target_;
  core::ScanResult stats_;
  bool scanning_ = false;
  bool scan_stale_ = false; // 走査中に中身が変わった (結果をキャッシュしない)
  // 走査を始めてから無効化されたキーとボリューム (そのキーの子フォルダーの結果はキャッシュしない)
  std::vector<core::CacheKey> scan_invalidated_keys_;
  bool scan_volume_invalidated_ = false;
  uint64_t scan_start_tick_ = 0;

  // 計測 (--trace のときだけ使う)
  int64_t trace_request_qpc_ = 0; // パス取得を要求した時刻
  int64_t trace_scan_qpc_ = 0; // 走査を始めた時刻
  uint32_t trace_scan_request_ = 0; // 走査のきっかけになった要求の番号

  uint32_t scan_seq_ = 0;
  // scan_ より先に宣言する (scan_ の破棄後にプールを止める)
  core::ScanPool scan_pool_;
  std::unique_ptr<core::ScanJob> scan_;
};

} // namespace hoversize
