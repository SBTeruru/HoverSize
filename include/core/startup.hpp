#pragma once

#include <windows.h>

#include <string>

namespace hoversize::core
{

// Windows 起動時の自動実行の登録先。既定は HKCU\Software\Microsoft\Windows\CurrentVersion\Run の "HoverSize"
// (テストでは別のキーを指定して、実際の自動実行の設定に触れないようにする)
struct StartupRegistration
{
  HKEY root = HKEY_CURRENT_USER;
  std::wstring subkey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
  std::wstring value_name = L"HoverSize";
};

// 登録されているか (登録されているコマンドが何であっても true)
bool IsStartupEnabled(const StartupRegistration& registration = {});
// 登録されているコマンド。登録されていなければ空
std::wstring StartupCommand(const StartupRegistration& registration = {});
// command (例: "\"C:\\Tools\\HoverSize.exe\"") を登録する / 登録を消す。成功したら true
bool EnableStartup(const std::wstring& command, const StartupRegistration& registration = {});
bool DisableStartup(const StartupRegistration& registration = {});

// 実行中の exe を起動するコマンド (パスを引用符で囲む)
std::wstring CurrentExecutableCommand();

} // namespace hoversize::core
