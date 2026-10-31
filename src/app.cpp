#include "app.hpp"

#include "core/path_util.hpp"

#include <shellapi.h>

#include <utility>

namespace hoversize
{

namespace
{

constexpr wchar_t kWindowClass[] = L"HoverSize.Main";

constexpr UINT WM_APP_PATH_RESOLVED = WM_APP + 1;
constexpr UINT WM_APP_SCAN_UPDATE = WM_APP + 2;
constexpr UINT WM_APP_TRAY = WM_APP + 3;

constexpr UINT_PTR kDebounceTimerId = 1;
constexpr UINT kDebounceMs = 200;
constexpr UINT kTrayIconId = 1;
constexpr UINT kMenuExit = 1;

} // namespace

App* App::instance_ = nullptr;

App::~App()
{
  if (mouse_hook_)
  {
    UnhookWindowsHookEx(mouse_hook_);
  }
  instance_ = nullptr;
}

int App::Run(HINSTANCE instance, ui::OverlayRenderer renderer)
{
  hinstance_ = instance;
  instance_ = this;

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
  overlay_ = ui::CreateOverlay(instance, renderer);
  if (!overlay_)
  {
    return 1;
  }

  fetcher_ = std::make_unique<core::PathFetcher>(hwnd_, WM_APP_PATH_RESOLVED);
  taskbar_created_message_ = RegisterWindowMessageW(L"TaskbarCreated");
  AddTrayIcon();

  // マウスが動いたときだけ呼ばれるので、静止中の CPU 使用はゼロ
  mouse_hook_ = SetWindowsHookExW(WH_MOUSE_LL, MouseHookProc, instance, 0);
  if (!mouse_hook_)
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

  UnhookWindowsHookEx(mouse_hook_);
  mouse_hook_ = nullptr;
  fetcher_.reset();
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
    return 0;
  case WM_APP_PATH_RESOLVED:
    OnPathResolved();
    return 0;
  case WM_APP_SCAN_UPDATE:
    OnScanUpdate(static_cast<uint32_t>(wparam));
    return 0;
  case WM_APP_TRAY:
    OnTrayIcon(lparam);
    return 0;
  case WM_DESTROY:
    KillTimer(hwnd_, kDebounceTimerId);
    RemoveTrayIcon();
    ClearTarget();
    PostQuitMessage(0);
    return 0;
  default:
    if (message == taskbar_created_message_ && message != 0)
    {
      // Explorer の再起動でトレイアイコンが消えるので登録し直す
      AddTrayIcon();
      return 0;
    }
    return DefWindowProcW(hwnd_, message, wparam, lparam);
  }
}

void App::OnCursorMoved(POINT pt)
{
  cursor_ = pt;
  // 同じ ID で SetTimer し直すとタイマーがリセットされる (= 静止してから kDebounceMs 後に発火)
  SetTimer(hwnd_, kDebounceTimerId, kDebounceMs, nullptr);

  // 項目から外れたら表示を消し、走査も打ち切る
  if (target_ && !PtInRect(&target_->item_rect, pt))
  {
    ClearTarget();
  }
}

void App::OnMouseAction()
{
  // クリック (フォルダーを開く等) やスクロールでカーソル下の項目が変わるので、一旦リセットする
  ClearTarget();
  SetTimer(hwnd_, kDebounceTimerId, kDebounceMs, nullptr);
}

void App::OnDebounceElapsed()
{
  KillTimer(hwnd_, kDebounceTimerId);
  if (target_ && PtInRect(&target_->item_rect, cursor_))
  {
    return; // 同じ項目の上で止まっただけ
  }
  fetcher_->Request(cursor_, ++request_seq_);
}

void App::OnPathResolved()
{
  auto result = fetcher_->TakeResult();
  if (!result || result->request_id != request_seq_)
  {
    return; // 新しい要求が出ているので古い結果は捨てる
  }
  if (!result->target)
  {
    ClearTarget();
    return;
  }

  core::HoverTarget& target = *result->target;
  if (!PtInRect(&target.item_rect, cursor_))
  {
    return; // 解決中にカーソルが項目の外へ出た (次の要求が出る)
  }
  if (target_ && core::SamePath(target_->path, target.path))
  {
    target_->item_rect = target.item_rect;
    ShowOverlay();
    return;
  }

  ClearTarget();
  target_ = std::move(target);
  if (target_->file)
  {
    // ファイルはメタデータを取得済みなので、走査せずにすぐ表示する
    ShowOverlay();
    return;
  }
  if (target_->cache_key)
  {
    if (auto cached = cache_.Find(*target_->cache_key))
    {
      stats_ = *cached;
      ShowOverlay();
      return;
    }
  }
  StartScan();
  ShowOverlay();
}

void App::OnScanUpdate(uint32_t job_id)
{
  if (!scan_ || scan_->id() != job_id)
  {
    return;
  }

  stats_ = scan_->Snapshot();
  if (scan_->IsFinished())
  {
    scanning_ = false;
    if (!scan_->IsCancelled() && target_ && target_->cache_key)
    {
      cache_.Store(*target_->cache_key, stats_);
    }
    scan_.reset();
  }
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

  HMENU menu = CreatePopupMenu();
  AppendMenuW(menu, MF_STRING, kMenuExit, L"HoverSize を終了(&X)");
  POINT pt{};
  GetCursorPos(&pt);
  // メニュー外のクリックで閉じるには、表示前に前面化が必要
  SetForegroundWindow(hwnd_);
  const UINT command = TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY, pt.x, pt.y, 0, hwnd_, nullptr);
  PostMessageW(hwnd_, WM_NULL, 0, 0);
  DestroyMenu(menu);
  if (command == kMenuExit)
  {
    DestroyWindow(hwnd_);
  }
}

void App::StartScan()
{
  scanning_ = true;
  stats_ = {};
  scan_ = std::make_unique<core::ScanJob>(scan_pool_, target_->path, ++scan_seq_, hwnd_, WM_APP_SCAN_UPDATE);
}

void App::ClearTarget()
{
  // 破棄で停止を要求する (走査スレッドの終了は待たない)
  scan_.reset();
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
  overlay_->Show(BuildContent(), cursor_);
  tooltip_suppressor_.Start(target_->explorer_window);
}

ui::OverlayContent App::BuildContent() const
{
  ui::OverlayContent content;
  content.title = target_ ? target_->display_name : std::wstring();
  content.file = target_ ? target_->file : std::nullopt;
  content.stats = stats_;
  content.scanning = scanning_;
  return content;
}

void App::AddTrayIcon()
{
  NOTIFYICONDATAW data{};
  data.cbSize = sizeof(data);
  data.hWnd = hwnd_;
  data.uID = kTrayIconId;
  data.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
  data.uCallbackMessage = WM_APP_TRAY;
  data.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
  wcscpy_s(data.szTip, L"HoverSize");
  Shell_NotifyIconW(NIM_ADD, &data);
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
