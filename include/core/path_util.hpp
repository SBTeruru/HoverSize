#pragma once

#include <windows.h>

#include <string>
#include <string_view>

namespace hoversize::core
{

// MAX_PATH を超えるパスも扱えるよう \\?\ 形式へ変換する
inline std::wstring ToExtendedLengthPath(std::wstring_view path)
{
  if (path.starts_with(L"\\\\?\\"))
  {
    return std::wstring(path);
  }
  if (path.starts_with(L"\\\\"))
  {
    return L"\\\\?\\UNC\\" + std::wstring(path.substr(2));
  }
  return L"\\\\?\\" + std::wstring(path);
}

inline std::wstring JoinPath(std::wstring_view dir, std::wstring_view name)
{
  std::wstring joined(dir);
  if (!joined.empty() && joined.back() != L'\\')
  {
    joined += L'\\';
  }
  joined += name;
  return joined;
}

// NTFS の名前比較に合わせ、大文字小文字を区別せずに比較する
inline bool SamePath(std::wstring_view a, std::wstring_view b)
{
  return CompareStringOrdinal(a.data(), static_cast<int>(a.size()), b.data(), static_cast<int>(b.size()), TRUE) == CSTR_EQUAL;
}

// ネットワーク上のパスか (UNC パス、またはネットワークドライブに割り当てたドライブ文字)。
// GetDriveTypeW はマウントマネージャーに問い合わせるだけで、ネットワーク I/O は起きない
inline bool IsNetworkPath(std::wstring_view path)
{
  if (path.starts_with(L"\\\\") && !path.starts_with(L"\\\\?\\"))
  {
    return true;
  }
  if (path.size() >= 2 && path[1] == L':')
  {
    const std::wstring root{ path[0], L':', L'\\' };
    return GetDriveTypeW(root.c_str()) == DRIVE_REMOTE;
  }
  return false;
}

} // namespace hoversize::core
