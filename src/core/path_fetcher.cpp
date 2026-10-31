#include "core/path_fetcher.hpp"

#include "core/path_util.hpp"

#include <exdisp.h>
#include <shlguid.h>
#include <shlobj_core.h>
#include <shobjidl_core.h>
#include <UIAutomation.h>
#include <wrl/client.h>

#include <array>
#include <utility>

using Microsoft::WRL::ComPtr;

namespace hoversize::core
{

namespace
{

// UIA の親方向の探索上限 (詳細表示のセル → 行 (ListItem) は 1〜2 段)
constexpr int kMaxUiaParentDepth = 4;
// Explorer が応答しないときに解決スレッドが固まり続けないようにする
constexpr DWORD kUiaTimeoutMs = 1000;

bool HasClassName(HWND hwnd, const wchar_t* class_name)
{
  std::array<wchar_t, 64> buffer{};
  return GetClassNameW(hwnd, buffer.data(), static_cast<int>(buffer.size())) > 0 && wcscmp(buffer.data(), class_name) == 0;
}

std::wstring TakeBstr(BSTR bstr)
{
  std::wstring text = bstr ? std::wstring(bstr, SysStringLen(bstr)) : std::wstring();
  SysFreeString(bstr);
  return text;
}

std::wstring TakeCoTaskString(PWSTR str)
{
  std::wstring text = str ? std::wstring(str) : std::wstring();
  CoTaskMemFree(str);
  return text;
}

DWORD GetAttributes(const std::wstring& path)
{
  return GetFileAttributesW(ToExtendedLengthPath(path).c_str());
}

struct UiaItem
{
  std::wstring name;
  RECT rect{};
};

// UIA / COM オブジェクトを保持し、解決スレッド上でだけ使う
class Resolver
{
public:
  std::optional<HoverTarget> Resolve(POINT pt);

private:
  bool EnsureUia();
  std::optional<UiaItem> ItemFromPoint(POINT pt);
  std::optional<std::wstring> CurrentFolderPath(HWND root, HWND tab);
  ComPtr<IShellBrowser> FindShellBrowser(HWND root, HWND tab);
  std::optional<std::wstring> ResolveChild(const std::wstring& folder, const std::wstring& name);

  ComPtr<IUIAutomation> uia_;
  ComPtr<IUIAutomationCacheRequest> cache_request_;
  ComPtr<IUIAutomationTreeWalker> walker_;
  ComPtr<IShellWindows> shell_windows_;

  // 直前に一致したウィンドウ / タブの IShellBrowser (IShellWindows の列挙を省く)
  HWND last_root_ = nullptr;
  HWND last_tab_ = nullptr;
  ComPtr<IShellBrowser> last_browser_;
};

std::optional<HoverTarget> Resolver::Resolve(POINT pt)
{
  HWND hit = WindowFromPoint(pt);
  if (!hit)
  {
    return std::nullopt;
  }
  HWND root = GetAncestor(hit, GA_ROOT);
  if (!root || !HasClassName(root, L"CabinetWClass"))
  {
    return std::nullopt;
  }

  // ファイル一覧 (SHELLDLL_DefView 配下) 以外 (ナビゲーションペイン・アドレスバー等) は対象外。
  // Windows 11 のタブ付きエクスプローラーでは、タブごとに ShellTabWindowClass がある。
  bool in_file_list = false;
  HWND tab = nullptr;
  for (HWND hwnd = hit; hwnd && hwnd != root; hwnd = GetParent(hwnd))
  {
    if (HasClassName(hwnd, L"SHELLDLL_DefView"))
    {
      in_file_list = true;
    }
    else if (HasClassName(hwnd, L"ShellTabWindowClass"))
    {
      tab = hwnd;
      break;
    }
  }
  if (!in_file_list)
  {
    return std::nullopt;
  }

  auto item = ItemFromPoint(pt);
  if (!item || item->name.empty())
  {
    return std::nullopt;
  }
  auto folder = CurrentFolderPath(root, tab);
  if (!folder)
  {
    return std::nullopt;
  }
  auto path = ResolveChild(*folder, item->name);
  if (!path)
  {
    return std::nullopt;
  }

  HoverTarget target;
  if (GetAttributes(*path) & FILE_ATTRIBUTE_DIRECTORY)
  {
    target.cache_key = QueryCacheKey(*path);
    target.display_name = std::move(item->name);
  }
  else
  {
    // ファイルはディレクトリ走査をせず、メタデータだけをここで取得する
    target.file = QueryFileInfo(*path);
    if (!target.file)
    {
      return std::nullopt;
    }
    // 拡張子を非表示にしていても、実際のファイル名 (拡張子付き) を表示する
    target.display_name = path->substr(path->find_last_of(L'\\') + 1);
  }
  target.on_network = IsNetworkPath(*path);
  target.path = std::move(*path);
  target.item_rect = item->rect;
  target.explorer_window = root;
  return target;
}

bool Resolver::EnsureUia()
{
  if (uia_)
  {
    return true;
  }

  ComPtr<IUIAutomation> uia;
  if (FAILED(CoCreateInstance(__uuidof(CUIAutomation8), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&uia))) && FAILED(CoCreateInstance(__uuidof(CUIAutomation), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&uia))))
  {
    return false;
  }
  if (ComPtr<IUIAutomation2> uia2; SUCCEEDED(uia.As(&uia2)))
  {
    uia2->put_ConnectionTimeout(kUiaTimeoutMs);
    uia2->put_TransactionTimeout(kUiaTimeoutMs);
  }

  // 1 回の呼び出しで必要なプロパティをまとめて取得し、プロセス間呼び出しの回数を減らす
  ComPtr<IUIAutomationCacheRequest> cache_request;
  ComPtr<IUIAutomationTreeWalker> walker;
  if (FAILED(uia->CreateCacheRequest(&cache_request)) || FAILED(cache_request->AddProperty(UIA_NamePropertyId)) || FAILED(cache_request->AddProperty(UIA_ControlTypePropertyId)) || FAILED(cache_request->AddProperty(UIA_BoundingRectanglePropertyId)) || FAILED(uia->get_ControlViewWalker(&walker)))
  {
    return false;
  }

  uia_ = std::move(uia);
  cache_request_ = std::move(cache_request);
  walker_ = std::move(walker);
  return true;
}

std::optional<UiaItem> Resolver::ItemFromPoint(POINT pt)
{
  if (!EnsureUia())
  {
    return std::nullopt;
  }

  ComPtr<IUIAutomationElement> element;
  if (FAILED(uia_->ElementFromPointBuildCache(pt, cache_request_.Get(), &element)))
  {
    return std::nullopt;
  }

  // 詳細表示ではカーソル下がセル (Text / Edit) になるので、行 (ListItem) まで親を辿る
  for (int depth = 0; element && depth < kMaxUiaParentDepth; ++depth)
  {
    CONTROLTYPEID type = 0;
    if (FAILED(element->get_CachedControlType(&type)))
    {
      return std::nullopt;
    }
    if (type == UIA_ListItemControlTypeId)
    {
      UiaItem item;
      BSTR name = nullptr;
      if (FAILED(element->get_CachedName(&name)) || FAILED(element->get_CachedBoundingRectangle(&item.rect)))
      {
        SysFreeString(name);
        return std::nullopt;
      }
      item.name = TakeBstr(name);
      return item;
    }
    if (type == UIA_ListControlTypeId)
    {
      // 項目の無い余白
      return std::nullopt;
    }

    ComPtr<IUIAutomationElement> parent;
    if (FAILED(walker_->GetParentElementBuildCache(element.Get(), cache_request_.Get(), &parent)))
    {
      return std::nullopt;
    }
    element = std::move(parent);
  }
  return std::nullopt;
}

ComPtr<IShellBrowser> Resolver::FindShellBrowser(HWND root, HWND tab)
{
  for (int attempt = 0; attempt < 2; ++attempt)
  {
    if (!shell_windows_ && FAILED(CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&shell_windows_))))
    {
      return nullptr;
    }

    long count = 0;
    if (FAILED(shell_windows_->get_Count(&count)))
    {
      // Explorer の再起動などで切断された。作り直して 1 回だけ再試行する
      shell_windows_.Reset();
      continue;
    }

    for (long i = 0; i < count; ++i)
    {
      VARIANT index{};
      V_VT(&index) = VT_I4;
      V_I4(&index) = i;
      ComPtr<IDispatch> dispatch;
      if (shell_windows_->Item(index, &dispatch) != S_OK || !dispatch)
      {
        continue;
      }

      // 先にトップレベル HWND だけで絞り込む (呼び出し 1 回で済む)
      ComPtr<IWebBrowser2> browser;
      SHANDLE_PTR browser_hwnd = 0;
      if (FAILED(dispatch.As(&browser)) || FAILED(browser->get_HWND(&browser_hwnd)) || reinterpret_cast<HWND>(browser_hwnd) != root)
      {
        continue;
      }

      ComPtr<IServiceProvider> provider;
      ComPtr<IShellBrowser> shell_browser;
      if (FAILED(dispatch.As(&provider)) || FAILED(provider->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&shell_browser))))
      {
        continue;
      }
      if (tab)
      {
        // タブ付きエクスプローラーでは同じ HWND のエントリが複数あるので、タブのウィンドウで照合する
        HWND tab_hwnd = nullptr;
        if (FAILED(shell_browser->GetWindow(&tab_hwnd)) || tab_hwnd != tab)
        {
          continue;
        }
      }
      return shell_browser;
    }
    return nullptr;
  }
  return nullptr;
}

std::optional<std::wstring> Resolver::CurrentFolderPath(HWND root, HWND tab)
{
  // 前回と同じウィンドウ / タブなら列挙を省く。失敗したら (閉じられた等) 列挙し直す
  for (int attempt = 0; attempt < 2; ++attempt)
  {
    if (!last_browser_ || last_root_ != root || last_tab_ != tab)
    {
      last_browser_ = FindShellBrowser(root, tab);
      last_root_ = root;
      last_tab_ = tab;
      if (!last_browser_)
      {
        return std::nullopt;
      }
      attempt = 1;
    }

    ComPtr<IShellView> view;
    ComPtr<IFolderView> folder_view;
    ComPtr<IPersistFolder2> folder;
    PIDLIST_ABSOLUTE pidl = nullptr;
    if (FAILED(last_browser_->QueryActiveShellView(&view)) || FAILED(view.As(&folder_view)) || FAILED(folder_view->GetFolder(IID_PPV_ARGS(&folder))) || FAILED(folder->GetCurFolder(&pidl)))
    {
      last_browser_.Reset();
      continue;
    }

    // 「PC」「ライブラリ」などファイルシステム外のフォルダーでは失敗する
    std::wstring path(32768, L'\0');
    const BOOL ok = SHGetPathFromIDListEx(pidl, path.data(), static_cast<DWORD>(path.size()), GPFIDL_DEFAULT);
    CoTaskMemFree(pidl);
    if (!ok)
    {
      return std::nullopt;
    }
    path.resize(wcslen(path.c_str()));
    return path;
  }
  return std::nullopt;
}

std::optional<std::wstring> Resolver::ResolveChild(const std::wstring& folder, const std::wstring& name)
{
  // 通常は表示名 = フォルダー名 / ファイル名
  if (std::wstring candidate = JoinPath(folder, name); GetAttributes(candidate) != INVALID_FILE_ATTRIBUTES)
  {
    return candidate;
  }
  // 拡張子を非表示にしている場合のファイル
  if (auto file = FindFileByStem(folder, name))
  {
    return file;
  }

  // desktop.ini による多言語名 (例: 「ドキュメント」) などで表示名と実名が異なる場合は、
  // このプロセス内でフォルダーを列挙して表示名を突き合わせる (Explorer への呼び出しは発生しない)
  ComPtr<IShellItem> parent;
  ComPtr<IEnumShellItems> items;
  if (FAILED(SHCreateItemFromParsingName(folder.c_str(), nullptr, IID_PPV_ARGS(&parent))) || FAILED(parent->BindToHandler(nullptr, BHID_EnumItems, IID_PPV_ARGS(&items))))
  {
    return std::nullopt;
  }

  // 同じ表示名の項目が複数ある (拡張子を非表示にしていて「twin.md」と「twin.txt」が並ぶ等) ときは、
  // どれにホバーしているか決められないので何も返さない
  std::optional<std::wstring> found;
  ComPtr<IShellItem> item;
  while (items->Next(1, &item, nullptr) == S_OK)
  {
    PWSTR display = nullptr;
    if (SUCCEEDED(item->GetDisplayName(SIGDN_PARENTRELATIVE, &display)) && TakeCoTaskString(display) == name)
    {
      PWSTR fs_path = nullptr;
      if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &fs_path)))
      {
        std::wstring path = TakeCoTaskString(fs_path);
        if (GetAttributes(path) != INVALID_FILE_ATTRIBUTES)
        {
          if (found)
          {
            return std::nullopt;
          }
          found = std::move(path);
        }
      }
    }
    item.Reset();
  }
  return found;
}

} // namespace

PathFetcher::PathFetcher(HWND notify_hwnd, UINT notify_message)
  : notify_hwnd_(notify_hwnd)
  , notify_message_(notify_message)
  , worker_([this](const std::stop_token& stop)
  {
    Run(stop);
  })
{
}

void PathFetcher::Request(POINT pt, uint32_t request_id)
{
  {
    std::scoped_lock lock(mutex_);
    pending_ = PendingRequest{ pt, request_id };
  }
  cv_.notify_one();
}

std::optional<FetchResult> PathFetcher::TakeResult()
{
  std::scoped_lock lock(mutex_);
  return std::exchange(result_, std::nullopt);
}

void PathFetcher::Run(const std::stop_token& stop)
{
  // STA で初期化する。IOleWindow::GetWindow (タブの照合に使う) は [input_sync] 呼び出しのため、
  // MTA から呼ぶと RPC_E_CANTCALLOUT_ININPUTSYNCCALL で失敗する。
  // このスレッドはウィンドウを持たず、他のアパートメントから呼び出されることもないので、メッセージループは不要。
  const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  {
    Resolver resolver;
    while (true)
    {
      PendingRequest request{};
      {
        std::unique_lock lock(mutex_);
        if (!cv_.wait(lock, stop, [this]
        {
          return pending_.has_value();
        }))
        {
          break;
        }
        request = *pending_;
        pending_.reset();
      }

      FetchResult result{ request.request_id, resolver.Resolve(request.pt) };
      {
        std::scoped_lock lock(mutex_);
        result_ = std::move(result);
      }
      PostMessageW(notify_hwnd_, notify_message_, 0, 0);
    }
  }
  if (SUCCEEDED(init))
  {
    CoUninitialize();
  }
}

} // namespace hoversize::core
