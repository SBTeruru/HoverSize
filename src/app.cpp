#include "app.hpp"

#include "core/hover_surface.hpp"
#include "core/path_util.hpp"
#include "core/startup.hpp"
#include "core/trace.hpp"
#include "resource.h"
#include "version.h"

#include <commctrl.h>
#include <shellapi.h>

#include <format>
#include <utility>

namespace hoversize
{

namespace
{

constexpr wchar_t kWindowClass[] = L"HoverSize.Main";

constexpr UINT WM_APP_PATH_RESOLVED = WM_APP + 1;
constexpr UINT WM_APP_SCAN_UPDATE = WM_APP + 2;
constexpr UINT WM_APP_TRAY = WM_APP + 3;
constexpr UINT WM_APP_CACHE_INVALIDATED = WM_APP + 4;
constexpr UINT WM_APP_SETTINGS_CHANGED = WM_APP + 5;
constexpr UINT WM_APP_EXPLORER_TOOLTIP = WM_APP + 6;

constexpr UINT_PTR kDebounceTimerId = 1;
// 期限切れのキャッシュを消し、キャッシュの無くなったボリュームの監視をやめる間隔
constexpr UINT_PTR kMaintenanceTimerId = 2;
constexpr UINT kMaintenanceMs = 60'000;
// 設定ファイルの変更通知からこの時間待って読み直す (エディターは保存で何度か書き込むことがある)
constexpr UINT_PTR kSettingsReloadTimerId = 3;
constexpr UINT kSettingsReloadDelayMs = 300;
// 走査中だけ、この間隔で集計値と経過時間の表示を進める
// (走査の経過通知は走査が進んだときしか来ないので、1 回の I/O が返らない間も止まって見えないようにする)
constexpr UINT_PTR kScanTickTimerId = 4;
constexpr UINT kScanTickMs = 250;

constexpr UINT kTrayIconId = 1;

// トレイメニューの項目 (TrackPopupMenu は UINT で返す)
constexpr UINT kMenuAbout = 1;
constexpr UINT kMenuOpenSettings = 2;
constexpr UINT kMenuStartup = 3;
constexpr UINT kMenuPause = 4;
constexpr UINT kMenuExit = 5;
constexpr UINT kMenuClearCache = 6;

ui::OverlayRenderer ToOverlayRenderer(core::RendererSetting renderer)
{
  // "dcomp" は DirectComposition を試し、使えなければ GDI にする
  return renderer == core::RendererSetting::kGdi ? ui::OverlayRenderer::kGdi : ui::OverlayRenderer::kAuto;
}

} // namespace

App* App::instance_ = nullptr;

App::~App()
{
  RemoveMouseHook();
  if (tray_icon_)
  {
    DestroyIcon(tray_icon_);
  }
  instance_ = nullptr;
}

int App::Run(HINSTANCE instance, std::optional<ui::OverlayRenderer> renderer_override)
{
  hinstance_ = instance;
  instance_ = this;

  settings_path_ = core::DefaultSettingsPath();
  if (!settings_path_.empty())
  {
    settings_ = core::LoadOrCreateSettings(settings_path_);
  }

  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.lpfnWndProc = WindowProc;
  wc.hInstance = instance;
  wc.lpszClassName = kWindowClass;
  if (!RegisterClassExW(&wc))
  {
    return 1;
  }

  // トレイアイコンの通知と TaskbarCreated を受けるため、メッセージ専用ではない非表示ウィンドウを使う
  hwnd_ = CreateWindowExW(0, kWindowClass, L"HoverSize", WS_OVERLAPPED, 0, 0, 0, 0, nullptr, nullptr, instance, this);
  if (!hwnd_)
  {
    return 1;
  }
  overlay_ = ui::CreateOverlay(instance, renderer_override.value_or(ToOverlayRenderer(settings_.renderer)));
  if (!overlay_)
  {
    return 1;
  }

  fetcher_ = std::make_unique<core::PathFetcher>(hwnd_, WM_APP_PATH_RESOLVED);
  usn_monitor_ = std::make_unique<core::UsnMonitor>(hwnd_, WM_APP_CACHE_INVALIDATED);
  tooltip_watcher_ = std::make_unique<ui::TooltipWatcher>(hwnd_, WM_APP_EXPLORER_TOOLTIP);
  if (!settings_path_.empty())
  {
    settings_watcher_ = std::make_unique<core::SettingsWatcher>(settings_path_, hwnd_, WM_APP_SETTINGS_CHANGED);
  }
  taskbar_created_message_ = RegisterWindowMessageW(L"TaskbarCreated");
  LoadIconMetric(instance, MAKEINTRESOURCEW(IDI_APP), LIM_SMALL, &tray_icon_);
  AddTrayIcon();

  if (!InstallMouseHook())
  {
    DestroyWindow(hwnd_);
    return 1;
  }

  MSG msg{};
  while (GetMessageW(&msg, nullptr, 0, 0) > 0)
  {
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }

  RemoveMouseHook();
  tooltip_watcher_.reset();
  settings_watcher_.reset();
  fetcher_.reset();
  usn_monitor_.reset();
  return static_cast<int>(msg.wParam);
}

LRESULT CALLBACK App::WindowProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam)
{
  if (message == WM_NCCREATE)
  {
    auto* create = reinterpret_cast<CREATESTRUCTW*>(lparam);
    auto* creating = static_cast<App*>(create->lpCreateParams);
    // CreateWindowExW が戻る前に届くメッセージでも hwnd_ を使えるようにする
    creating->hwnd_ = hwnd;
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(creating));
  }
  auto* app = reinterpret_cast<App*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (!app)
  {
    return DefWindowProcW(hwnd, message, wparam, lparam);
  }
  return app->HandleMessage(message, wparam, lparam);
}

LRESULT CALLBACK App::MouseHookProc(int code, WPARAM wparam, LPARAM lparam)
{
  // 低レベルフックはシステム全体のマウス入力を待たせるので、ここでは状態更新だけを行う
  if (code == HC_ACTION && instance_)
  {
    const auto* info = reinterpret_cast<const MSLLHOOKSTRUCT*>(lparam);
    switch (wparam)
    {
    case WM_MOUSEMOVE:
      instance_->OnCursorMoved(info->pt);
      break;
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
    case WM_MBUTTONDOWN:
    case WM_XBUTTONDOWN:
    case WM_MOUSEWHEEL:
    case WM_MOUSEHWHEEL:
      instance_->cursor_ = info->pt;
      instance_->OnMouseAction();
      break;
    default:
      break;
    }
  }
  return CallNextHookEx(nullptr, code, wparam, lparam);
}

LRESULT App::HandleMessage(UINT message, WPARAM wparam, LPARAM lparam)
{
  switch (message)
  {
  case WM_TIMER:
    if (wparam == kDebounceTimerId)
    {
      OnDebounceElapsed();
    }
    else if (wparam == kMaintenanceTimerId)
    {
      OnMaintenance();
    }
    else if (wparam == kSettingsReloadTimerId)
    {
      KillTimer(hwnd_, kSettingsReloadTimerId);
      ReloadSettings();
    }
    else if (wparam == kScanTickTimerId)
    {
      OnScanTick();
    }
    return 0;
  case WM_APP_PATH_RESOLVED:
    OnPathResolved();
    return 0;
  case WM_APP_SCAN_UPDATE:
    OnScanUpdate(static_cast<uint32_t>(wparam));
    return 0;
  case WM_APP_CACHE_INVALIDATED:
    OnCacheInvalidated();
    return 0;
  case WM_APP_SETTINGS_CHANGED:
    SetTimer(hwnd_, kSettingsReloadTimerId, kSettingsReloadDelayMs, nullptr);
    return 0;
  case WM_APP_TRAY:
    OnTrayIcon(lparam);
    return 0;
  case WM_APP_EXPLORER_TOOLTIP:
    OnExplorerTooltipShown(reinterpret_cast<HWND>(wparam));
    return 0;
  case WM_DESTROY:
    KillTimer(hwnd_, kDebounceTimerId);
    KillTimer(hwnd_, kMaintenanceTimerId);
    KillTimer(hwnd_, kSettingsReloadTimerId);
    KillTimer(hwnd_, kScanTickTimerId);
    RemoveTrayIcon();
    ClearTarget();
    PostQuitMessage(0);
    return 0;
  default:
    if (message == taskbar_created_message_ && message != 0)
    {
      // Explorer の再起動でトレイアイコンが消えるので登録し直す。プロセスも変わるので、ツールチップの監視も張り直す
      AddTrayIcon();
      if (tooltip_watcher_)
      {
        tooltip_watcher_->Reset();
      }
      return 0;
    }
    return DefWindowProcW(hwnd_, message, wparam, lparam);
  }
}

void App::RestartDebounceTimer()
{
  // 今のカーソル位置を起点にする。範囲は Windows のホバー判定の設定を使う (コントロールパネル等で変えられるので毎回読む)
  hover_anchor_ = cursor_;
  UINT width = 0;
  UINT height = 0;
  SystemParametersInfoW(SPI_GETMOUSEHOVERWIDTH, 0, &width, 0);
  SystemParametersInfoW(SPI_GETMOUSEHOVERHEIGHT, 0, &height, 0);
  hover_area_ = SIZE{ static_cast<LONG>(width), static_cast<LONG>(height) };
  // 同じ ID で SetTimer し直すとタイマーがリセットされる (= 起点の近くにとどまってから debounce_ms 後に発火)
  SetTimer(hwnd_, kDebounceTimerId, settings_.debounce_ms, nullptr);
}

void App::OnCursorMoved(POINT pt)
{
  cursor_ = pt;
  // Windows 標準のホバー判定と同じく、待機を始めた位置 (起点) から小さな範囲の中の動きは「止まっている」とみなし、
  // 待機をやり直さない。1 ピクセルの動きでもやり直していたときは、詳細表示の行をゆっくりなぞると、
  // HoverSize が出る前にエクスプローラー標準のツールチップ (同じ範囲で判定し、待機は 400 ms 程度) が出ていた。
  // 範囲は起点に固定する (カーソルに合わせて動かすと、ゆっくり動かし続けるだけで範囲から出られなくなる)
  if (!core::IsWithinHoverArea(hover_anchor_, pt, hover_area_))
  {
    RestartDebounceTimer();
  }

  // 項目から外れたら表示を消し、走査も打ち切る。範囲の中で隣の項目へ移った場合も、そこで待機をやり直す
  if (target_ && !PtInRect(&target_->item_rect, pt))
  {
    ClearTarget();
    RestartDebounceTimer();
  }
}

void App::OnExplorerTooltipShown(HWND root)
{
  // カーソルの下のウィンドウが出したもの (他のウィンドウのツールチップは無視する)
  HWND under = WindowFromPoint(cursor_);
  if (paused_ || !under || GetAncestor(under, GA_ROOT) != root)
  {
    return;
  }
  // 表示中の項目の上なら、標準のツールチップは TooltipSuppressor が画面外へ移す
  if (target_ && PtInRect(&target_->item_rect, cursor_))
  {
    return;
  }
  // エクスプローラーが「この項目にホバーしている」と判断した (カーソルが同じ項目の上をゆっくり動いていても出る)。
  // 待機の残りを待たずにパス取得を始める。HoverSize で表示できる項目なら、表示したときに標準のほうを画面外へ移す。
  // 表示できない項目 (ごみ箱・「PC」のドライブなど) では、標準のツールチップがそのまま残る
  if (core::trace::Enabled())
  {
    core::trace::Write(std::format(L"infotip #{} starts the request", request_seq_ + 1));
  }
  OnDebounceElapsed();
}

void App::OnMouseAction()
{
  // クリック (フォルダーを開く等) やスクロールでカーソル下の項目が変わるので、一旦リセットする
  ClearTarget();
  RestartDebounceTimer();
}

void App::OnDebounceElapsed()
{
  KillTimer(hwnd_, kDebounceTimerId);
  if (paused_ || (target_ && PtInRect(&target_->item_rect, cursor_)))
  {
    return; // 一時停止中、または同じ項目の上で止まっただけ
  }
  fetcher_->Request(cursor_, ++request_seq_, settings_.enable_network_drives);
  if (core::trace::Enabled())
  {
    trace_request_qpc_ = core::trace::Now();
  }
}

void App::TraceShown(const wchar_t* how) const
{
  if (core::trace::Enabled())
  {
    // 要求から表示 (または走査の開始) まで。パス取得の時間に、解決スレッドとの受け渡しとキャッシュの検索を足したもの
    core::trace::Write(std::format(L"show #{} {} after={:.2f}ms", request_seq_, how, core::trace::ElapsedMs(trace_request_qpc_, core::trace::Now())));
  }
}

void App::TraceScanEnded(const wchar_t* how) const
{
  if (core::trace::Enabled() && trace_scan_qpc_ != 0)
  {
    core::trace::Write(std::format(L"scan #{} {} {:.1f}ms files={} folders={} complete={} partial={} reused_children={}", trace_scan_request_, how, core::trace::ElapsedMs(trace_scan_qpc_, core::trace::Now()), stats_.file_count, stats_.folder_count, stats_.is_complete, stats_.is_partial, scan_ ? scan_->ReusedChildren() : 0));
  }
}

void App::OnPathResolved()
{
  auto result = fetcher_->TakeResult();
  if (paused_ || !result || result->request_id != request_seq_)
  {
    return; // 一時停止中、または新しい要求が出ているので古い結果は捨てる
  }
  if (!result->target)
  {
    ClearTarget();
    return;
  }

  core::HoverTarget& target = *result->target;
  // 別のプロセスで開いたフォルダーウィンドウなら、そのプロセスのツールチップも監視する
  tooltip_watcher_->Watch(target.explorer_window);
  if (!PtInRect(&target.item_rect, cursor_))
  {
    return; // 解決中にカーソルが項目の外へ出た (次の要求が出る)
  }
  // ネットワークドライブ上のフォルダーは、設定で許可されていなければ走査しない (表示もしない)
  if (!target.file && target.on_network && !settings_.enable_network_drives)
  {
    ClearTarget();
    return;
  }
  if (target_ && core::SamePath(target_->path, target.path))
  {
    target_->item_rect = target.item_rect;
    ShowOverlay();
    TraceShown(L"same");
    return;
  }

  ClearTarget();
  target_ = std::move(target);
  if (target_->file)
  {
    // ファイルはメタデータを取得済みなので、走査せずにすぐ表示する
    ShowOverlay();
    TraceShown(L"file");
    return;
  }
  if (target_->cache_key)
  {
    if (const core::ScanResult* cached = cache_.Find(*target_->cache_key))
    {
      // 表示中にキャッシュが無効化・追い出しされても表示を保つため、ここでは 1 回だけコピーする
      stats_ = *cached;
      ShowOverlay();
      TraceShown(L"cache");
      return;
    }
  }
  StartScan();
  ShowOverlay();
  TraceShown(L"scan");
}

void App::OnScanUpdate(uint32_t job_id)
{
  if (!scan_ || scan_->id() != job_id)
  {
    return;
  }

  stats_ = scan_->Snapshot();
  StoreCompletedChildren();
  if (scan_->IsFinished())
  {
    scanning_ = false;
    // 最後まで走査した結果を確定値としてキャッシュする。制限時間 (scan_timeout_ms > 0) で打ち切った概算もキャッシュする
    // (大きなフォルダーにホバーするたびに走査し直さないため)。中断した途中の結果は Store が受け付けない。
    // 走査中に中身が変わった結果は古いのでキャッシュしない (表示はする。次のホバーで走査し直す)
    if (!scan_stale_ && target_ && target_->cache_key)
    {
      const uint64_t volume = target_->cache_key->volume_serial;
      cache_.Store(*target_->cache_key, stats_, CacheTtlFor(volume), IsTrackedScan(volume));
    }
    TraceScanEnded(L"finished");
    trace_scan_qpc_ = 0;
    scan_.reset();
    KillTimer(hwnd_, kScanTickTimerId);
  }
  if (overlay_->IsVisible())
  {
    overlay_->Update(BuildContent());
  }
}

void App::OnScanTick()
{
  // 完了は OnScanUpdate で扱う (完了の通知の後でタイマーを止める)
  if (!scan_ || !scanning_)
  {
    KillTimer(hwnd_, kScanTickTimerId);
    return;
  }
  stats_ = scan_->Snapshot();
  if (overlay_->IsVisible())
  {
    overlay_->Update(BuildContent());
  }
}

void App::OnTrayIcon(LPARAM lparam)
{
  if (LOWORD(lparam) != WM_RBUTTONUP && LOWORD(lparam) != WM_CONTEXTMENU)
  {
    return;
  }

  const std::wstring current_command = core::CurrentExecutableCommand();
  // この exe が登録されているときだけチェックを付ける (別の場所の exe が登録されていれば、選ぶとこの exe で登録し直す)
  const bool startup = core::StartupCommand() == current_command;

  HMENU menu = CreatePopupMenu();
  AppendMenuW(menu, MF_STRING, kMenuAbout, L"HoverSize について(&A)");
  AppendMenuW(menu, MF_STRING | (settings_path_.empty() ? MF_GRAYED : 0), kMenuOpenSettings, L"設定ファイルを開く(&S)");
  AppendMenuW(menu, MF_STRING, kMenuClearCache, L"キャッシュをクリア(&C)");
  AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(menu, MF_STRING | (startup ? MF_CHECKED : 0), kMenuStartup, L"Windows 起動時に実行(&W)");
  AppendMenuW(menu, MF_STRING, kMenuPause, paused_ ? L"再開(&R)" : L"一時停止(&P)");
  AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(menu, MF_STRING, kMenuExit, L"終了(&X)");

  POINT pt{};
  GetCursorPos(&pt);
  // メニュー外のクリックで閉じるには、表示前に前面化が必要
  SetForegroundWindow(hwnd_);
  const UINT command = TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY, pt.x, pt.y, 0, hwnd_, nullptr);
  PostMessageW(hwnd_, WM_NULL, 0, 0);
  DestroyMenu(menu);

  switch (command)
  {
  case kMenuAbout:
    ShowAbout();
    break;
  case kMenuOpenSettings:
    OpenSettingsFile();
    break;
  case kMenuClearCache:
    ClearCache();
    break;
  case kMenuStartup:
    ToggleStartup();
    break;
  case kMenuPause:
    SetPaused(!paused_);
    break;
  case kMenuExit:
    DestroyWindow(hwnd_);
    break;
  default:
    break;
  }
}

void App::ShowAbout()
{
  const std::wstring text = std::format(L"HoverSize {}\n\n"
                                        L"エクスプローラーでフォルダーやファイルにカーソルを合わせると、サイズなどをツールチップで表示します。\n\n"
                                        L"設定ファイル: {}\n\n"
                                        L"Copyright (c) 2026 SBTeruru\nMIT License",
    HOVERSIZE_VERSION_WSTRING, settings_path_.empty() ? L"(なし)" : settings_path_.wstring());
  MSGBOXPARAMSW params{};
  params.cbSize = sizeof(params);
  params.hwndOwner = hwnd_;
  params.hInstance = hinstance_;
  params.lpszText = text.c_str();
  params.lpszCaption = L"HoverSize について";
  params.dwStyle = MB_OK | MB_USERICON;
  params.lpszIcon = MAKEINTRESOURCEW(IDI_APP);
  MessageBoxIndirectW(&params);
}

void App::OpenSettingsFile()
{
  // 消されていたら既定値で作り直してから開く
  settings_ = core::LoadOrCreateSettings(settings_path_);
  // 既定のアプリ (.json の関連付け) で開き、関連付けが無ければメモ帳で開く。
  // メモ帳は System32 のフルパスで指定する (名前だけだと、カレントディレクトリなどにある同名の exe を拾うおそれがあるため)
  const auto result = reinterpret_cast<INT_PTR>(ShellExecuteW(hwnd_, L"open", settings_path_.c_str(), nullptr, nullptr, SW_SHOWNORMAL));
  if (result <= 32)
  {
    const std::wstring notepad = core::SystemDirectoryPath(L"notepad.exe");
    const std::wstring arguments = L"\"" + settings_path_.wstring() + L"\"";
    ShellExecuteW(hwnd_, L"open", notepad.empty() ? L"notepad.exe" : notepad.c_str(), arguments.c_str(), nullptr, SW_SHOWNORMAL);
  }
}

void App::ClearCache()
{
  // 次のホバーから走査し直す。表示中の結果はそのまま (カーソルを外すと消える)。
  // キャッシュの無くなったボリュームの変更の追跡は、次のメンテナンス (OnMaintenance) でやめる
  cache_.Clear();
}

void App::ToggleStartup()
{
  const std::wstring command = core::CurrentExecutableCommand();
  const bool enabled = core::StartupCommand() == command;
  const bool ok = enabled ? core::DisableStartup() : core::EnableStartup(command);
  if (!ok)
  {
    MessageBoxW(hwnd_, L"Windows 起動時の自動実行の設定を変更できませんでした。", L"HoverSize", MB_OK | MB_ICONWARNING);
  }
}

void App::SetPaused(bool paused)
{
  if (paused_ == paused)
  {
    return;
  }
  paused_ = paused;
  if (paused_)
  {
    // フック自体を外すので、一時停止中はマウスの入力を一切受け取らない
    RemoveMouseHook();
    KillTimer(hwnd_, kDebounceTimerId);
    ClearTarget();
  }
  else
  {
    InstallMouseHook();
  }
  UpdateTrayIcon();
}

void App::ReloadSettings()
{
  // 書きかけ (JSON として壊れている) の間は今の設定を保つ。描画方式の変更は次の起動から反映する
  if (auto loaded = core::LoadSettings(settings_path_))
  {
    settings_ = *loaded;
  }
}

void App::StartScan()
{
  if (!target_)
  {
    return;
  }
  // 走査の開始より前に追跡を始めておけば、走査中の変更も通知される
  if (const auto& key = target_->cache_key)
  {
    usn_monitor_->Watch(target_->path, key->volume_serial);
    if (!maintenance_timer_)
    {
      SetTimer(hwnd_, kMaintenanceTimerId, kMaintenanceMs, nullptr);
      maintenance_timer_ = true;
    }
  }
  scan_start_tick_ = GetTickCount64();
  if (core::trace::Enabled())
  {
    trace_scan_qpc_ = core::trace::Now();
    trace_scan_request_ = request_seq_;
  }
  scan_stale_ = false;
  scan_invalidated_keys_.clear();
  scan_volume_invalidated_ = false;
  scanning_ = true;
  stats_ = {};
  SetTimer(hwnd_, kScanTickTimerId, kScanTickMs, nullptr);
  core::ScanOptions options;
  options.timeout = settings_.scan_timeout();
  // 読み終えた直下の子フォルダーの結果もキャッシュする (子のキーは親と同じボリュームのシリアル番号 + 子の FileID)
  options.collect_children = target_->cache_key.has_value();
  // キャッシュにある子フォルダーの結果を使い、その配下を読まずに済ませる。変更を追跡しているボリュームで、
  // 追跡中に読んだ結果だけを使う (追跡していなければ、TTL の間に中身が変わっていても気付けないため)。
  // 写しを渡した後に子の中身が変われば、親の配下の変更として scan_stale_ になり、親の結果はキャッシュしない
  if (const auto& key = target_->cache_key; key && IsTrackedScan(key->volume_serial))
  {
    auto known = cache_.TrackedResults(key->volume_serial);
    if (!known.empty())
    {
      options.known_children = std::make_shared<const std::vector<core::KnownFolder>>(std::move(known));
    }
  }
  scan_ = std::make_unique<core::ScanJob>(scan_pool_, target_->path, ++scan_seq_, hwnd_, WM_APP_SCAN_UPDATE, options);
}

bool App::IsTrackedScan(uint64_t volume_serial) const
{
  // 走査を始めた時点で追跡が有効なら、走査中・走査後の変更はすべて通知される。
  // 追跡できない (FAT・ネットワーク・ジャーナル無効など) か、走査の途中で追跡が始まったなら false
  const auto since = usn_monitor_->WatchingSince(volume_serial);
  return since && *since <= scan_start_tick_;
}

std::chrono::milliseconds App::CacheTtlFor(uint64_t volume_serial) const
{
  // 変更を追跡していれば長い TTL にできる (変更があれば無効化される)。そうでなければ短い TTL にする
  if (IsTrackedScan(volume_serial))
  {
    return settings_.cache_ttl_watched();
  }
  return settings_.cache_ttl_unwatched();
}

void App::OnCacheInvalidated()
{
  const core::Invalidations invalidations = usn_monitor_->TakeInvalidations();
  const std::optional<core::CacheKey> target_key = target_ && !target_->file ? target_->cache_key : std::nullopt;
  bool target_changed = false;
  for (const core::CacheKey& key : invalidations.keys)
  {
    cache_.Invalidate(key);
    target_changed |= target_key && *target_key == key;
  }
  for (const uint64_t volume : invalidations.volumes)
  {
    cache_.InvalidateVolume(volume);
    target_changed |= target_key && target_key->volume_serial == volume;
  }

  // 走査中のフォルダーの中身が変わったら、その結果はキャッシュしない。
  // 表示中の値はそのままにし、次のホバーで走査し直す (中身が頻繁に変わるフォルダーで走査が止まらなくなるのを避ける)
  if (target_changed && scan_)
  {
    scan_stale_ = true;
  }
  // 走査中に中身が変わった子フォルダーの結果もキャッシュしない (子の配下が変われば子のキーも無効化される)
  if (scan_)
  {
    scan_invalidated_keys_.insert(scan_invalidated_keys_.end(), invalidations.keys.begin(), invalidations.keys.end());
    scan_volume_invalidated_ |= target_key && std::ranges::find(invalidations.volumes, target_key->volume_serial) != invalidations.volumes.end();
  }
}

void App::StoreCompletedChildren()
{
  if (!scan_ || !target_ || !target_->cache_key)
  {
    return;
  }
  const uint64_t volume = target_->cache_key->volume_serial;
  size_t stored = 0;
  for (core::ChildScanResult& child : scan_->TakeCompletedChildren())
  {
    const core::CacheKey key{ volume, child.file_id };
    if (scan_volume_invalidated_ || std::ranges::find(scan_invalidated_keys_, key) != scan_invalidated_keys_.end())
    {
      continue;
    }
    stored += cache_.Store(key, child.stats, CacheTtlFor(volume), IsTrackedScan(volume)) ? 1 : 0;
  }
  if (stored != 0 && core::trace::Enabled())
  {
    core::trace::Write(std::format(L"children #{} stored={}", trace_scan_request_, stored));
  }
}

void App::OnMaintenance()
{
  cache_.PurgeExpired();
  // キャッシュの無くなったボリュームは、変更を追跡する意味が無いので監視をやめる (追跡できなかったボリュームも、次の走査で判定し直す)
  const std::optional<uint64_t> scanning_volume = scan_ && target_ && target_->cache_key ? std::optional(target_->cache_key->volume_serial) : std::nullopt;
  for (const uint64_t volume : usn_monitor_->WatchedVolumes())
  {
    if (!cache_.HasVolume(volume) && volume != scanning_volume)
    {
      usn_monitor_->Unwatch(volume);
    }
  }
  if (usn_monitor_->WatchedVolumes().empty())
  {
    KillTimer(hwnd_, kMaintenanceTimerId);
    maintenance_timer_ = false;
  }
}

void App::ClearTarget()
{
  if (scan_ && core::trace::Enabled())
  {
    // 走査中にホバーを外した (そこまでの途中経過を書き出す)
    stats_ = scan_->Snapshot();
    TraceScanEnded(L"cancelled");
    trace_scan_qpc_ = 0;
  }
  // 止める前に読み終えていた子フォルダーの結果は残す
  StoreCompletedChildren();
  // 破棄で停止を要求する (走査スレッドの終了は待たない)
  scan_.reset();
  KillTimer(hwnd_, kScanTickTimerId);
  if (overlay_)
  {
    overlay_->Hide();
  }
  tooltip_suppressor_.Stop();
  target_.reset();
  stats_ = {};
  scanning_ = false;
}

void App::ShowOverlay()
{
  if (!target_)
  {
    return;
  }
  overlay_->Show(BuildContent(), cursor_);
  tooltip_suppressor_.Start(target_->explorer_window);
}

ui::OverlayContent App::BuildContent() const
{
  ui::OverlayContent content;
  content.title = target_ ? target_->display_name : std::wstring();
  content.file = target_ ? target_->file : std::nullopt;
  content.is_folder_link = target_ && target_->is_folder_link;
  content.stats = stats_;
  content.scanning = scanning_;
  content.scan_elapsed_ms = scanning_ ? GetTickCount64() - scan_start_tick_ : 0;
  if (target_ && !target_->file)
  {
    SetShareBase(*target_, content);
  }
  return content;
}

void App::SetShareBase(const core::HoverTarget& target, ui::OverlayContent& content) const
{
  if (target.is_volume_root)
  {
    content.volume_usage = target.volume_usage;
    return;
  }
  // ルート直下のフォルダーは、ルートを走査した結果があってもドライブの使用量と比べる (分母がその時々で変わらないように)
  if (target.parent_is_volume_root)
  {
    if (target.volume_usage)
    {
      content.share_base_bytes = target.volume_usage->used_bytes;
      content.share_base = ui::OverlayContent::ShareBase::kVolumeUsage;
    }
    return;
  }
  // 親フォルダーの走査はしない。キャッシュにある、最後まで読めた結果だけを使う
  // (概算の親と比べると 100% を超えることがある。別のボリュームの親 (マウントポイントの中) とは比べない)。
  // 表示を更新するたびに引き直す (無効化で消えた親は使わない)
  if (!target.parent_key || !target.cache_key || target.parent_key->volume_serial != target.cache_key->volume_serial)
  {
    return;
  }
  const core::ScanResult* parent = cache_.Peek(*target.parent_key);
  if (parent && parent->is_complete && !parent->is_partial)
  {
    content.share_base_bytes = parent->allocated_bytes;
    content.share_base = ui::OverlayContent::ShareBase::kParentFolder;
  }
}

bool App::InstallMouseHook()
{
  // マウスが動いたときだけ呼ばれるので、静止中の CPU 使用はゼロ
  if (!mouse_hook_)
  {
    mouse_hook_ = SetWindowsHookExW(WH_MOUSE_LL, MouseHookProc, hinstance_, 0);
  }
  return mouse_hook_ != nullptr;
}

void App::RemoveMouseHook()
{
  if (mouse_hook_)
  {
    UnhookWindowsHookEx(mouse_hook_);
    mouse_hook_ = nullptr;
  }
}

void App::AddTrayIcon()
{
  NOTIFYICONDATAW data{};
  data.cbSize = sizeof(data);
  data.hWnd = hwnd_;
  data.uID = kTrayIconId;
  data.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
  data.uCallbackMessage = WM_APP_TRAY;
  data.hIcon = tray_icon_ ? tray_icon_ : LoadIconW(nullptr, IDI_APPLICATION);
  wcscpy_s(data.szTip, paused_ ? L"HoverSize (一時停止中)" : L"HoverSize");
  Shell_NotifyIconW(NIM_ADD, &data);
}

void App::UpdateTrayIcon()
{
  NOTIFYICONDATAW data{};
  data.cbSize = sizeof(data);
  data.hWnd = hwnd_;
  data.uID = kTrayIconId;
  data.uFlags = NIF_TIP;
  wcscpy_s(data.szTip, paused_ ? L"HoverSize (一時停止中)" : L"HoverSize");
  Shell_NotifyIconW(NIM_MODIFY, &data);
}

void App::RemoveTrayIcon()
{
  NOTIFYICONDATAW data{};
  data.cbSize = sizeof(data);
  data.hWnd = hwnd_;
  data.uID = kTrayIconId;
  Shell_NotifyIconW(NIM_DELETE, &data);
}

} // namespace hoversize
