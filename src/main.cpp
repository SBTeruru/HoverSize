#include "app.hpp"
#include "core/trace.hpp"

#include <array>
#include <optional>
#include <string_view>

namespace
{

// --trace で、パス取得・表示・走査の時間と Explorer への呼び出し回数を %TEMP%\HoverSize-trace.log に書き出す
void EnableTrace(std::wstring_view command_line)
{
  if (command_line.find(L"--trace") == std::wstring_view::npos)
  {
    return;
  }
  std::array<wchar_t, MAX_PATH + 1> temp{};
  const DWORD length = GetTempPathW(static_cast<DWORD>(temp.size()), temp.data());
  if (length == 0 || length >= temp.size())
  {
    return;
  }
  hoversize::core::trace::Enable(std::wstring(temp.data(), length) + L"HoverSize-trace.log");
}

// --renderer=gdi / --renderer=dcomp で描画方式を固定できる (指定が無ければ config.json の renderer)
std::optional<hoversize::ui::OverlayRenderer> ParseRenderer(std::wstring_view command_line)
{
  if (command_line.find(L"--renderer=gdi") != std::wstring_view::npos)
  {
    return hoversize::ui::OverlayRenderer::kGdi;
  }
  if (command_line.find(L"--renderer=dcomp") != std::wstring_view::npos)
  {
    return hoversize::ui::OverlayRenderer::kDirectComposition;
  }
  return std::nullopt;
}

} // namespace

int WINAPI wWinMain(_In_ HINSTANCE instance, _In_opt_ HINSTANCE, _In_ PWSTR command_line, _In_ int)
{
  // 多重起動を防ぐ (同一セッション内)
  HANDLE mutex = CreateMutexW(nullptr, FALSE, L"Local\\HoverSize.SingleInstance");
  if (!mutex || GetLastError() == ERROR_ALREADY_EXISTS)
  {
    if (mutex)
    {
      CloseHandle(mutex);
    }
    return 0;
  }

  EnableTrace(command_line ? command_line : L"");
  int exit_code = 0;
  {
    hoversize::App app;
    exit_code = app.Run(instance, ParseRenderer(command_line ? command_line : L""));
  }
  CloseHandle(mutex);
  return exit_code;
}
