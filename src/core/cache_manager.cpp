#include "core/cache_manager.hpp"

#include "core/path_util.hpp"

#include <windows.h>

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

CacheManager::CacheManager(size_t capacity, std::chrono::milliseconds ttl)
  : capacity_(capacity)
  , ttl_ms_(static_cast<uint64_t>(ttl.count()))
{
}

std::optional<ScanResult> CacheManager::Find(const CacheKey& key)
{
  const auto found = index_.find(key);
  if (found == index_.end())
  {
    return std::nullopt;
  }

  const auto entry = found->second;
  if (GetTickCount64() - entry->node.stored_tick > ttl_ms_)
  {
    lru_.erase(entry);
    index_.erase(found);
    return std::nullopt;
  }

  lru_.splice(lru_.begin(), lru_, entry);
  return entry->node.stats;
}

void CacheManager::Store(const CacheKey& key, const ScanResult& stats)
{
  const FolderNode node{ stats, GetTickCount64() };
  if (const auto found = index_.find(key); found != index_.end())
  {
    found->second->node = node;
    lru_.splice(lru_.begin(), lru_, found->second);
    return;
  }

  lru_.push_front(Entry{ key, node });
  index_.emplace(key, lru_.begin());
  if (lru_.size() > capacity_)
  {
    index_.erase(lru_.back().key);
    lru_.pop_back();
  }
}

} // namespace hoversize::core
