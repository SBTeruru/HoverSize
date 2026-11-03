#include "core/file_info.hpp"

#include "core/path_util.hpp"

#include <shellapi.h>

#include <array>
#include <string_view>

namespace hoversize::core
{

std::optional<FileInfo> QueryFileInfo(const std::wstring& path)
{
  // FILE_FLAG_OPEN_REPARSE_POINT: シンボリックリンクは辿らず、クラウドファイルのプレースホルダーもそのまま開く
  // (フォルダー走査でもリンクは辿らず、ディレクトリエントリの値を数えるのと揃える)
  HANDLE file = CreateFileW(ToExtendedLengthPath(path).c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
  if (file == INVALID_HANDLE_VALUE)
  {
    return std::nullopt;
  }

  FILE_STANDARD_INFO standard{};
  FILE_BASIC_INFO basic{};
  const BOOL ok = GetFileInformationByHandleEx(file, FileStandardInfo, &standard, sizeof(standard)) && GetFileInformationByHandleEx(file, FileBasicInfo, &basic, sizeof(basic));
  CloseHandle(file);
  if (!ok || standard.Directory)
  {
    return std::nullopt;
  }

  FileInfo info;
  info.size = static_cast<uint64_t>(standard.EndOfFile.QuadPart);
  info.allocated_bytes = static_cast<uint64_t>(standard.AllocationSize.QuadPart);
  info.last_write_time.dwLowDateTime = basic.LastWriteTime.LowPart;
  info.last_write_time.dwHighDateTime = static_cast<DWORD>(basic.LastWriteTime.HighPart);

  const size_t separator = path.find_last_of(L"\\/");
  const size_t dot = path.find_last_of(L'.');
  if (dot != std::wstring::npos && (separator == std::wstring::npos || dot > separator))
  {
    info.extension = path.substr(dot);
  }

  // SHGFI_USEFILEATTRIBUTES: 拡張子だけから種類名を引く (ファイルを開かない)
  SHFILEINFOW shell_info{};
  if (SHGetFileInfoW(path.c_str(), FILE_ATTRIBUTE_NORMAL, &shell_info, sizeof(shell_info), SHGFI_TYPENAME | SHGFI_USEFILEATTRIBUTES))
  {
    info.type_name = shell_info.szTypeName;
  }
  return info;
}

std::vector<std::wstring> FindFilesByStem(const std::wstring& folder, const std::wstring& stem)
{
  std::vector<std::wstring> found;
  WIN32_FIND_DATAW data{};
  HANDLE find = FindFirstFileExW(ToExtendedLengthPath(JoinPath(folder, stem + L".*")).c_str(), FindExInfoBasic, &data, FindExSearchNameMatch, nullptr, 0);
  if (find == INVALID_HANDLE_VALUE)
  {
    return found;
  }
  do
  {
    const std::wstring_view name(data.cFileName);
    const size_t dot = name.find_last_of(L'.');
    if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || dot == std::wstring_view::npos || !SamePath(name.substr(0, dot), stem))
    {
      continue;
    }
    found.push_back(JoinPath(folder, name));
  } while (FindNextFileW(find, &data));
  FindClose(find);
  return found;
}

std::wstring ShellTypeName(const std::wstring& path)
{
  const DWORD attributes = GetFileAttributesW(ToExtendedLengthPath(path).c_str());
  if (attributes == INVALID_FILE_ATTRIBUTES)
  {
    return {};
  }
  // SHGFI_USEFILEATTRIBUTES: 属性と拡張子だけから種類名を引く (ファイルを開かない)
  SHFILEINFOW shell_info{};
  const DWORD kind = (attributes & FILE_ATTRIBUTE_DIRECTORY) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
  if (!SHGetFileInfoW(path.c_str(), kind, &shell_info, sizeof(shell_info), SHGFI_TYPENAME | SHGFI_USEFILEATTRIBUTES))
  {
    return {};
  }
  return shell_info.szTypeName;
}

bool IsFolderLink(const std::wstring& path)
{
  const std::wstring extended = ToExtendedLengthPath(path);
  const DWORD attributes = GetFileAttributesW(extended.c_str());
  if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY) || !(attributes & FILE_ATTRIBUTE_REPARSE_POINT))
  {
    return false;
  }

  // リンク先ではなくリパースポイント自体を開いて、タグを読む
  HANDLE handle = CreateFileW(extended.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
  if (handle == INVALID_HANDLE_VALUE)
  {
    return false;
  }
  FILE_ATTRIBUTE_TAG_INFO tag{};
  const BOOL ok = GetFileInformationByHandleEx(handle, FileAttributeTagInfo, &tag, sizeof(tag));
  CloseHandle(handle);
  if (!ok)
  {
    return false;
  }
  if (tag.ReparseTag == IO_REPARSE_TAG_SYMLINK)
  {
    return true;
  }
  if (tag.ReparseTag != IO_REPARSE_TAG_MOUNT_POINT)
  {
    return false;
  }
  // ジャンクションとボリュームのマウントポイントは同じタグ。ボリューム名を引けるのはマウントポイントだけ
  std::array<wchar_t, MAX_PATH> volume{};
  return !GetVolumeNameForVolumeMountPointW(JoinPath(path, L"").c_str(), volume.data(), static_cast<DWORD>(volume.size()));
}

std::wstring ShellDisplayName(const std::wstring& path)
{
  SHFILEINFOW shell_info{};
  if (!SHGetFileInfoW(path.c_str(), 0, &shell_info, sizeof(shell_info), SHGFI_DISPLAYNAME))
  {
    return {};
  }
  return shell_info.szDisplayName;
}

} // namespace hoversize::core
