#include "core/path_fetcher.hpp"

#include "core/hover_surface.hpp"
#include "core/path_util.hpp"
#include "core/trace.hpp"

#include <exdisp.h>
#include <shlguid.h>
#include <shlobj_core.h>
#include <shobjidl_core.h>
#include <UIAutomation.h>
#include <wrl/client.h>

#include <array>
#include <format>
#include <memory>
#include <utility>
#include <vector>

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
  std::wstring item_status; // エクスプローラーのファイル一覧では「項目 8 / 12」(ビュー内の通し番号。グループ表示でも通し番号)
  ComPtr<IUIAutomationElement> element; // 「種類」列の値を後から読むため
};

struct IdListDeleter
{
  using pointer = PIDLIST_ABSOLUTE; // __unaligned 付きのポインターのまま持つ
  void operator()(PIDLIST_ABSOLUTE id_list) const noexcept
  {
    CoTaskMemFree(id_list);
  }
};
using AbsoluteIdList = std::unique_ptr<ITEMIDLIST_ABSOLUTE, IdListDeleter>;

// エクスプローラーに表示中のフォルダー
struct ShellFolder
{
  std::wstring path; // ファイルシステム外 (「PC」など) なら空
  AbsoluteIdList id_list;
  ComPtr<IFolderView> view; // 取得できなければ null (番号から項目を引けないだけで、パスは使える)
};

// カーソル下のウィンドウから GetParent でトップレベルまで辿ったウィンドウクラス名 (ClassifySurface に渡す)
std::vector<std::wstring> WindowClassChain(HWND hit, HWND root)
{
  std::vector<std::wstring> classes;
  for (HWND hwnd = hit; hwnd; hwnd = GetParent(hwnd))
  {
    std::array<wchar_t, 64> buffer{};
    GetClassNameW(hwnd, buffer.data(), static_cast<int>(buffer.size()));
    classes.emplace_back(buffer.data());
    if (hwnd == root)
    {
      break;
    }
  }
  return classes;
}

HWND FindAncestorByClass(HWND hit, HWND root, const wchar_t* class_name)
{
  for (HWND hwnd = hit; hwnd && hwnd != root; hwnd = GetParent(hwnd))
  {
    if (HasClassName(hwnd, class_name))
    {
      return hwnd;
    }
  }
  return nullptr;
}

// ファイルダイアログのアドレスバー (Breadcrumb Parent の下の ToolbarWindow32) のテキストから現在のフォルダーを得る。
// InternalGetWindowText は保持しているテキストを返すだけで、相手のプロセスへメッセージを送らない
std::optional<std::wstring> DialogFolderPath(HWND dialog)
{
  struct Search
  {
    std::optional<std::wstring> path;
  } search;
  EnumChildWindows(dialog, [](HWND hwnd, LPARAM context) -> BOOL
  {
    if (!HasClassName(hwnd, L"ToolbarWindow32") || !HasClassName(GetParent(hwnd), L"Breadcrumb Parent"))
    {
      return TRUE;
    }
    std::array<wchar_t, 32768> text{};
    const int length = InternalGetWindowText(hwnd, text.data(), static_cast<int>(text.size()));
    reinterpret_cast<Search*>(context)->path = ParseAddressBarText(std::wstring_view(text.data(), static_cast<size_t>(length)));
    return FALSE;
  }, reinterpret_cast<LPARAM>(&search));

  // 「PC」「ライブラリ」などファイルシステム外の場所では、テキストが既存のフォルダーのパスにならない
  if (!search.path)
  {
    return std::nullopt;
  }
  const DWORD attributes = GetAttributes(*search.path);
  if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY))
  {
    return std::nullopt;
  }
  return search.path;
}

// 占有率 (%) の分母を求めるための情報を設定する。ドライブのルートとルート直下のフォルダーはドライブの容量、
// それ以外は親フォルダーのキー (UI スレッドでキャッシュから親の結果を引く)。親フォルダーの走査はしない
void SetUsageBase(HoverTarget& target, const std::wstring& path)
{
  const auto root = VolumeRootOf(path);
  if (!root)
  {
    return;
  }
  const auto parent = ParentPath(path);
  target.is_volume_root = SameDirectory(*root, path);
  target.parent_is_volume_root = !target.is_volume_root && parent && SameDirectory(*root, *parent);
  if (target.is_volume_root || target.parent_is_volume_root)
  {
    target.volume_usage = QueryVolumeUsage(*root);
  }
  else if (parent)
  {
    target.parent_key = QueryCacheKey(*parent);
  }
}

// UIA / COM オブジェクトを保持し、解決スレッド上でだけ使う
class Resolver
{
public:
  std::optional<HoverTarget> Resolve(POINT pt, bool enable_network_drives);
  // 直前の Resolve の計測結果 (--trace のときだけ。場所・各段階の時間と Explorer への呼び出し回数・どう解決したか)
  [[nodiscard]] std::wstring TraceText(const std::optional<HoverTarget>& target) const;

private:
  // 場所ごとに、カーソル下の項目のパス・表示名・矩形 (画面座標) を求める
  struct Hit
  {
    std::wstring path;
    std::wstring display_name;
    RECT rect{};
  };
  std::optional<Hit> HitExplorerFileList(POINT pt, HWND hit, HWND root);
  std::optional<Hit> HitExplorerNavigationPane(POINT pt, HWND hit, HWND root);
  std::optional<Hit> HitDesktop(POINT pt);
  std::optional<Hit> HitFileDialog(POINT pt, HWND root);

  bool EnsureUia();
  std::optional<UiaItem> ItemFromPoint(POINT pt);
  std::optional<std::wstring> TypeColumnText(const UiaItem& item);
  const ShellFolder* CurrentFolder(HWND root, HWND tab);
  ComPtr<IShellBrowser> FindShellBrowser(HWND root, HWND tab);
  static std::optional<std::wstring> PathFromView(const ShellFolder& folder, const UiaItem& item);
  std::optional<std::wstring> ResolveChild(const std::vector<std::wstring>& folders, const UiaItem& item);
  std::optional<std::wstring> ResolveCandidates(const std::vector<std::wstring>& candidates, const std::vector<std::wstring>& folders, const UiaItem& item);
  static std::optional<std::wstring> FindByDisplayName(const std::wstring& folder, const std::wstring& name);

  ComPtr<IUIAutomation> uia_;
  ComPtr<IUIAutomationCacheRequest> cache_request_;
  ComPtr<IUIAutomationCacheRequest> value_request_; // 「種類」列の値 (ValuePattern) を読む
  ComPtr<IUIAutomationCondition> type_column_; // 「種類」列のセル (AutomationId = System.ItemTypeText)
  ComPtr<IUIAutomationTreeWalker> walker_;
  ComPtr<IShellWindows> shell_windows_;

  // 直前に一致したウィンドウ / タブの IShellBrowser (IShellWindows の列挙を省く)
  HWND last_root_ = nullptr;
  HWND last_tab_ = nullptr;
  ComPtr<IShellBrowser> last_browser_;

  // 直前のビューに表示されていたフォルダー。ビュー (IShellView) はフォルダーを移動するたびに作り直されるので (実測)、
  // 同じビューなら同じフォルダーとみなして GetFolder / GetCurFolder を省く。ビューは IUnknown のポインターで比べる
  // (COM の同一性の規則。参照を持ち続けるので、別のビューが同じアドレスに来ることはない)
  ComPtr<IUnknown> folder_view_identity_;
  std::optional<ShellFolder> folder_;

  // 計測 (--trace のときだけ記録する)
  trace::Stages stages_;
  const wchar_t* surface_name_ = L"none";
  const wchar_t* resolved_by_ = L"none"; // ファイル一覧で、項目をどう特定したか (view: ビューの番号 / name: 名前)
};

std::wstring Resolver::TraceText(const std::optional<HoverTarget>& target) const
{
  return std::format(L"surface={} by={} {} -> {}", surface_name_, resolved_by_, stages_.Format(), target ? target->path : std::wstring(L"(none)"));
}

std::optional<HoverTarget> Resolver::Resolve(POINT pt, bool enable_network_drives)
{
  stages_.Reset();
  surface_name_ = L"none";
  resolved_by_ = L"-";
  HWND hit = WindowFromPoint(pt);
  if (!hit)
  {
    return std::nullopt;
  }
  HWND root = GetAncestor(hit, GA_ROOT);
  if (!root)
  {
    return std::nullopt;
  }

  std::optional<Hit> found;
  switch (ClassifySurface(WindowClassChain(hit, root)))
  {
  case HoverSurface::kExplorerFileList:
    surface_name_ = L"file_list";
    found = HitExplorerFileList(pt, hit, root);
    break;
  case HoverSurface::kExplorerNavigationPane:
    surface_name_ = L"navigation_pane";
    found = HitExplorerNavigationPane(pt, hit, root);
    break;
  case HoverSurface::kDesktop:
    surface_name_ = L"desktop";
    found = HitDesktop(pt);
    break;
  case HoverSurface::kFileDialog:
    surface_name_ = L"file_dialog";
    found = HitFileDialog(pt, root);
    break;
  default:
    break;
  }
  stages_.Mark(L"hit");
  if (!found)
  {
    return std::nullopt;
  }

  HoverTarget target;
  if (const DWORD attributes = GetAttributes(found->path); attributes & FILE_ATTRIBUTE_DIRECTORY)
  {
    // リンクはリンク先のキーになる (リンク先のフォルダーと結果を共有する)
    target.cache_key = QueryCacheKey(found->path);
    target.display_name = std::move(found->display_name);
    target.is_folder_link = (attributes & FILE_ATTRIBUTE_REPARSE_POINT) && IsFolderLink(found->path);
    // リンクの値はリンク先のものなので、リンクの置き場所の親やドライブとは比べない
    if (!target.is_folder_link && (enable_network_drives || !IsNetworkPath(found->path)))
    {
      SetUsageBase(target, found->path);
    }
  }
  else
  {
    // ファイルはディレクトリ走査をせず、メタデータだけをここで取得する
    target.file = QueryFileInfo(found->path);
    if (!target.file)
    {
      return std::nullopt;
    }
    // 拡張子を非表示にしていても、実際のファイル名 (拡張子付き) を表示する
    target.display_name = found->path.substr(found->path.find_last_of(L'\\') + 1);
  }
  target.on_network = IsNetworkPath(found->path);
  target.path = std::move(found->path);
  target.item_rect = found->rect;
  target.explorer_window = root;
  stages_.Mark(L"target");
  return target;
}

std::optional<Resolver::Hit> Resolver::HitExplorerFileList(POINT pt, HWND hit, HWND root)
{
  // Windows 11 のタブ付きエクスプローラーでは、タブごとに ShellTabWindowClass がある
  HWND tab = FindAncestorByClass(hit, root, L"ShellTabWindowClass");
  auto item = ItemFromPoint(pt);
  stages_.Mark(L"uia");
  if (!item || item->name.empty())
  {
    return std::nullopt;
  }
  const ShellFolder* folder = CurrentFolder(root, tab);
  stages_.Mark(L"folder");
  if (!folder)
  {
    return std::nullopt;
  }
  const std::vector<std::wstring> folders{ folder->path };

  // まずこのプロセス内で表示名から探す (Explorer に問い合わせない)。候補がちょうど 1 つで、
  // エクスプローラーでの表示名も一致すれば、それがカーソル下の項目 (desktop.ini の名前と同じ名前のファイルが
  // 別にある場合などは表示名が一致しないので、次へ進む)
  const std::vector<std::wstring> candidates = FindCandidates(folders, item->name);
  std::optional<std::wstring> path;
  if (candidates.size() == 1 && ShellDisplayName(candidates.front()) == item->name)
  {
    path = candidates.front();
    resolved_by_ = L"name";
  }
  stages_.Mark(L"name");
  // 同じ表示名の項目が複数ある (MultiMC と MultiMC.lnk など)・見つからないときだけ、項目をビューから直接引く
  // (表示名から推測しないので取り違えない)。引けなければ表示名と「種類」列で絞り込む
  if (!path)
  {
    path = PathFromView(*folder, *item);
    resolved_by_ = L"view";
    stages_.Mark(L"view");
    if (!path)
    {
      path = ResolveCandidates(candidates, folders, *item);
      resolved_by_ = L"fallback";
      stages_.Mark(L"fallback");
    }
  }
  if (!path)
  {
    return std::nullopt;
  }
  return Hit{ std::move(*path), std::move(item->name), item->rect };
}

std::optional<Resolver::Hit> Resolver::HitExplorerNavigationPane(POINT pt, HWND hit, HWND root)
{
  // ナビゲーションペインのツリー (INameSpaceTreeControl) は、エクスプローラーのウィンドウからサービスとして取得でき、
  // 座標から項目 (IShellItem) を直接引ける。表示名からパスを推測しないので、ピン留めした項目や別のドライブも正しく解決できる
  HWND tab = FindAncestorByClass(hit, root, L"ShellTabWindowClass");
  if (!last_browser_ || last_root_ != root || last_tab_ != tab)
  {
    last_browser_ = FindShellBrowser(root, tab);
    last_root_ = root;
    last_tab_ = tab;
  }
  ComPtr<IServiceProvider> provider;
  ComPtr<INameSpaceTreeControl> tree;
  if (!last_browser_ || FAILED(trace::Counted(last_browser_.As(&provider))) || FAILED(trace::Counted(provider->QueryService(IID_INameSpaceTreeControl, IID_PPV_ARGS(&tree)))))
  {
    last_browser_.Reset();
    return std::nullopt;
  }

  // HitTest はツリー (カーソル下のウィンドウ) のクライアント座標で渡す
  POINT client = pt;
  ScreenToClient(hit, &client);
  ComPtr<IShellItem> item;
  PWSTR path = nullptr;
  if (FAILED(trace::Counted(tree->HitTest(&client, &item))) || !item || FAILED(trace::Counted(item->GetDisplayName(SIGDN_FILESYSPATH, &path))))
  {
    // 「ホーム」「PC」「ネットワーク」などファイルシステム外の項目
    return std::nullopt;
  }
  Hit result{ TakeCoTaskString(path), {}, {} };
  PWSTR name = nullptr;
  result.display_name = SUCCEEDED(item->GetDisplayName(SIGDN_NORMALDISPLAY, &name)) ? TakeCoTaskString(name) : result.path;

  // GetItemRect がどのウィンドウのクライアント座標で返すかは文書化されていない (実測ではトップレベルウィンドウ)。
  // ツリーから順に上へ辿り、カーソルが矩形の内側に入るウィンドウの座標として画面座標に直す
  RECT rect{};
  if (SUCCEEDED(trace::Counted(tree->GetItemRect(item.Get(), &rect))))
  {
    for (HWND hwnd = hit; hwnd; hwnd = GetParent(hwnd))
    {
      POINT local = pt;
      ScreenToClient(hwnd, &local);
      if (PtInRect(&rect, local))
      {
        MapWindowPoints(hwnd, nullptr, reinterpret_cast<POINT*>(&rect), 2);
        result.rect = rect;
        return result;
      }
      if (hwnd == root)
      {
        break;
      }
    }
  }
  // 矩形が分からなければ、カーソルが少しでも動いたら表示を消す
  result.rect = RECT{ pt.x, pt.y, pt.x + 1, pt.y + 1 };
  return result;
}

std::optional<Resolver::Hit> Resolver::HitDesktop(POINT pt)
{
  auto item = ItemFromPoint(pt);
  if (!item || item->name.empty())
  {
    return std::nullopt;
  }
  // デスクトップは自分のデスクトップとパブリックのデスクトップを重ねて表示している。
  // 「PC」「ごみ箱」などファイルシステム外のアイコンはどちらにも無いので表示しない
  auto path = ResolveChild(DesktopFolders(), *item);
  if (!path)
  {
    return std::nullopt;
  }
  return Hit{ std::move(*path), std::move(item->name), item->rect };
}

std::optional<Resolver::Hit> Resolver::HitFileDialog(POINT pt, HWND root)
{
  auto folder = DialogFolderPath(root);
  if (!folder)
  {
    return std::nullopt;
  }
  auto item = ItemFromPoint(pt);
  if (!item || item->name.empty())
  {
    return std::nullopt;
  }
  auto path = ResolveChild({ *folder }, *item);
  if (!path)
  {
    return std::nullopt;
  }
  return Hit{ std::move(*path), std::move(item->name), item->rect };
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
  if (FAILED(uia->CreateCacheRequest(&cache_request)) || FAILED(cache_request->AddProperty(UIA_NamePropertyId)) || FAILED(cache_request->AddProperty(UIA_ControlTypePropertyId)) || FAILED(cache_request->AddProperty(UIA_BoundingRectanglePropertyId)) || FAILED(cache_request->AddProperty(UIA_ItemStatusPropertyId)) || FAILED(uia->get_ControlViewWalker(&walker)))
  {
    return false;
  }

  ComPtr<IUIAutomationCacheRequest> value_request;
  ComPtr<IUIAutomationCondition> type_column;
  VARIANT column_id{};
  V_VT(&column_id) = VT_BSTR;
  V_BSTR(&column_id) = SysAllocString(L"System.ItemTypeText");
  const bool ok = V_BSTR(&column_id) && SUCCEEDED(uia->CreateCacheRequest(&value_request)) && SUCCEEDED(value_request->AddProperty(UIA_ValueValuePropertyId)) && SUCCEEDED(uia->CreatePropertyCondition(UIA_AutomationIdPropertyId, column_id, &type_column));
  VariantClear(&column_id);
  if (!ok)
  {
    return false;
  }

  uia_ = std::move(uia);
  cache_request_ = std::move(cache_request);
  value_request_ = std::move(value_request);
  type_column_ = std::move(type_column);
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
  if (FAILED(trace::Counted(uia_->ElementFromPointBuildCache(pt, cache_request_.Get(), &element))))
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
      // 無くても表示名からの解決はできる (失敗しても空のまま)
      if (BSTR status = nullptr; SUCCEEDED(element->get_CachedItemStatus(&status)))
      {
        item.item_status = TakeBstr(status);
      }
      item.element = std::move(element);
      return item;
    }
    if (type == UIA_ListControlTypeId)
    {
      // 項目の無い余白
      return std::nullopt;
    }

    ComPtr<IUIAutomationElement> parent;
    if (FAILED(trace::Counted(walker_->GetParentElementBuildCache(element.Get(), cache_request_.Get(), &parent))))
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
    if (FAILED(trace::Counted(shell_windows_->get_Count(&count))))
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
      if (trace::Counted(shell_windows_->Item(index, &dispatch)) != S_OK || !dispatch)
      {
        continue;
      }

      // 先にトップレベル HWND だけで絞り込む (呼び出し 1 回で済む)
      ComPtr<IWebBrowser2> browser;
      SHANDLE_PTR browser_hwnd = 0;
      if (FAILED(trace::Counted(dispatch.As(&browser))) || FAILED(trace::Counted(browser->get_HWND(&browser_hwnd))) || reinterpret_cast<HWND>(browser_hwnd) != root)
      {
        continue;
      }

      ComPtr<IServiceProvider> provider;
      ComPtr<IShellBrowser> shell_browser;
      if (FAILED(trace::Counted(dispatch.As(&provider))) || FAILED(trace::Counted(provider->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&shell_browser)))))
      {
        continue;
      }
      if (tab)
      {
        // タブ付きエクスプローラーでは同じ HWND のエントリが複数あるので、タブのウィンドウで照合する
        HWND tab_hwnd = nullptr;
        if (FAILED(trace::Counted(shell_browser->GetWindow(&tab_hwnd))) || tab_hwnd != tab)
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

const ShellFolder* Resolver::CurrentFolder(HWND root, HWND tab)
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
        return nullptr;
      }
      attempt = 1;
    }

    ComPtr<IShellView> view;
    ComPtr<IUnknown> identity;
    // IUnknown への QueryInterface はプロキシがこのプロセス内で答える (Explorer への呼び出しにならない)
    if (FAILED(trace::Counted(last_browser_->QueryActiveShellView(&view))) || FAILED(view.As(&identity)))
    {
      last_browser_.Reset();
      continue;
    }
    // 同じビューなら覚えたフォルダーを使う。ただし、表示中のフォルダーの名前を別の場所から変えると、
    // 約 0.3 秒は同じビューのままパスだけが変わる (実測) ので、覚えたパスがまだあるかを確かめる (このプロセス内の確認)
    if (folder_ && identity.Get() == folder_view_identity_.Get() && (folder_->path.empty() || GetAttributes(folder_->path) != INVALID_FILE_ATTRIBUTES))
    {
      return folder_->path.empty() ? nullptr : &*folder_;
    }
    folder_.reset();
    folder_view_identity_.Reset();

    ComPtr<IFolderView> folder_view;
    ComPtr<IPersistFolder2> folder;
    PIDLIST_ABSOLUTE pidl = nullptr;
    if (FAILED(trace::Counted(view.As(&folder_view))) || FAILED(trace::Counted(folder_view->GetFolder(IID_PPV_ARGS(&folder)))) || FAILED(trace::Counted(folder->GetCurFolder(&pidl))))
    {
      last_browser_.Reset();
      continue;
    }

    ShellFolder result;
    result.id_list.reset(pidl);
    // 「PC」「ライブラリ」などファイルシステム外のフォルダーでは失敗する (空のパスとして覚え、同じビューでは問い合わせ直さない)
    result.path.assign(32768, L'\0');
    if (SHGetPathFromIDListEx(result.id_list.get(), result.path.data(), static_cast<DWORD>(result.path.size()), GPFIDL_DEFAULT))
    {
      result.path.resize(wcslen(result.path.c_str()));
    }
    else
    {
      result.path.clear();
    }
    result.view = std::move(folder_view);
    folder_view_identity_ = std::move(identity);
    folder_ = std::move(result);
    return folder_->path.empty() ? nullptr : &*folder_;
  }
  return nullptr;
}

std::optional<std::wstring> Resolver::PathFromView(const ShellFolder& folder, const UiaItem& item)
{
  if (!folder.view)
  {
    return std::nullopt;
  }

  // ItemStatus (「項目 8 / 12」) はグループで表示していても通し番号なので、グループ表示かどうか・総数を Explorer に聞かずに使える。
  // AutomationId はグループ表示ではグループ内の番号になり、偶然同じ表示名の別の項目に当たりうるので使わない
  const std::optional<int> index = ParseItemStatusIndex(item.item_status);
  if (!index)
  {
    return std::nullopt;
  }

  // Explorer への呼び出しは Item の 1 回だけ。PIDL の結合と名前の取得はこのプロセス内で行う
  PITEMID_CHILD child = nullptr;
  if (FAILED(trace::Counted(folder.view->Item(*index, &child))))
  {
    return std::nullopt;
  }
  const AbsoluteIdList full(ILCombine(folder.id_list.get(), child));
  CoTaskMemFree(child);
  ComPtr<IShellItem> shell_item;
  if (!full || FAILED(SHCreateItemFromIDList(full.get(), IID_PPV_ARGS(&shell_item))))
  {
    return std::nullopt;
  }

  // 番号がずれていない (UIA の項目とビューの項目が同じ) ことを表示名で確かめる
  PWSTR display = nullptr;
  if (FAILED(shell_item->GetDisplayName(SIGDN_PARENTRELATIVE, &display)) || TakeCoTaskString(display) != item.name)
  {
    return std::nullopt;
  }
  PWSTR fs_path = nullptr;
  if (FAILED(shell_item->GetDisplayName(SIGDN_FILESYSPATH, &fs_path)))
  {
    return std::nullopt;
  }
  return TakeCoTaskString(fs_path);
}

std::optional<std::wstring> Resolver::ResolveChild(const std::vector<std::wstring>& folders, const UiaItem& item)
{
  // 通常は表示名 = フォルダー名 / ファイル名。拡張子が隠れている場合のファイルも探す
  return ResolveCandidates(FindCandidates(folders, item.name), folders, item);
}

std::optional<std::wstring> Resolver::ResolveCandidates(const std::vector<std::wstring>& candidates, const std::vector<std::wstring>& folders, const UiaItem& item)
{
  if (!candidates.empty())
  {
    // 同じ表示名の項目が複数ある (MultiMC と MultiMC.lnk など) ときだけ、「種類」列を読む (詳細表示のときだけある)
    return PickCandidate(candidates, item.name, candidates.size() > 1 ? TypeColumnText(item) : std::nullopt);
  }
  // desktop.ini による多言語名 (例: 「ドキュメント」) などで表示名と実名が異なる場合
  for (const std::wstring& folder : folders)
  {
    if (auto path = FindByDisplayName(folder, item.name))
    {
      return path;
    }
  }
  return std::nullopt;
}

std::optional<std::wstring> Resolver::TypeColumnText(const UiaItem& item)
{
  ComPtr<IUIAutomationElement> cell;
  if (!item.element || FAILED(trace::Counted(item.element->FindFirstBuildCache(TreeScope_Children, type_column_.Get(), value_request_.Get(), &cell))) || !cell)
  {
    return std::nullopt;
  }
  VARIANT value{};
  if (FAILED(cell->GetCachedPropertyValue(UIA_ValueValuePropertyId, &value)))
  {
    return std::nullopt;
  }
  std::optional<std::wstring> text;
  if (V_VT(&value) == VT_BSTR && V_BSTR(&value))
  {
    text.emplace(V_BSTR(&value), SysStringLen(V_BSTR(&value)));
  }
  VariantClear(&value);
  return text;
}

// フォルダーをこのプロセス内で列挙し、表示名が一致する項目を探す (Explorer への呼び出しは発生しない)
std::optional<std::wstring> Resolver::FindByDisplayName(const std::wstring& folder, const std::wstring& name)
{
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

void PathFetcher::Request(POINT pt, uint32_t request_id, bool enable_network_drives)
{
  {
    std::scoped_lock lock(mutex_);
    pending_ = PendingRequest{ pt, request_id, enable_network_drives };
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

      FetchResult result{ request.request_id, resolver.Resolve(request.pt, request.enable_network_drives) };
      if (trace::Enabled())
      {
        trace::Write(std::format(L"resolve #{} {}", request.request_id, resolver.TraceText(result.target)));
      }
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
