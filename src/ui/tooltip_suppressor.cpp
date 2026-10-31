#include "ui/tooltip_suppressor.hpp"

#include <commctrl.h>

#include <array>

namespace hoversize::ui
{

namespace
{

bool IsTooltipWindow(HWND hwnd)
{
  std::array<wchar_t, 32> class_name{};
  return GetClassNameW(hwnd, class_name.data(), static_cast<int>(class_name.size())) > 0 && wcscmp(class_name.data(), TOOLTIPS_CLASSW) == 0;
}

void HideTooltip(HWND hwnd)
{
  // 相手 (Explorer) が応答しなくても UI スレッドが止まらないよう、非同期で送る
  PostMessageW(hwnd, TTM_POP, 0, 0);
}

} // namespace

TooltipSuppressor::~TooltipSuppressor()
{
  Stop();
}

void TooltipSuppressor::Start(DWORD process_id)
{
  if (process_id == 0)
  {
    return;
  }
  if (!hook_ || process_id_ != process_id)
  {
    Stop();
    // 対象プロセスのイベントだけを受け取る
    hook_ = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_SHOW, nullptr, OnWinEvent, process_id, 0, WINEVENT_OUTOFCONTEXT);
    process_id_ = process_id;
  }

  // HoverSize より先に表示されていたものも隠す
  EnumWindows(OnEnumWindow, static_cast<LPARAM>(process_id));
}

void TooltipSuppressor::Stop()
{
  if (hook_)
  {
    UnhookWinEvent(hook_);
    hook_ = nullptr;
  }
  process_id_ = 0;
}

void CALLBACK TooltipSuppressor::OnWinEvent(HWINEVENTHOOK, DWORD, HWND hwnd, LONG object_id, LONG child_id, DWORD, DWORD)
{
  if (object_id == OBJID_WINDOW && child_id == CHILDID_SELF && hwnd && IsTooltipWindow(hwnd))
  {
    HideTooltip(hwnd);
  }
}

BOOL CALLBACK TooltipSuppressor::OnEnumWindow(HWND hwnd, LPARAM process_id)
{
  DWORD owner = 0;
  GetWindowThreadProcessId(hwnd, &owner);
  if (owner == static_cast<DWORD>(process_id) && IsWindowVisible(hwnd) && IsTooltipWindow(hwnd))
  {
    HideTooltip(hwnd);
  }
  return TRUE;
}

} // namespace hoversize::ui
