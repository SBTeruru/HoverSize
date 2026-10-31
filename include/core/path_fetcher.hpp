#pragma once

#include "core/cache_manager.hpp"

#include <windows.h>

#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <thread>

namespace hoversize::core
{

// カーソル下のエクスプローラー項目 (フォルダー) を解決した結果
struct HoverTarget
{
  std::wstring path; // フォルダーの物理パス
  std::wstring display_name; // エクスプローラー上の表示名
  RECT item_rect{}; // 項目の画面座標上の矩形 (物理ピクセル)
  HWND explorer_window = nullptr; // 項目を表示しているエクスプローラーのトップレベルウィンドウ
  std::optional<CacheKey> cache_key; // 取得できないファイルシステムでは nullopt
};

struct FetchResult
{
  uint32_t request_id = 0;
  std::optional<HoverTarget> target; // フォルダー以外・対象外のウィンドウなら nullopt
};

// UIA (ElementFromPoint) でカーソル下の項目名を、Shell COM (IShellWindows) で
// 表示中のフォルダーを取得し、結合して物理パスを得る。
// Explorer へのプロセス間呼び出しで UI スレッドを止めないよう、専用の STA スレッドで処理する。
class PathFetcher
{
public:
  // 解決が終わるたびに notify_hwnd へ notify_message を投げる。結果は TakeResult() で受け取る。
  PathFetcher(HWND notify_hwnd, UINT notify_message);

  PathFetcher(const PathFetcher&) = delete;
  PathFetcher& operator=(const PathFetcher&) = delete;

  // 未処理の要求は新しい要求で上書きされる
  void Request(POINT pt, uint32_t request_id);
  std::optional<FetchResult> TakeResult();

private:
  struct PendingRequest
  {
    POINT pt;
    uint32_t request_id;
  };

  void Run(const std::stop_token& stop);

  HWND notify_hwnd_;
  UINT notify_message_;

  std::mutex mutex_;
  std::condition_variable_any cv_;
  std::optional<PendingRequest> pending_;
  std::optional<FetchResult> result_;

  // 最後に宣言する: 破棄時は最初に停止要求と join を行う
  std::jthread worker_;
};

} // namespace hoversize::core
