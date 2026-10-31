#include "nt_api.hpp"

namespace hoversize::core::nt
{

namespace
{

template <typename Fn>
Fn Resolve(HMODULE module, const char* name) noexcept
{
  return reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(module, name)));
}

} // namespace

const Api& GetApi() noexcept
{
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

} // namespace hoversize::core::nt
