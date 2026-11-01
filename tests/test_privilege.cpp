#include "core/privilege.hpp"
#include "core/scanner.hpp"

#include "file_tree.hpp"

#include <aclapi.h>
#include <catch2/catch_test_macros.hpp>

#include <filesystem>

using namespace hoversize::core;
using hoversize::testing::CreateSizedFile;
using hoversize::testing::TempDir;

namespace
{

bool IsElevated()
{
  HANDLE token = nullptr;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
  {
    return false;
  }
  TOKEN_ELEVATION elevation{};
  DWORD size = 0;
  const BOOL ok = GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &size);
  CloseHandle(token);
  return ok && elevation.TokenIsElevated != 0;
}

// バックアップ特権を有効にしてみて、破棄で元の状態に戻す (後に続くテストの結果を変えないため)
class BackupPrivilegeScope
{
public:
  BackupPrivilegeScope()
    : was_enabled_(IsPrivilegeEnabled(SE_BACKUP_NAME))
    , enabled_(EnableBackupPrivilege())
  {
  }

  ~BackupPrivilegeScope()
  {
    if (enabled_ && !was_enabled_)
    {
      SetPrivilege(SE_BACKUP_NAME, false);
    }
  }

  BackupPrivilegeScope(const BackupPrivilegeScope&) = delete;
  BackupPrivilegeScope& operator=(const BackupPrivilegeScope&) = delete;

  [[nodiscard]] bool enabled() const noexcept
  {
    return enabled_;
  }

private:
  bool was_enabled_;
  bool enabled_;
};

// フォルダーの DACL を空 (誰にもアクセスを許さない) にする。破棄で NULL DACL (全員にフルアクセス) に戻し、TempDir が消せるようにする。
// 所有者は DACL に関係なく DACL を書き換えられる
class LockedFolder
{
public:
  explicit LockedFolder(std::filesystem::path path)
    : path_(std::move(path))
  {
    InitializeAcl(&acl_, sizeof(acl_), ACL_REVISION);
    locked_ = SetNamedSecurityInfoW(path_.wstring().data(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, nullptr, nullptr, &acl_, nullptr) == ERROR_SUCCESS;
  }

  ~LockedFolder()
  {
    SetNamedSecurityInfoW(path_.wstring().data(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | UNPROTECTED_DACL_SECURITY_INFORMATION, nullptr, nullptr, nullptr, nullptr);
  }

  LockedFolder(const LockedFolder&) = delete;
  LockedFolder& operator=(const LockedFolder&) = delete;

  [[nodiscard]] bool locked() const noexcept
  {
    return locked_;
  }

private:
  std::filesystem::path path_;
  ACL acl_{};
  bool locked_ = false;
};

} // namespace

TEST_CASE("SetPrivilege enables and disables a privilege the token holds", "[privilege]")
{
  // SeShutdownPrivilege は一般ユーザーのトークンにも (無効の状態で) 含まれる
  const bool was_enabled = IsPrivilegeEnabled(SE_SHUTDOWN_NAME);
  if (!SetPrivilege(SE_SHUTDOWN_NAME, true))
  {
    SKIP("this token does not hold SeShutdownPrivilege");
  }
  CHECK(IsPrivilegeEnabled(SE_SHUTDOWN_NAME));
  REQUIRE(SetPrivilege(SE_SHUTDOWN_NAME, false));
  CHECK_FALSE(IsPrivilegeEnabled(SE_SHUTDOWN_NAME));
  if (was_enabled)
  {
    SetPrivilege(SE_SHUTDOWN_NAME, true);
  }
}

TEST_CASE("SetPrivilege fails for an unknown privilege", "[privilege]")
{
  CHECK_FALSE(SetPrivilege(L"SeNoSuchPrivilege", true));
  CHECK_FALSE(IsPrivilegeEnabled(L"SeNoSuchPrivilege"));
}

TEST_CASE("IsProcessElevated matches the token elevation", "[privilege]")
{
  CHECK(IsProcessElevated() == IsElevated());
}

TEST_CASE("EnableBackupPrivilege succeeds only in an elevated process", "[privilege]")
{
  const BackupPrivilegeScope scope;
  CAPTURE(IsElevated());
  // 失敗しても例外は出さず、結果はトークンの状態と一致する (best-effort)
  CHECK(scope.enabled() == IsPrivilegeEnabled(SE_BACKUP_NAME));
  CHECK(scope.enabled() == IsElevated());
}

TEST_CASE("The backup privilege lets a scan read a folder whose ACL denies access", "[privilege][scanner]")
{
  TempDir temp;
  const auto locked_path = temp.path() / L"locked";
  std::filesystem::create_directory(locked_path);
  CreateSizedFile(temp.path() / L"open.bin", 10);
  CreateSizedFile(locked_path / L"secret.bin", 20);
  const LockedFolder locked(locked_path);
  REQUIRE(locked.locked());

  const BackupPrivilegeScope scope;
  ScanPool pool(2);
  ScanJob job(pool, temp.path().wstring(), 1, nullptr, 0);
  job.Wait();
  const ScanResult result = job.Snapshot();
  CHECK(result.is_complete);
  CHECK(result.folder_count == 1);
  if (scope.enabled())
  {
    // 特権があれば ACL に関係なく列挙できる
    CHECK_FALSE(result.is_partial);
    CHECK(result.file_count == 2);
    CHECK(result.total_bytes == 30);
  }
  else
  {
    // 特権が無ければ読めない項目として「概算」になる (従来通り)
    CHECK(result.is_partial);
    CHECK(result.file_count == 1);
    CHECK(result.total_bytes == 10);
  }
}
