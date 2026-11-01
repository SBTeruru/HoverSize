#pragma once

#include <windows.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace hoversize::core
{

enum class RendererSetting : uint8_t
{
  kDirectComposition, // "dcomp" (初期化に失敗したら GDI)
  kGdi, // "gdi"
};

// config.json の内容。値が無い・型が違う・範囲外のキーは既定値になる
struct Settings
{
  uint32_t debounce_ms = 200; // ホバーの静止判定時間
  uint32_t scan_timeout_ms = 0; // フォルダー走査の制限時間 (0 なら無制限。既定は打ち切らずに最後まで走査する)
  bool enable_network_drives = true; // ネットワークドライブ上のフォルダーを走査するか
  uint32_t cache_ttl_watched_sec = 600; // USN ジャーナルで変更を追跡しているボリュームのキャッシュの TTL
  uint32_t cache_ttl_unwatched_sec = 60; // 追跡していないボリュームのキャッシュの TTL
  RendererSetting renderer = RendererSetting::kDirectComposition;

  [[nodiscard]] std::chrono::milliseconds debounce() const noexcept
  {
    return std::chrono::milliseconds(debounce_ms);
  }

  [[nodiscard]] std::chrono::milliseconds scan_timeout() const noexcept
  {
    return std::chrono::milliseconds(scan_timeout_ms);
  }

  [[nodiscard]] std::chrono::seconds cache_ttl_watched() const noexcept
  {
    return std::chrono::seconds(cache_ttl_watched_sec);
  }

  [[nodiscard]] std::chrono::seconds cache_ttl_unwatched() const noexcept
  {
    return std::chrono::seconds(cache_ttl_unwatched_sec);
  }

  bool operator==(const Settings&) const = default;
};

// JSON (UTF-8、// コメント可) を読む。JSON として壊れていれば nullopt
std::optional<Settings> ParseSettings(std::string_view json);
// 整形した JSON (UTF-8、改行は CRLF) にする
std::string SerializeSettings(const Settings& settings);

// 設定ファイルの場所。実行ファイルと同じフォルダーに config.json があればそれを使い (ポータブル運用)、
// 無ければ %APPDATA%\HoverSize\config.json
std::filesystem::path DefaultSettingsPath();

// path を読む。ファイルが無ければ既定値で作る。読めない・JSON として壊れている場合は既定値を返す (ファイルは書き換えない)
Settings LoadOrCreateSettings(const std::filesystem::path& path);
// path を読む。読めない・JSON として壊れている場合は nullopt (編集途中の保存などで、今の設定を保つため)
std::optional<Settings> LoadSettings(const std::filesystem::path& path);

// 設定ファイルの変更を監視し、変更のたびに notify_hwnd へ notify_message を送る (スレッドプールで待つので専用スレッドは持たない)
class SettingsWatcher
{
public:
  SettingsWatcher(const std::filesystem::path& path, HWND notify_hwnd, UINT notify_message);
  ~SettingsWatcher();

  SettingsWatcher(const SettingsWatcher&) = delete;
  SettingsWatcher& operator=(const SettingsWatcher&) = delete;

  [[nodiscard]] bool IsWatching() const noexcept
  {
    return wait_ != nullptr;
  }

private:
  static void CALLBACK OnChanged(PVOID context, BOOLEAN timed_out);

  HWND notify_hwnd_;
  UINT notify_message_;
  HANDLE change_ = INVALID_HANDLE_VALUE;
  HANDLE wait_ = nullptr;
};

} // namespace hoversize::core
