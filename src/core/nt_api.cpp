#include "nt_api.hpp"

#include <atomic>

namespace hoversize::core::nt
{

namespace
{

std::atomic<const Api*> g_test_api{ nullptr };

template <typename Fn>
Fn Resolve(HMODULE module, const char* name) noexcept
{
  return reinterpret_cast<Fn>(GetProcAddress(module, name));
}

} // namespace

const Api& GetApi() noexcept
{
  if (const Api* test_api = g_test_api.load(std::memory_order_acquire))
  {
    return *test_api;
  }
  static const Api api = []
  {
    Api resolved;
    if (HMODULE ntdll = GetModuleHandleW(L"ntdll.dll"))
    {
      resolved.open_file = Resolve<NtOpenFileFn>(ntdll, "NtOpenFile");
      resolved.query_directory_file_ex = Resolve<NtQueryDirectoryFileExFn>(ntdll, "NtQueryDirectoryFileEx");
    }
    return resolved;
  }();
  return api;
}

void SetApiForTesting(const Api* api) noexcept
{
  g_test_api.store(api, std::memory_order_release);
}

} // namespace hoversize::core::nt
