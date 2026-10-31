#pragma once

#include "core/cache_manager.hpp"

#include <windows.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace hoversize::core
{

enum class VolumeWatchState : uint8_t
{
  kNone, // 監視していない
  kStarting, // 監視を始めている途中
  kWatching, // USN ジャーナルで変更を追跡中
  kUnsupported, // USN ジャーナルを使えない (ネットワーク / FAT / ジャーナル無効など)。TTL だけで運用する
};

// 無効にするキャッシュ
struct Invalidations
{
  std::vector<CacheKey> keys; // 変更のあったフォルダーとその祖先フォルダー
  std::vector<uint64_t> volumes; // 変更の記録が欠けたので、ボリューム上のエントリをすべて無効にする
};

// USN ジャーナルでボリュームの変更を追跡し、変更のあったフォルダーとその祖先フォルダーのキャッシュキーを通知する。
//
// * FSCTL_READ_UNPRIVILEGED_USN_JOURNAL を使うので管理者権限は要らない (レコードのファイル名は空になるが FileID は得られる)
// * 祖先は OpenFileById + FSCTL_READ_FILE_USN_DATA で親の FileID をルートまで辿って求める (パス文字列を使わない)
// * ボリュームごとに専用スレッドを持ち、変更が無い間は読み取りでブロックしているので CPU を使わない
//
// Watch / Unwatch / State / WatchingSince は UI スレッドからのみ呼ぶ。TakeInvalidations はどのスレッドからでもよい。
class UsnMonitor
{
public:
  // 無効化するキーが溜まったら notify_hwnd へ notify_message を送る (nullptr なら送らない)。キーは TakeInvalidations() で受け取る
  UsnMonitor(HWND notify_hwnd, UINT notify_message);
  // すべてのボリュームの監視を止める
  ~UsnMonitor();

  UsnMonitor(const UsnMonitor&) = delete;
  UsnMonitor& operator=(const UsnMonitor&) = delete;

  // path を含むボリューム (シリアル番号 volume_serial) の監視を始める。監視中・判定済みなら何もしない。
  // 監視を始められたかどうかは State() で確かめる (判定は監視スレッドで行うので、呼び出し元は待たない)
  void Watch(const std::wstring& path, uint64_t volume_serial);
  void Unwatch(uint64_t volume_serial);

  [[nodiscard]] VolumeWatchState State(uint64_t volume_serial) const;
  // 変更の追跡を始めた時刻 (GetTickCount64)。この時刻より後の変更はすべて通知される。kWatching でなければ nullopt
  [[nodiscard]] std::optional<uint64_t> WatchingSince(uint64_t volume_serial) const;
  // kNone 以外のボリューム
  [[nodiscard]] std::vector<uint64_t> WatchedVolumes() const;

  [[nodiscard]] Invalidations TakeInvalidations();

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace hoversize::core
