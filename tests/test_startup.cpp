#include "core/startup.hpp"

#include <catch2/catch_test_macros.hpp>

#include <format>

using namespace hoversize::core;

namespace
{

// 実際の自動実行の設定 (HKCU\...\Run) に触れないよう、テスト用のキーを使う
class TestRegistration
{
public:
  TestRegistration()
  {
    registration_.subkey = std::format(L"Software\\HoverSizeTests\\Run-{}", GetCurrentProcessId());
    registration_.value_name = L"HoverSizeTest";
  }

  ~TestRegistration()
  {
    RegDeleteTreeW(HKEY_CURRENT_USER, registration_.subkey.c_str());
    RegDeleteKeyW(HKEY_CURRENT_USER, L"Software\\HoverSizeTests");
  }

  TestRegistration(const TestRegistration&) = delete;
  TestRegistration& operator=(const TestRegistration&) = delete;

  [[nodiscard]] const StartupRegistration& get() const noexcept
  {
    return registration_;
  }

private:
  StartupRegistration registration_;
};

} // namespace

TEST_CASE("Startup registration can be enabled and disabled", "[startup]")
{
  const TestRegistration test;
  const auto& registration = test.get();
  REQUIRE_FALSE(IsStartupEnabled(registration));

  const std::wstring command = L"\"C:\\Program Files\\HoverSize\\HoverSize.exe\"";
  REQUIRE(EnableStartup(command, registration));
  CHECK(IsStartupEnabled(registration));
  CHECK(StartupCommand(registration) == command);

  // 上書き (exe を移動した後の登録し直し)
  const std::wstring moved = L"\"D:\\Tools\\HoverSize.exe\"";
  REQUIRE(EnableStartup(moved, registration));
  CHECK(StartupCommand(registration) == moved);

  REQUIRE(DisableStartup(registration));
  CHECK_FALSE(IsStartupEnabled(registration));
  CHECK(StartupCommand(registration).empty());
}

TEST_CASE("Disabling startup that is not registered succeeds", "[startup]")
{
  const TestRegistration test;
  CHECK(DisableStartup(test.get()));
  CHECK_FALSE(IsStartupEnabled(test.get()));
}

TEST_CASE("The default registration points at the Run key", "[startup]")
{
  const StartupRegistration registration;
  CHECK(registration.root == HKEY_CURRENT_USER);
  CHECK(registration.subkey == L"Software\\Microsoft\\Windows\\CurrentVersion\\Run");
  CHECK(registration.value_name == L"HoverSize");
}

TEST_CASE("CurrentExecutableCommand quotes the path of this executable", "[startup]")
{
  const std::wstring command = CurrentExecutableCommand();
  REQUIRE(command.size() > 2);
  CHECK(command.front() == L'"');
  CHECK(command.back() == L'"');
  CHECK(command.find(L"hoversize_tests.exe") != std::wstring::npos);
}
