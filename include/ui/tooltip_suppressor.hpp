#pragma once

#include <windows.h>

#include <vector>

namespace hoversize::ui
{

// HoverSize の表示中、そのエクスプローラーウィンドウの標準ツールチップ (tooltips_class32) を画面外へ移し、二重表示を防ぐ。
// 表示された直後には位置だけを変え、表示状態 (表示・非表示・有効・無効) には触れない。
// HoverSize を消すときに、画面外で表示されたままのものだけ閉じる。
// 表示中だけ WinEvent フックを張るので、非表示中はイベントを一切受け取らない。
// UI スレッド (メッセージループのあるスレッド) からのみ使い、同時に 1 つだけ Start できる。
class TooltipSuppressor
{
public:
  TooltipSuppressor() = default;
  ~TooltipSuppressor();

  TooltipSuppressor(const TooltipSuppressor&) = delete;
  TooltipSuppressor& operator=(const TooltipSuppressor&) = delete;

  // explorer_window (トップレベルの CabinetWClass) が表示中・今後表示するツールチップを、Stop() まで画面外へ移す
  void Start(HWND explorer_window);
  void Stop();

private:
  static void CALLBACK OnWinEvent(HWINEVENTHOOK hook, DWORD event, HWND hwnd, LONG object_id, LONG child_id, DWORD thread_id, DWORD time);
  static BOOL CALLBACK OnEnumWindow(HWND hwnd, LPARAM self);

  // explorer_window_ の表示中のツールチップなら画面外へ移して記録する
  void Suppress(HWND tooltip);

  static TooltipSuppressor* active_;

  HWINEVENTHOOK hook_ = nullptr;
  HWND explorer_window_ = nullptr;
  std::vector<HWND> moved_; // 画面外へ移したツールチップ
};

// エクスプローラーが標準のツールチップ (情報ヒント) を表示したことを、notify_hwnd へ notify_message (wParam = ツールチップを
// 出したトップレベルウィンドウ) で知らせる。エクスプローラーは、カーソルが同じ項目の上にいれば動いていてもツールチップを出す
// (実測: 詳細表示の行をゆっくりなぞると出る) ので、それを「項目にホバーしている」合図として使う。
// 監視するのはエクスプローラーのプロセスだけ (WinEvent フックをプロセスごとに張る)。UI スレッドからのみ使う
class TooltipWatcher
{
public:
  TooltipWatcher(HWND notify_hwnd, UINT notify_message);
  ~TooltipWatcher();

  TooltipWatcher(const TooltipWatcher&) = delete;
  TooltipWatcher& operator=(const TooltipWatcher&) = delete;

  // window のプロセスも監視する (デスクトップのプロセスに加えて、別プロセスで開いたフォルダーウィンドウ)
  void Watch(HWND window);
  // フックを張り直す (Explorer の再起動でプロセスが変わったとき)
  void Reset();

private:
  static void CALLBACK OnWinEvent(HWINEVENTHOOK hook, DWORD event, HWND hwnd, LONG object_id, LONG child_id, DWORD thread_id, DWORD time);

  struct ProcessHook
  {
    DWORD process_id;
    HWINEVENTHOOK hook;
  };

  static TooltipWatcher* instance_;

  HWND notify_hwnd_;
  UINT notify_message_;
  std::vector<ProcessHook> hooks_;
};

} // namespace hoversize::ui
