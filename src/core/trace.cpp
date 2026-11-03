#include "core/trace.hpp"

#include <atomic>
#include <format>
#include <mutex>

namespace hoversize::core::trace
{

namespace
{

std::atomic<bool> g_enabled{ false };
std::mutex g_mutex;
HANDLE g_file = INVALID_HANDLE_VALUE; // g_mutex で守る。プロセスの終了まで開いたまま
thread_local uint32_t t_explorer_calls = 0;

int64_t Frequency() noexcept
{
  static const int64_t frequency = []
  {
    LARGE_INTEGER value{};
    QueryPerformanceFrequency(&value);
    return value.QuadPart;
  }();
  return frequency;
}

} // namespace

void Enable(const std::wstring& path)
{
  std::scoped_lock lock(g_mutex);
  if (g_file != INVALID_HANDLE_VALUE)
  {
    return;
  }
  g_file = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  g_enabled.store(g_file != INVALID_HANDLE_VALUE, std::memory_order_release);
}

bool Enabled() noexcept
{
  return g_enabled.load(std::memory_order_acquire);
}

void Write(std::wstring_view line)
{
  if (!Enabled())
  {
    return;
  }
  SYSTEMTIME now{};
  GetLocalTime(&now);
  const std::wstring text = std::format(L"{:02}:{:02}:{:02}.{:03} {}\r\n", now.wHour, now.wMinute, now.wSecond, now.wMilliseconds, line);
  const int bytes = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
  std::string utf8(static_cast<size_t>(bytes), '\0');
  WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), utf8.data(), bytes, nullptr, nullptr);

  std::scoped_lock lock(g_mutex);
  DWORD written = 0;
  WriteFile(g_file, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr);
}

int64_t Now() noexcept
{
  LARGE_INTEGER value{};
  QueryPerformanceCounter(&value);
  return value.QuadPart;
}

double ElapsedMs(int64_t from, int64_t to) noexcept
{
  return static_cast<double>(to - from) * 1000.0 / static_cast<double>(Frequency());
}

uint32_t ExplorerCalls() noexcept
{
  return t_explorer_calls;
}

void CountExplorerCall() noexcept
{
  ++t_explorer_calls;
}

HRESULT Counted(HRESULT hr) noexcept
{
  CountExplorerCall();
  return hr;
}

void Stages::Reset() noexcept
{
  stages_.clear();
  if (!Enabled())
  {
    return;
  }
  start_ = last_ = Now();
  start_calls_ = last_calls_ = ExplorerCalls();
}

void Stages::Mark(std::wstring_view name)
{
  if (!Enabled())
  {
    return;
  }
  const int64_t now = Now();
  const uint32_t calls = ExplorerCalls();
  stages_ += std::format(L" {}={:.2f}ms/{}", name, ElapsedMs(last_, now), calls - last_calls_);
  last_ = now;
  last_calls_ = calls;
}

std::wstring Stages::Format() const
{
  return std::format(L"total={:.2f}ms calls={} |{}", ElapsedMs(start_, last_), last_calls_ - start_calls_, stages_);
}

} // namespace hoversize::core::trace
