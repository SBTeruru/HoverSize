#pragma once

#include <windows.h>

#include <array>
#include <optional>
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

// 末尾の「\」を除いたディレクトリのパス (「C:\」→「C:」、「C:\foo\」→「C:\foo」)
inline std::wstring_view TrimTrailingSeparator(std::wstring_view path)
{
  while (!path.empty() && path.back() == L'\\')
  {
    path.remove_suffix(1);
  }
  return path;
}

// 同じディレクトリか (末尾の「\」の有無と大文字小文字は問わない)
inline bool SameDirectory(std::wstring_view a, std::wstring_view b)
{
  return SamePath(TrimTrailingSeparator(a), TrimTrailingSeparator(b));
}

// 親フォルダーのパス (例: 「C:\foo\bar」→「C:\foo」、「C:\foo」→「C:\」、「\\server\share\dir」→「\\server\share」)。
// ドライブのルート・UNC の共有そのもの・区切りの無いパスなら nullopt
inline std::optional<std::wstring> ParentPath(std::wstring_view path)
{
  path = TrimTrailingSeparator(path);
  const size_t separator = path.find_last_of(L'\\');
  if (separator == std::wstring_view::npos || separator == 0)
  {
    return std::nullopt;
  }
  const std::wstring_view parent = path.substr(0, separator);
  if (parent.size() == 2 && parent[1] == L':')
  {
    return std::wstring(parent) + L'\\';
  }
  // UNC は「\\server\share」より上には辿らない (親が「\\server」なら path は共有そのもの)
  if (path.starts_with(L"\\\\") && parent.find(L'\\', 2) == std::wstring_view::npos)
  {
    return std::nullopt;
  }
  return std::wstring(parent);
}

// システムディレクトリ (通常は C:\Windows\System32) にある name のフルパス。取得できなければ空。
// 名前だけで起動するとカレントディレクトリや PATH 上の同名の exe を拾うおそれがあるので、システムの exe はこれで起動する
inline std::wstring SystemDirectoryPath(std::wstring_view name)
{
  std::array<wchar_t, MAX_PATH> buffer{};
  const UINT length = GetSystemDirectoryW(buffer.data(), static_cast<UINT>(buffer.size()));
  if (length == 0 || length >= buffer.size())
  {
    return {};
  }
  return JoinPath(std::wstring_view(buffer.data(), length), name);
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
