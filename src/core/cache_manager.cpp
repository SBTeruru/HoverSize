#include "core/cache_manager.hpp"

#include "core/path_util.hpp"

#include <algorithm>
#include <cstring>

namespace hoversize::core
{

size_t CacheKeyHash::operator()(const CacheKey& key) const noexcept
{
  uint64_t lo = 0;
  uint64_t hi = 0;
  std::memcpy(&lo, key.file_id.data(), sizeof(lo));
  std::memcpy(&hi, key.file_id.data() + sizeof(lo), sizeof(hi));
  uint64_t h = key.volume_serial * 0x9E3779B97F4A7C15ULL;
  h ^= lo + 0xC2B2AE3D27D4EB4FULL + (h << 6) + (h >> 2);
  h ^= hi + 0x165667B19E3779F9ULL + (h << 6) + (h >> 2);
  return static_cast<size_t>(h);
}

std::optional<CacheKey> QueryCacheKey(const std::wstring& path)
{
  // FILE_READ_ATTRIBUTES のみで開くため、中身を読めないフォルダーでも取得できる
  HANDLE handle = CreateFileW(ToExtendedLengthPath(path).c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
  if (handle == INVALID_HANDLE_VALUE)
  {
    return std::nullopt;
  }

  FILE_ID_INFO info{};
  const BOOL ok = GetFileInformationByHandleEx(handle, FileIdInfo, &info, sizeof(info));
  CloseHandle(handle);
  if (!ok)
  {
    return std::nullopt;
  }

  CacheKey key;
  key.volume_serial = info.VolumeSerialNumber;
  static_assert(sizeof(info.FileId.Identifier) == sizeof(key.file_id));
  std::memcpy(key.file_id.data(), info.FileId.Identifier, sizeof(key.file_id));
  return key;
}

bool IsCacheable(const ScanResult& stats) noexcept
{
  return stats.is_complete || stats.timed_out;
}

CacheManager::CacheManager(size_t capacity, std::chrono::milliseconds default_ttl)
  : capacity_(capacity)
  , default_ttl_ms_(static_cast<uint64_t>(default_ttl.count()))
{
}

const ScanResult* CacheManager::Find(const CacheKey& key)
{
  const auto found = index_.find(key);
  if (found == index_.end())
  {
    return nullptr;
  }

  const auto entry = found->second;
  if (GetTickCount64() > entry->node.expire_tick)
  {
    lru_.erase(entry);
    index_.erase(found);
    return nullptr;
  }

  // splice はノードを付け替えるだけなので、要素のアドレスは変わらない
  lru_.splice(lru_.begin(), lru_, entry);
  return &entry->node.stats;
}

const ScanResult* CacheManager::Peek(const CacheKey& key) const
{
  const auto found = index_.find(key);
  if (found == index_.end() || GetTickCount64() > found->second->node.expire_tick)
  {
    return nullptr;
  }
  return &found->second->node.stats;
}

bool CacheManager::Store(const CacheKey& key, const ScanResult& stats)
{
  return Store(key, stats, std::chrono::milliseconds(default_ttl_ms_));
}

bool CacheManager::Store(const CacheKey& key, const ScanResult& stats, std::chrono::milliseconds ttl, bool tracked)
{
  if (!IsCacheable(stats))
  {
    return false;
  }
  const FolderNode node{ stats, GetTickCount64() + static_cast<uint64_t>(ttl.count()), tracked };
  if (const auto found = index_.find(key); found != index_.end())
  {
    found->second->node = node;
    lru_.splice(lru_.begin(), lru_, found->second);
    return true;
  }

  lru_.push_front(Entry{ key, node });
  index_.emplace(key, lru_.begin());
  if (lru_.size() > capacity_)
  {
    index_.erase(lru_.back().key);
    lru_.pop_back();
  }
  return true;
}

template <typename Predicate>
size_t CacheManager::EraseIf(Predicate predicate)
{
  size_t erased = 0;
  for (auto it = lru_.begin(); it != lru_.end();)
  {
    if (predicate(*it))
    {
      index_.erase(it->key);
      it = lru_.erase(it);
      ++erased;
    }
    else
    {
      ++it;
    }
  }
  return erased;
}

void CacheManager::Invalidate(const CacheKey& key)
{
  if (const auto found = index_.find(key); found != index_.end())
  {
    lru_.erase(found->second);
    index_.erase(found);
  }
}

void CacheManager::InvalidateVolume(uint64_t volume_serial)
{
  EraseIf([volume_serial](const Entry& entry)
  {
    return entry.key.volume_serial == volume_serial;
  });
}

size_t CacheManager::PurgeExpired()
{
  const uint64_t now = GetTickCount64();
  return EraseIf([now](const Entry& entry)
  {
    return now > entry.node.expire_tick;
  });
}

void CacheManager::Clear() noexcept
{
  index_.clear();
  lru_.clear();
}

std::vector<KnownFolder> CacheManager::TrackedResults(uint64_t volume_serial) const
{
  const uint64_t now = GetTickCount64();
  std::vector<KnownFolder> results;
  for (const Entry& entry : lru_)
  {
    const FolderNode& node = entry.node;
    if (entry.key.volume_serial != volume_serial || !node.tracked || !node.stats.is_complete || now > node.expire_tick)
    {
      continue;
    }
    results.push_back(KnownFolder{ entry.key.file_id, node.stats.total_bytes, node.stats.allocated_bytes, node.stats.file_count, node.stats.folder_count, node.stats.is_partial });
  }
  std::ranges::sort(results, {}, &KnownFolder::file_id);
  return results;
}

bool CacheManager::HasVolume(uint64_t volume_serial) const
{
  return std::ranges::any_of(lru_, [volume_serial](const Entry& entry)
  {
    return entry.key.volume_serial == volume_serial;
  });
}

} // namespace hoversize::core
