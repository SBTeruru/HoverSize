#include "app.hpp"

#include <windows.h>

int WINAPI wWinMain(_In_ HINSTANCE instance, _In_opt_ HINSTANCE, _In_ PWSTR, _In_ int)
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
    exit_code = app.Run(instance);
  }
  CloseHandle(mutex);
  return exit_code;
}
