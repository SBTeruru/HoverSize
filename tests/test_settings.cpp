#include "core/settings.hpp"

#include "file_tree.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

using namespace hoversize::core;
using hoversize::testing::TempDir;
using hoversize::testing::Unwrap;

namespace
{

std::string ReadAll(const std::filesystem::path& path)
{
  std::ifstream file(path, std::ios::binary);
  return { std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>() };
}

} // namespace

TEST_CASE("ParseSettings reads every key", "[settings]")
{
  const auto result = ParseSettings(R"({
    "debounce_ms": 350,
    "scan_timeout_ms": 0,
    "enable_network_drives": false,
    "cache_ttl_watched_sec": 1200,
    "cache_ttl_unwatched_sec": 30,
    "renderer": "gdi"
  })");
  const Settings& settings = Unwrap(result);
  CHECK(settings.debounce_ms == 350);
  CHECK(settings.scan_timeout_ms == 0);
  CHECK_FALSE(settings.enable_network_drives);
  CHECK(settings.cache_ttl_watched_sec == 1200);
  CHECK(settings.cache_ttl_unwatched_sec == 30);
  CHECK(settings.renderer == RendererSetting::kGdi);
}

TEST_CASE("ParseSettings uses defaults for missing, mistyped and out-of-range keys", "[settings]")
{
  const auto result = ParseSettings(R"({
    // 利用者が書くファイルなのでコメントを許す
    "debounce_ms": "fast",
    "scan_timeout_ms": -5,
    "enable_network_drives": 1,
    "cache_ttl_watched_sec": 99999999999,
    "renderer": "vulkan",
    "unknown_key": true
  })");
  CHECK(Unwrap(result) == Settings{});
}

TEST_CASE("The default settings scan without a timeout", "[settings]")
{
  const Settings settings;
  CHECK(settings.scan_timeout_ms == 0);
  CHECK(settings.scan_timeout().count() == 0);
  // キーが無いファイルも既定 (無制限) になる
  CHECK(Unwrap(ParseSettings("{}")).scan_timeout_ms == 0);
}

TEST_CASE("Settings no longer has the backup privilege key", "[settings]")
{
  // v1.1.0 の開発中にあったキー。残っていても無視し、書き出すファイルにも含めない
  CHECK(Unwrap(ParseSettings(R"({ "enable_backup_privilege": true })")) == Settings{});
  CHECK(SerializeSettings(Settings{}).find("enable_backup_privilege") == std::string::npos);
}

TEST_CASE("ParseSettings rejects broken JSON", "[settings]")
{
  CHECK_FALSE(ParseSettings("{ \"debounce_ms\": ").has_value());
  CHECK_FALSE(ParseSettings("[1, 2, 3]").has_value());
  CHECK_FALSE(ParseSettings("").has_value());
}

TEST_CASE("SerializeSettings round-trips and uses CRLF", "[settings]")
{
  Settings settings;
  settings.debounce_ms = 123;
  settings.enable_network_drives = false;
  settings.renderer = RendererSetting::kGdi;

  const std::string json = SerializeSettings(settings);
  CHECK(Unwrap(ParseSettings(json)) == settings);
  CHECK(json.find("\r\n") != std::string::npos);
  CHECK(json.find('\n') == json.find("\r\n") + 1);
  CHECK(json.find("\"renderer\": \"gdi\"") != std::string::npos);
}

TEST_CASE("LoadOrCreateSettings creates a default file when missing", "[settings]")
{
  TempDir temp;
  const auto path = temp.path() / L"nested" / L"config.json";

  CHECK(LoadOrCreateSettings(path) == Settings{});
  REQUIRE(std::filesystem::exists(path));
  CHECK(ReadAll(path) == SerializeSettings(Settings{}));
}

TEST_CASE("LoadOrCreateSettings keeps a broken file and falls back to defaults", "[settings]")
{
  TempDir temp;
  const auto path = temp.path() / L"config.json";
  std::ofstream(path, std::ios::binary) << "{ broken";

  CHECK(LoadOrCreateSettings(path) == Settings{});
  // 利用者の書きかけの内容を消さない
  CHECK(ReadAll(path) == "{ broken");
  CHECK_FALSE(LoadSettings(path).has_value());
}

TEST_CASE("LoadSettings reads an edited file", "[settings]")
{
  TempDir temp;
  const auto path = temp.path() / L"config.json";
  std::ofstream(path, std::ios::binary) << R"({ "scan_timeout_ms": 5000 })";

  const auto loaded = LoadSettings(path);
  CHECK(Unwrap(loaded).scan_timeout_ms == 5000);
  CHECK(Unwrap(loaded).debounce_ms == Settings{}.debounce_ms);
  CHECK_FALSE(LoadSettings(temp.path() / L"missing.json").has_value());
}

TEST_CASE("DefaultSettingsPath ends with config.json", "[settings]")
{
  const auto path = DefaultSettingsPath();
  CHECK(path.filename() == L"config.json");
}
