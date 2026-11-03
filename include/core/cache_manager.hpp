#pragma once

#include "core/scanner.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <list>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace hoversize::core
{

// フォルダーの識別子。パス文字列の正規化 (大文字小文字・8.3 短縮名・UNC 等) を避けるため
// (ボリュームシリアル番号, 128bit FileID) を使う。USN ジャーナルの FileID とも突き合わせられる。
struct CacheKey
{
  uint64_t volume_serial = 0;
  std::array<uint8_t, 16> file_id{};

  bool operator==(const CacheKey&) const = default;
};

struct CacheKeyHash
{
  size_t operator()(const CacheKey& key) const noexcept;
};

// FileID を取得できないファイルシステムでは nullopt (その場合はキャッシュしない)
std::optional<CacheKey> QueryCacheKey(const std::wstring& path);

// キャッシュしてよい結果か。最後まで走査した結果 (is_complete) と、制限時間で打ち切った概算 (timed_out) だけをキャッシュする。
// 停止要求 (ホバーを外した等) で中断した途中の結果はキャッシュしない (次のホバーで最初から走査し直す)
[[nodiscard]] bool IsCacheable(const ScanResult& stats) noexcept;

struct FolderNode
{
  ScanResult stats;
  uint64_t expire_tick = 0; // この GetTickCount64() を過ぎたら期限切れ (32bit tick は 49.7 日で一周するため使わない)
  // USN ジャーナルで変更を追跡している間に走査した結果 (以降の変更はすべて無効化で届くので、残っている限り中身と一致する)
  bool tracked = false;
};

// TTL 付き LRU キャッシュ。UI スレッドからのみ使う (スレッドセーフではない)。
// TTL はエントリごとに指定できる (USN ジャーナルで変更を追跡しているボリュームは長く、そうでなければ短くする)。
class CacheManager
{
public:
  // default_ttl は TTL を指定しない Store() で使う
  CacheManager(size_t capacity, std::chrono::milliseconds default_ttl);

  // キャッシュ内の結果を指すポインターを返す (コピーしない)。無い・期限切れ (エントリを削除する) なら nullptr。
  // ポインターは、次にキャッシュを変更する操作 (Find・Store・Invalidate・InvalidateVolume・PurgeExpired) までしか有効でない。
  // それより長く使う場合は呼び出し側でコピーする
  [[nodiscard]] const ScanResult* Find(const CacheKey& key);
  // Find と同じだが、LRU の順序を変えず、期限切れのエントリも消さない (nullptr を返すだけ)。
  // 占有率の分母として親フォルダーの結果を参照するときに使う (参照しただけで親を追い出されにくくしない)。
  // ポインターの有効期間は Find と同じ
  [[nodiscard]] const ScanResult* Peek(const CacheKey& key) const;
  // IsCacheable() でない結果は保存せず false を返す
  bool Store(const CacheKey& key, const ScanResult& stats);
  // tracked: 変更を追跡している間に走査した結果か (TrackedResults で親の走査に使ってよいか)
  bool Store(const CacheKey& key, const ScanResult& stats, std::chrono::milliseconds ttl, bool tracked = false);

  // ボリューム上の、変更を追跡している間に最後まで読んだ結果の写し (FileID の昇順。期限切れ・制限時間で打ち切った概算は含めない)。
  // 親フォルダーの走査で、子フォルダーの配下を読まずに済ませるために使う (ScanOptions::known_children)
  [[nodiscard]] std::vector<KnownFolder> TrackedResults(uint64_t volume_serial) const;

  // 変更のあったフォルダーのエントリを消す (無ければ何もしない)
  void Invalidate(const CacheKey& key);
  // ボリューム上のエントリをすべて消す (変更の記録が欠けて、どこが変わったか分からないとき)
  void InvalidateVolume(uint64_t volume_serial);
  // 期限切れのエントリをすべて消し、消した数を返す
  size_t PurgeExpired();
  // すべてのエントリを消す (トレイメニューの「キャッシュをクリア」)
  void Clear() noexcept;
  [[nodiscard]] bool HasVolume(uint64_t volume_serial) const;

  [[nodiscard]] size_t size() const noexcept
  {
    return lru_.size();
  }

private:
  struct Entry
  {
    CacheKey key;
    FolderNode node;
  };

  template <typename Predicate>
  size_t EraseIf(Predicate predicate);

  size_t capacity_;
  uint64_t default_ttl_ms_;
  std::list<Entry> lru_; // 先頭が最も最近使ったもの
  std::unordered_map<CacheKey, std::list<Entry>::iterator, CacheKeyHash> index_;
};

} // namespace hoversize::core
