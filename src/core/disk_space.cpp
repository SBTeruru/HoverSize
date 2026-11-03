#include "core/disk_space.hpp"

#include "core/path_util.hpp"

#include <windows.h>

#include <vector>

namespace hoversize::core
{

std::optional<std::wstring> VolumeRootOf(const std::wstring& path)
{
  // 結果は path より長くならない (末尾の「\」の分だけ余裕を持たせる)
  std::vector<wchar_t> root(path.size() + 2);
  if (!GetVolumePathNameW(path.c_str(), root.data(), static_cast<DWORD>(root.size())))
  {
    return std::nullopt;
  }
  return JoinPath(root.data(), L"");
}

std::optional<VolumeUsage> QueryVolumeUsage(const std::wstring& volume_root)
{
  // lpFreeBytesAvailableToCaller はクォータの影響を受けるので、ボリューム全体の空き (lpTotalNumberOfFreeBytes) を使う
  ULARGE_INTEGER available{};
  ULARGE_INTEGER total{};
  ULARGE_INTEGER total_free{};
  if (!GetDiskFreeSpaceExW(volume_root.c_str(), &available, &total, &total_free) || total.QuadPart == 0)
  {
    return std::nullopt;
  }
  VolumeUsage usage;
  usage.total_bytes = total.QuadPart;
  usage.free_bytes = total_free.QuadPart < total.QuadPart ? total_free.QuadPart : total.QuadPart;
  usage.used_bytes = usage.total_bytes - usage.free_bytes;
  return usage;
}

} // namespace hoversize::core
