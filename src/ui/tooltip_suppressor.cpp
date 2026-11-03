#include "ui/tooltip_suppressor.hpp"

#include <commctrl.h>

#include <algorithm>
#include <array>

namespace hoversize::ui
{

namespace
{

// どのモニター配置でも画面外になる座標
constexpr int kOffscreen = -32000;

bool IsTooltipWindow(HWND hwnd)
{
  std::array<wchar_t, 32> class_name{};
  return GetClassNameW(hwnd, class_name.data(), static_cast<int>(class_name.size())) > 0 && wcscmp(class_name.data(), TOOLTIPS_CLASSW) == 0;
}

} // namespace

TooltipSuppressor* TooltipSuppressor::active_ = nullptr;

TooltipSuppressor::~TooltipSuppressor()
{
  Stop();
}

void TooltipSuppressor::Start(HWND explorer_window)
{
  if (!explorer_window)
  {
    return;
  }
  if (hook_ && explorer_window_ == explorer_window)
  {
    return;
  }
  Stop();

  DWORD process_id = 0;
  GetWindowThreadProcessId(explorer_window, &process_id);
  explorer_window_ = explorer_window;
  active_ = this;
  // 対象プロセスのイベントだけを受け取る
  hook_ = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_SHOW, nullptr, OnWinEvent, process_id, 0, WINEVENT_OUTOFCONTEXT);
  // HoverSize より先に表示されていたもの
  EnumWindows(OnEnumWindow, reinterpret_cast<LPARAM>(this));
}

void TooltipSuppressor::Stop()
{
  if (hook_)
  {
    UnhookWinEvent(hook_);
    hook_ = nullptr;
  }
  // 画面外で表示されたままのものは閉じる。残しておくと、次の項目へ移ったときに
  // Explorer が画面外のまま使い続け、標準ツールチップが出ないことがあった (実測で 3 回中 1 回)。
  // この時点ではフェードインは終わっているので、閉じても残像は出ない
  for (HWND tooltip : moved_)
  {
    if (IsWindow(tooltip) && IsWindowVisible(tooltip))
    {
      PostMessageW(tooltip, TTM_POP, 0, 0);
    }
  }
  moved_.clear();
  explorer_window_ = nullptr;
  if (active_ == this)
  {
    active_ = nullptr;
  }
}

void TooltipSuppressor::Suppress(HWND tooltip)
{
  if (!IsWindowVisible(tooltip) || !IsTooltipWindow(tooltip) || GetAncestor(GetWindow(tooltip, GW_OWNER), GA_ROOT) != explorer_window_)
  {
    return;
  }
  // 表示された直後に表示状態を変える (TTM_POP / TTM_ACTIVATE / ShowWindow) と、フェードイン途中の残像が画面に残ったり、
  // 以降のツールチップが出なくなったりした (実測)。ここでは位置だけ変える。
  // 次に表示されるときは Explorer が位置を設定し直す。相手が応答しなくても待たないよう非同期で動かす
  SetWindowPos(tooltip, nullptr, kOffscreen, kOffscreen, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
  if (std::ranges::find(moved_, tooltip) == moved_.end())
  {
    moved_.push_back(tooltip);
  }
}

void CALLBACK TooltipSuppressor::OnWinEvent(HWINEVENTHOOK, DWORD, HWND hwnd, LONG object_id, LONG child_id, DWORD, DWORD)
{
  if (active_ && hwnd && object_id == OBJID_WINDOW && child_id == CHILDID_SELF)
  {
    active_->Suppress(hwnd);
  }
}

BOOL CALLBACK TooltipSuppressor::OnEnumWindow(HWND hwnd, LPARAM self)
{
  reinterpret_cast<TooltipSuppressor*>(self)->Suppress(hwnd);
  return TRUE;
}

TooltipWatcher* TooltipWatcher::instance_ = nullptr;

TooltipWatcher::TooltipWatcher(HWND notify_hwnd, UINT notify_message)
  : notify_hwnd_(notify_hwnd)
  , notify_message_(notify_message)
{
  instance_ = this;
  Reset();
}

TooltipWatcher::~TooltipWatcher()
{
  for (const ProcessHook& entry : hooks_)
  {
    UnhookWinEvent(entry.hook);
  }
  if (instance_ == this)
  {
    instance_ = nullptr;
  }
}

void TooltipWatcher::Watch(HWND window)
{
  DWORD process_id = 0;
  if (!window || !GetWindowThreadProcessId(window, &process_id) || process_id == 0 || std::ranges::any_of(hooks_, [process_id](const ProcessHook& entry) { return entry.process_id == process_id; }))
  {
    return;
  }
  // 対象プロセスで何かが表示されたときだけ呼ばれる (待機中は呼ばれない)
  if (HWINEVENTHOOK hook = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_SHOW, nullptr, OnWinEvent, process_id, 0, WINEVENT_OUTOFCONTEXT))
  {
    hooks_.push_back(ProcessHook{ process_id, hook });
  }
}

void TooltipWatcher::Reset()
{
  for (const ProcessHook& entry : hooks_)
  {
    UnhookWinEvent(entry.hook);
  }
  hooks_.clear();
  // デスクトップとタスクバーを持つエクスプローラーのプロセス (既定では、フォルダーウィンドウも同じプロセス)
  Watch(GetShellWindow());
}

void CALLBACK TooltipWatcher::OnWinEvent(HWINEVENTHOOK, DWORD, HWND hwnd, LONG object_id, LONG child_id, DWORD, DWORD)
{
  if (!instance_ || !hwnd || object_id != OBJID_WINDOW || child_id != CHILDID_SELF || !IsTooltipWindow(hwnd) || !IsWindowVisible(hwnd))
  {
    return;
  }
  // ツールチップを出したトップレベルウィンドウ (エクスプローラーのウィンドウ・デスクトップ)。場所の判定は受け取った側で行う
  HWND root = GetAncestor(GetWindow(hwnd, GW_OWNER), GA_ROOT);
  if (root)
  {
    PostMessageW(instance_->notify_hwnd_, instance_->notify_message_, reinterpret_cast<WPARAM>(root), 0);
  }
}

} // namespace hoversize::ui
