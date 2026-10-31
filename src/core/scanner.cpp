#include "core/scanner.hpp"

#include "core/path_util.hpp"

#include <chrono>
#include <utility>
#include <vector>

namespace hoversize::core
{

namespace
{

constexpr auto kProgressInterval = std::chrono::milliseconds(100);

bool IsDotEntry(const wchar_t* name) noexcept
{
  return name[0] == L'.' && (name[1] == L'\0' || (name[1] == L'.' && name[2] == L'\0'));
}

} // namespace

ScanJob::ScanJob(std::wstring root, uint32_t job_id, HWND notify_hwnd, UINT notify_message)
  : root_(std::move(root))
  , id_(job_id)
  , notify_hwnd_(notify_hwnd)
  , notify_message_(notify_message)
  , worker_([this](const std::stop_token& stop)
  {
    Run(stop);
  })
{
}

ScanResult ScanJob::Snapshot() const noexcept
{
  ScanResult result;
  result.total_bytes = total_bytes_.load(std::memory_order_relaxed);
  result.file_count = file_count_.load(std::memory_order_relaxed);
  result.folder_count = folder_count_.load(std::memory_order_relaxed);
  result.is_partial = partial_.load(std::memory_order_relaxed);
  return result;
}

void ScanJob::Publish(const ScanResult& result) noexcept
{
  total_bytes_.store(result.total_bytes, std::memory_order_relaxed);
  file_count_.store(result.file_count, std::memory_order_relaxed);
  folder_count_.store(result.folder_count, std::memory_order_relaxed);
  partial_.store(result.is_partial, std::memory_order_relaxed);
}

void ScanJob::Run(const std::stop_token& stop)
{
  ScanResult local;
  bool cancelled = false;
  auto last_notify = std::chrono::steady_clock::now();

  std::vector<std::wstring> pending;
  pending.push_back(ToExtendedLengthPath(root_));

  WIN32_FIND_DATAW data{};
  while (!pending.empty())
  {
    if (stop.stop_requested())
    {
      cancelled = true;
      break;
    }

    std::wstring dir = std::move(pending.back());
    pending.pop_back();

    HANDLE find = FindFirstFileExW(JoinPath(dir, L"*").c_str(), FindExInfoBasic, &data, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (find == INVALID_HANDLE_VALUE)
    {
      // 空のドライブ直下は ERROR_FILE_NOT_FOUND になる。それ以外 (アクセス拒否など) は概算扱い
      if (GetLastError() != ERROR_FILE_NOT_FOUND)
      {
        local.is_partial = true;
      }
      continue;
    }

    uint32_t entries = 0;
    do
    {
      if ((++entries & 0xFF) == 0 && stop.stop_requested())
      {
        cancelled = true;
        break;
      }
      if (IsDotEntry(data.cFileName))
      {
        continue;
      }

      if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
      {
        ++local.folder_count;
        // ジャンクション・シンボリックリンクは辿らない (二重計上と循環を防ぐ)
        if (!(data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
        {
          pending.push_back(JoinPath(dir, data.cFileName));
        }
      }
      else
      {
        ++local.file_count;
        local.total_bytes += (static_cast<uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
      }
    } while (FindNextFileW(find, &data));

    if (!cancelled && GetLastError() != ERROR_NO_MORE_FILES)
    {
      local.is_partial = true;
    }
    FindClose(find);
    if (cancelled)
    {
      break;
    }

    const auto now = std::chrono::steady_clock::now();
    if (now - last_notify >= kProgressInterval)
    {
      last_notify = now;
      Publish(local);
      PostMessageW(notify_hwnd_, notify_message_, id_, 0);
    }
  }

  Publish(local);
  cancelled_.store(cancelled, std::memory_order_release);
  finished_.store(true, std::memory_order_release);
  PostMessageW(notify_hwnd_, notify_message_, id_, 0);
}

} // namespace hoversize::core
