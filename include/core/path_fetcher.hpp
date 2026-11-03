#pragma once

#include "core/cache_manager.hpp"
#include "core/disk_space.hpp"
#include "core/file_info.hpp"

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

// カーソル下のエクスプローラー項目 (フォルダーまたはファイル) を解決した結果
struct HoverTarget
{
  std::wstring path; // 物理パス
  std::wstring display_name; // 表示するタイトル (フォルダーはエクスプローラー上の表示名、ファイルは拡張子付きのファイル名)
  RECT item_rect{}; // 項目の画面座標上の矩形 (物理ピクセル)
  HWND explorer_window = nullptr; // 項目を表示しているトップレベルウィンドウ (エクスプローラー・デスクトップ・ダイアログ)
  bool on_network = false; // ネットワークドライブ上にある
  bool is_folder_link = false; // フォルダーへのリンク (シンボリックリンク・ジャンクション)。走査はリンク先に対して行う
  std::optional<CacheKey> cache_key; // フォルダーのみ。取得できないファイルシステムでは nullopt
  std::optional<FileInfo> file; // ファイルのときのメタデータ (フォルダーなら nullopt)

  // 占有率 (%) の分母を求めるための情報 (フォルダーのみ。リンクと、enable_network_drives = false のネットワーク上のフォルダーでは求めない)
  bool is_volume_root = false; // ドライブのルート (C:\ やフォルダーにマウントしたボリュームのルート)
  bool parent_is_volume_root = false; // ルート直下のフォルダー (例: C:\Program Files)
  std::optional<VolumeUsage> volume_usage; // ドライブのルート・ルート直下のフォルダーのときだけ
  std::optional<CacheKey> parent_key; // それ以外のフォルダーの親フォルダー (キャッシュから親の結果を引く)
};

struct FetchResult
{
  uint32_t request_id = 0;
  std::optional<HoverTarget> target; // ファイルシステム外の項目・対象外のウィンドウなら nullopt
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

  // 未処理の要求は新しい要求で上書きされる。
  // enable_network_drives が false なら、ネットワーク上のフォルダーではドライブの容量と親のキーを取得しない (応答の遅いサーバーに問い合わせない)
  void Request(POINT pt, uint32_t request_id, bool enable_network_drives);
  std::optional<FetchResult> TakeResult();

private:
  struct PendingRequest
  {
    POINT pt;
    uint32_t request_id;
    bool enable_network_drives;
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
