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

struct FolderNode
{
  ScanResult stats;
  uint64_t stored_tick = 0; // GetTickCount64() (32bit tick は 49.7 日で一周するため使わない)
};

// TTL 付き LRU キャッシュ。UI スレッドからのみ使う (スレッドセーフではない)。
class CacheManager
{
public:
  CacheManager(size_t capacity, std::chrono::milliseconds ttl);

  // 期限切れのエントリは削除して nullopt を返す
  std::optional<ScanResult> Find(const CacheKey& key);
  void Store(const CacheKey& key, const ScanResult& stats);

private:
  struct Entry
  {
    CacheKey key;
    FolderNode node;
  };

  size_t capacity_;
  uint64_t ttl_ms_;
  std::list<Entry> lru_; // 先頭が最も最近使ったもの
  std::unordered_map<CacheKey, std::list<Entry>::iterator, CacheKeyHash> index_;
};

} // namespace hoversize::core
