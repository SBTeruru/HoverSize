#include "core/startup.hpp"

#include <array>

namespace hoversize::core
{

bool IsStartupEnabled(const StartupRegistration& registration)
{
  return !StartupCommand(registration).empty();
}

std::wstring StartupCommand(const StartupRegistration& registration)
{
  DWORD size = 0;
  if (RegGetValueW(registration.root, registration.subkey.c_str(), registration.value_name.c_str(), RRF_RT_REG_SZ, nullptr, nullptr, &size) != ERROR_SUCCESS || size < sizeof(wchar_t))
  {
    return {};
  }
  std::wstring command(size / sizeof(wchar_t), L'\0');
  if (RegGetValueW(registration.root, registration.subkey.c_str(), registration.value_name.c_str(), RRF_RT_REG_SZ, nullptr, command.data(), &size) != ERROR_SUCCESS)
  {
    return {};
  }
  command.resize(wcsnlen(command.c_str(), command.size()));
  return command;
}

bool EnableStartup(const std::wstring& command, const StartupRegistration& registration)
{
  const auto bytes = static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t));
  return RegSetKeyValueW(registration.root, registration.subkey.c_str(), registration.value_name.c_str(), REG_SZ, command.c_str(), bytes) == ERROR_SUCCESS;
}

bool DisableStartup(const StartupRegistration& registration)
{
  const LSTATUS status = RegDeleteKeyValueW(registration.root, registration.subkey.c_str(), registration.value_name.c_str());
  return status == ERROR_SUCCESS || status == ERROR_FILE_NOT_FOUND;
}

std::wstring CurrentExecutableCommand()
{
  std::array<wchar_t, 32768> path{};
  const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
  if (length == 0 || length >= path.size())
  {
    return {};
  }
  return L"\"" + std::wstring(path.data(), length) + L"\"";
}

} // namespace hoversize::core
