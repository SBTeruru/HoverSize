#include "core/hover_surface.hpp"

#include "core/file_info.hpp"
#include "core/path_util.hpp"

#include <shlobj_core.h>

#include <algorithm>
#include <array>

namespace hoversize::core
{

namespace
{

bool Contains(std::span<const std::wstring> window_classes, std::wstring_view name)
{
  return std::ranges::find(window_classes, name) != window_classes.end();
}

std::optional<std::wstring> KnownFolderPath(REFKNOWNFOLDERID id)
{
  PWSTR path = nullptr;
  std::optional<std::wstring> result;
  if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &path)))
  {
    result = path;
  }
  CoTaskMemFree(path);
  return result;
}

} // namespace

HoverSurface ClassifySurface(std::span<const std::wstring> window_classes)
{
  if (window_classes.empty())
  {
    return HoverSurface::kNone;
  }
  const std::wstring& top = window_classes.back();
  // シェルのファイル一覧 (IShellView) は、どこに置かれていても SHELLDLL_DefView の下にある
  if (Contains(window_classes, L"SHELLDLL_DefView"))
  {
    if (top == L"CabinetWClass")
    {
      return HoverSurface::kExplorerFileList;
    }
    // Windows 11 24H2 以降はデスクトップのアイコンが Progman の下、それより前は WorkerW の下にある
    if (top == L"Progman" || top == L"WorkerW")
    {
      return HoverSurface::kDesktop;
    }
    if (top == L"#32770")
    {
      return HoverSurface::kFileDialog;
    }
    return HoverSurface::kNone;
  }
  // ダイアログのナビゲーションペインは、ツリーをアプリのプロセスが持っていて外から項目を引けないので対象外
  if (top == L"CabinetWClass" && Contains(window_classes, L"NamespaceTreeControl"))
  {
    return HoverSurface::kExplorerNavigationPane;
  }
  return HoverSurface::kNone;
}

std::optional<std::wstring> ParseAddressBarText(std::wstring_view text)
{
  const size_t separator = text.find(L": ");
  if (separator == std::wstring_view::npos)
  {
    return std::nullopt;
  }
  const std::wstring_view path = text.substr(separator + 2);
  if (path.empty())
  {
    return std::nullopt;
  }
  return std::wstring(path);
}

std::optional<std::wstring> ResolveInFolders(const std::vector<std::wstring>& folders, const std::wstring& display_name)
{
  for (const std::wstring& folder : folders)
  {
    std::wstring candidate = JoinPath(folder, display_name);
    if (GetFileAttributesW(ToExtendedLengthPath(candidate).c_str()) != INVALID_FILE_ATTRIBUTES)
    {
      return candidate;
    }
  }
  for (const std::wstring& folder : folders)
  {
    if (auto file = FindFileByStem(folder, display_name))
    {
      return file;
    }
  }
  return std::nullopt;
}

std::vector<std::wstring> DesktopFolders()
{
  std::vector<std::wstring> folders;
  // OneDrive 等でリダイレクトされていても SHGetKnownFolderPath は実際の場所を返す
  for (const KNOWNFOLDERID* id : std::array{ &FOLDERID_Desktop, &FOLDERID_PublicDesktop })
  {
    if (auto path = KnownFolderPath(*id))
    {
      folders.push_back(std::move(*path));
    }
  }
  return folders;
}

} // namespace hoversize::core
