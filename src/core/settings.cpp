#include "core/settings.hpp"

#include <nlohmann/json.hpp>
#include <shlobj_core.h>

#include <array>
#include <fstream>
#include <iterator>
#include <utility>

namespace hoversize::core
{

namespace
{

constexpr wchar_t kFileName[] = L"config.json";

// 数値のキーは範囲内の整数のときだけ採用する
void ReadUint(const nlohmann::json& json, const char* key, uint32_t min, uint32_t max, uint32_t& value)
{
  const auto found = json.find(key);
  if (found != json.end() && found->is_number_integer())
  {
    const auto number = found->get<int64_t>();
    if (std::cmp_greater_equal(number, min) && std::cmp_less_equal(number, max))
    {
      value = static_cast<uint32_t>(number);
    }
  }
}

void ReadBool(const nlohmann::json& json, const char* key, bool& value)
{
  const auto found = json.find(key);
  if (found != json.end() && found->is_boolean())
  {
    value = found->get<bool>();
  }
}

void ReadRenderer(const nlohmann::json& json, RendererSetting& value)
{
  const auto found = json.find("renderer");
  if (found == json.end() || !found->is_string())
  {
    return;
  }
  const auto& name = found->get_ref<const std::string&>();
  if (name == "dcomp")
  {
    value = RendererSetting::kDirectComposition;
  }
  else if (name == "gdi")
  {
    value = RendererSetting::kGdi;
  }
}

std::optional<std::string> ReadFile(const std::filesystem::path& path)
{
  std::ifstream file(path, std::ios::binary);
  if (!file)
  {
    return std::nullopt;
  }
  return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
}

} // namespace

std::optional<Settings> ParseSettings(std::string_view json)
{
  // 例外を使わずに解析する (壊れていれば discarded)。利用者が書くファイルなので // コメントを許す
  const nlohmann::json root = nlohmann::json::parse(json.begin(), json.end(), nullptr, false, true);
  if (root.is_discarded() || !root.is_object())
  {
    return std::nullopt;
  }

  Settings settings;
  ReadUint(root, "debounce_ms", 0, 5'000, settings.debounce_ms);
  ReadUint(root, "scan_timeout_ms", 0, 600'000, settings.scan_timeout_ms);
  ReadBool(root, "enable_network_drives", settings.enable_network_drives);
  ReadUint(root, "cache_ttl_watched_sec", 0, 7 * 24 * 60 * 60, settings.cache_ttl_watched_sec);
  ReadUint(root, "cache_ttl_unwatched_sec", 0, 7 * 24 * 60 * 60, settings.cache_ttl_unwatched_sec);
  ReadRenderer(root, settings.renderer);
  return settings;
}

std::string SerializeSettings(const Settings& settings)
{
  // キーの順序を保つため ordered_json を使う
  nlohmann::ordered_json json;
  json["debounce_ms"] = settings.debounce_ms;
  json["scan_timeout_ms"] = settings.scan_timeout_ms;
  json["enable_network_drives"] = settings.enable_network_drives;
  json["cache_ttl_watched_sec"] = settings.cache_ttl_watched_sec;
  json["cache_ttl_unwatched_sec"] = settings.cache_ttl_unwatched_sec;
  json["renderer"] = settings.renderer == RendererSetting::kGdi ? "gdi" : "dcomp";

  std::string lf = json.dump(2) + "\n";
  std::string crlf;
  crlf.reserve(lf.size() + 16);
  for (const char c : lf)
  {
    if (c == '\n')
    {
      crlf += '\r';
    }
    crlf += c;
  }
  return crlf;
}

std::filesystem::path DefaultSettingsPath()
{
  std::array<wchar_t, 32768> module{};
  const DWORD length = GetModuleFileNameW(nullptr, module.data(), static_cast<DWORD>(module.size()));
  if (length > 0 && length < module.size())
  {
    auto portable = std::filesystem::path(std::wstring_view(module.data(), length)).parent_path() / kFileName;
    std::error_code error;
    if (std::filesystem::exists(portable, error))
    {
      return portable;
    }
  }

  PWSTR app_data = nullptr;
  std::filesystem::path path;
  if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, KF_FLAG_DEFAULT, nullptr, &app_data)))
  {
    path = std::filesystem::path(app_data) / L"HoverSize" / kFileName;
  }
  CoTaskMemFree(app_data);
  return path;
}

std::optional<Settings> LoadSettings(const std::filesystem::path& path)
{
  const auto text = ReadFile(path);
  return text ? ParseSettings(*text) : std::nullopt;
}

Settings LoadOrCreateSettings(const std::filesystem::path& path)
{
  std::error_code error;
  if (!std::filesystem::exists(path, error))
  {
    const Settings defaults;
    std::filesystem::create_directories(path.parent_path(), error);
    std::ofstream(path, std::ios::binary) << SerializeSettings(defaults);
    return defaults;
  }
  return LoadSettings(path).value_or(Settings{});
}

SettingsWatcher::SettingsWatcher(const std::filesystem::path& path, HWND notify_hwnd, UINT notify_message)
  : notify_hwnd_(notify_hwnd)
  , notify_message_(notify_message)
{
  // フォルダー内の書き込み・名前変更を監視する (エディターは一時ファイルへの書き込み + 名前変更で保存することがある)
  change_ = FindFirstChangeNotificationW(path.parent_path().c_str(), FALSE, FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_FILE_NAME);
  if (change_ == INVALID_HANDLE_VALUE)
  {
    return;
  }
  if (!RegisterWaitForSingleObject(&wait_, change_, OnChanged, this, INFINITE, WT_EXECUTEDEFAULT))
  {
    wait_ = nullptr;
  }
}

SettingsWatcher::~SettingsWatcher()
{
  if (wait_)
  {
    // 実行中のコールバックの終了まで待つ
    UnregisterWaitEx(wait_, INVALID_HANDLE_VALUE);
  }
  if (change_ != INVALID_HANDLE_VALUE)
  {
    FindCloseChangeNotification(change_);
  }
}

void CALLBACK SettingsWatcher::OnChanged(PVOID context, BOOLEAN)
{
  auto* watcher = static_cast<SettingsWatcher*>(context);
  FindNextChangeNotification(watcher->change_);
  if (watcher->notify_hwnd_)
  {
    PostMessageW(watcher->notify_hwnd_, watcher->notify_message_, 0, 0);
  }
}

} // namespace hoversize::core
