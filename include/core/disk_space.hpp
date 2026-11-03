#pragma once

#include <cstdint>
#include <optional>
#include <string>

namespace hoversize::core
{

// ボリュームの容量 (占有率の分母に使う)。どれも割り当て単位で数えた値
struct VolumeUsage
{
  uint64_t total_bytes = 0; // 総容量
  uint64_t free_bytes = 0; // 空き容量 (クォータに関係なくボリューム全体の空き)
  uint64_t used_bytes = 0; // 使用量 (total_bytes - free_bytes)
};

// path を含むボリュームのルート (例: 「C:\」、フォルダーにマウントしたボリュームなら「C:\mnt\data\」、
// UNC なら「\\server\share\」)。末尾は必ず「\」。取得できなければ nullopt
std::optional<std::wstring> VolumeRootOf(const std::wstring& path);

// volume_root (VolumeRootOf の結果) のボリュームの容量。取得できなければ nullopt
std::optional<VolumeUsage> QueryVolumeUsage(const std::wstring& volume_root);

} // namespace hoversize::core
