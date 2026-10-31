#include "core/file_info.hpp"

#include "core/path_util.hpp"

#include <shellapi.h>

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

std::optional<std::wstring> FindFileByStem(const std::wstring& folder, const std::wstring& stem)
{
  WIN32_FIND_DATAW data{};
  HANDLE find = FindFirstFileExW(ToExtendedLengthPath(JoinPath(folder, stem + L".*")).c_str(), FindExInfoBasic, &data, FindExSearchNameMatch, nullptr, 0);
  if (find == INVALID_HANDLE_VALUE)
  {
    return std::nullopt;
  }
  std::optional<std::wstring> found;
  bool ambiguous = false;
  do
  {
    const std::wstring_view name(data.cFileName);
    const size_t dot = name.find_last_of(L'.');
    if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || dot == std::wstring_view::npos || !SamePath(name.substr(0, dot), stem))
    {
      continue;
    }
    if (found)
    {
      ambiguous = true;
      break;
    }
    found = JoinPath(folder, name);
  } while (FindNextFileW(find, &data));
  FindClose(find);
  return ambiguous ? std::nullopt : found;
}

} // namespace hoversize::core
