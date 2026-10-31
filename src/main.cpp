#include "app.hpp"

#include <windows.h>

#include <string_view>

namespace
{

// --renderer=gdi / --renderer=dcomp で描画方式を固定できる (既定は DirectComposition、使えなければ GDI)
hoversize::ui::OverlayRenderer ParseRenderer(std::wstring_view command_line)
{
  if (command_line.find(L"--renderer=gdi") != std::wstring_view::npos)
  {
    return hoversize::ui::OverlayRenderer::kGdi;
  }
  if (command_line.find(L"--renderer=dcomp") != std::wstring_view::npos)
  {
    return hoversize::ui::OverlayRenderer::kDirectComposition;
  }
  return hoversize::ui::OverlayRenderer::kAuto;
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

  int exit_code = 0;
  {
    hoversize::App app;
    exit_code = app.Run(instance, ParseRenderer(command_line ? command_line : L""));
  }
  CloseHandle(mutex);
  return exit_code;
}
