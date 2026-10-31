#pragma once

#include <windows.h>

namespace hoversize::ui
{

// HoverSize の表示中、エクスプローラー標準のツールチップ (tooltips_class32) を非表示にし続け、二重表示を防ぐ。
// 表示中だけ WinEvent フックを張るので、非表示中はイベントを一切受け取らない。
// UI スレッド (メッセージループのあるスレッド) からのみ使う。
class TooltipSuppressor
{
public:
  TooltipSuppressor() = default;
  ~TooltipSuppressor();

  TooltipSuppressor(const TooltipSuppressor&) = delete;
  TooltipSuppressor& operator=(const TooltipSuppressor&) = delete;

  // process_id のプロセスが表示中・今後表示するツールチップを、Stop() まで非表示にする
  void Start(DWORD process_id);
  void Stop();

private:
  static void CALLBACK OnWinEvent(HWINEVENTHOOK hook, DWORD event, HWND hwnd, LONG object_id, LONG child_id, DWORD thread_id, DWORD time);
  static BOOL CALLBACK OnEnumWindow(HWND hwnd, LPARAM process_id);

  HWINEVENTHOOK hook_ = nullptr;
  DWORD process_id_ = 0;
};

} // namespace hoversize::ui
