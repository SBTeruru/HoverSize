#include "core/privilege.hpp"

#include <memory>

namespace hoversize::core
{

namespace
{

struct HandleCloser
{
  void operator()(HANDLE handle) const noexcept
  {
    CloseHandle(handle);
  }
};

using UniqueHandle = std::unique_ptr<void, HandleCloser>;

UniqueHandle OpenOwnToken(DWORD access) noexcept
{
  HANDLE token = nullptr;
  if (!OpenProcessToken(GetCurrentProcess(), access, &token))
  {
    return nullptr;
  }
  return UniqueHandle(token);
}

} // namespace

bool SetPrivilege(const wchar_t* name, bool enable)
{
  LUID luid{};
  if (!LookupPrivilegeValueW(nullptr, name, &luid))
  {
    return false;
  }
  const UniqueHandle token = OpenOwnToken(TOKEN_ADJUST_PRIVILEGES);
  if (!token)
  {
    return false;
  }
  TOKEN_PRIVILEGES privileges{};
  privileges.PrivilegeCount = 1;
  privileges.Privileges[0].Luid = luid;
  privileges.Privileges[0].Attributes = enable ? SE_PRIVILEGE_ENABLED : 0;
  // トークンに無い特権を指定しても AdjustTokenPrivileges 自体は成功し、GetLastError() が ERROR_NOT_ALL_ASSIGNED になる
  return AdjustTokenPrivileges(token.get(), FALSE, &privileges, sizeof(privileges), nullptr, nullptr) && GetLastError() == ERROR_SUCCESS;
}

bool IsPrivilegeEnabled(const wchar_t* name)
{
  LUID luid{};
  if (!LookupPrivilegeValueW(nullptr, name, &luid))
  {
    return false;
  }
  const UniqueHandle token = OpenOwnToken(TOKEN_QUERY);
  if (!token)
  {
    return false;
  }
  DWORD size = 0;
  GetTokenInformation(token.get(), TokenPrivileges, nullptr, 0, &size);
  if (size == 0)
  {
    return false;
  }
  const auto buffer = std::make_unique_for_overwrite<std::byte[]>(size);
  if (!GetTokenInformation(token.get(), TokenPrivileges, buffer.get(), size, &size))
  {
    return false;
  }
  const auto* privileges = reinterpret_cast<const TOKEN_PRIVILEGES*>(buffer.get());
  for (DWORD i = 0; i < privileges->PrivilegeCount; ++i)
  {
    const LUID_AND_ATTRIBUTES& entry = privileges->Privileges[i];
    if (entry.Luid.LowPart == luid.LowPart && entry.Luid.HighPart == luid.HighPart)
    {
      return (entry.Attributes & SE_PRIVILEGE_ENABLED) != 0;
    }
  }
  return false;
}

bool IsProcessElevated()
{
  const UniqueHandle token = OpenOwnToken(TOKEN_QUERY);
  if (!token)
  {
    return false;
  }
  TOKEN_ELEVATION elevation{};
  DWORD size = 0;
  return GetTokenInformation(token.get(), TokenElevation, &elevation, sizeof(elevation), &size) && elevation.TokenIsElevated != 0;
}

bool EnableBackupPrivilege()
{
  return SetPrivilege(SE_BACKUP_NAME, true);
}

} // namespace hoversize::core
