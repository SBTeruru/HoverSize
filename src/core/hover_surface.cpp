#include "core/hover_surface.hpp"

#include "core/file_info.hpp"
#include "core/path_util.hpp"

#include <shlobj_core.h>

#include <algorithm>
#include <array>
#include <iterator>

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

std::vector<std::wstring> FindCandidates(const std::vector<std::wstring>& folders, const std::wstring& display_name)
{
  for (const std::wstring& folder : folders)
  {
    std::vector<std::wstring> candidates;
    std::wstring exact = JoinPath(folder, display_name);
    if (GetFileAttributesW(ToExtendedLengthPath(exact).c_str()) != INVALID_FILE_ATTRIBUTES)
    {
      candidates.push_back(std::move(exact));
    }
    std::vector<std::wstring> files = FindFilesByStem(folder, display_name);
    candidates.insert(candidates.end(), std::make_move_iterator(files.begin()), std::make_move_iterator(files.end()));
    if (!candidates.empty())
    {
      return candidates;
    }
  }
  return {};
}

std::optional<std::wstring> PickCandidate(std::span<const std::wstring> candidates, const std::wstring& display_name, const std::optional<std::wstring>& type_name)
{
  if (candidates.size() == 1)
  {
    return candidates.front();
  }

  // 拡張子を表示する設定なら「note.txt」は note.txt だけに当たり、note.txt.bak (表示名「note.txt.bak」) は外れる
  std::vector<std::wstring> shown;
  for (const std::wstring& candidate : candidates)
  {
    if (ShellDisplayName(candidate) == display_name)
    {
      shown.push_back(candidate);
    }
  }
  if (shown.size() == 1)
  {
    return shown.front();
  }
  // 表示名を取れなかった場合も、すべての候補から種類で選ぶ
  const std::span<const std::wstring> remaining = shown.empty() ? candidates : std::span<const std::wstring>(shown);
  if (remaining.size() < 2 || !type_name)
  {
    return std::nullopt;
  }

  std::optional<std::wstring> found;
  for (const std::wstring& candidate : remaining)
  {
    if (ShellTypeName(candidate) == *type_name)
    {
      if (found)
      {
        return std::nullopt;
      }
      found = candidate;
    }
  }
  return found;
}

std::optional<int> ParseViewIndex(std::wstring_view automation_id)
{
  // 先頭の 0 は付かない。int に収まる桁数まで
  if (automation_id.empty() || automation_id.size() > 9 || !std::ranges::all_of(automation_id, [](wchar_t c) { return c >= L'0' && c <= L'9'; }))
  {
    return std::nullopt;
  }
  int index = 0;
  for (const wchar_t c : automation_id)
  {
    index = index * 10 + (c - L'0');
  }
  return index;
}

std::optional<int> ParseItemStatusIndex(std::wstring_view item_status, int item_count)
{
  std::vector<int> numbers;
  for (size_t i = 0; i < item_status.size();)
  {
    if (item_status[i] < L'0' || item_status[i] > L'9')
    {
      ++i;
      continue;
    }
    const size_t begin = i;
    while (i < item_status.size() && item_status[i] >= L'0' && item_status[i] <= L'9')
    {
      ++i;
    }
    auto number = ParseViewIndex(item_status.substr(begin, i - begin));
    if (!number)
    {
      return std::nullopt;
    }
    numbers.push_back(*number);
  }
  if (numbers.size() != 2 || item_count <= 0)
  {
    return std::nullopt;
  }

  // 「項目 N / M」「Item N of M」のどちらの順でも、総数と一致しない方が N
  int position = 0;
  if (numbers[1] == item_count)
  {
    position = numbers[0];
  }
  else if (numbers[0] == item_count)
  {
    position = numbers[1];
  }
  else
  {
    return std::nullopt;
  }
  if (position < 1 || position > item_count)
  {
    return std::nullopt;
  }
  return position - 1;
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
