#include "core/scanner.hpp"

#include "core/path_util.hpp"

#include <chrono>
#include <cstddef>
#include <memory>
#include <string_view>
#include <utility>

namespace hoversize::core
{

namespace
{

constexpr auto kProgressInterval = std::chrono::milliseconds(100);
// ネットワークドライブ (SMB) で 1 回に返せる上限に合わせる
constexpr DWORD kDirectoryBufferSize = 64 * 1024;

bool IsDotEntry(std::wstring_view name) noexcept
{
  return name == L"." || name == L"..";
}

// FILE_ID_EXTD_DIR_INFO / FILE_FULL_DIR_INFO の共通部分
struct DirEntry
{
  DWORD attributes;
  uint64_t size;
  uint64_t allocated;
  std::wstring_view name;
};

// 列挙バッファー内のエントリを順に fn へ渡す
template <typename Info, typename Fn>
void ForEachEntry(const std::byte* buffer, Fn&& fn)
{
  for (const std::byte* cursor = buffer;;)
  {
    const auto* info = reinterpret_cast<const Info*>(cursor);
    fn(DirEntry{ info->FileAttributes, static_cast<uint64_t>(info->EndOfFile.QuadPart), static_cast<uint64_t>(info->AllocationSize.QuadPart), std::wstring_view(info->FileName, info->FileNameLength / sizeof(WCHAR)) });
    if (info->NextEntryOffset == 0)
    {
      break;
    }
    cursor += info->NextEntryOffset;
  }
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

ScanResult ScanJob::Snapshot() const
{
  ScanResult result;
  result.total_bytes = total_bytes_.load(std::memory_order_relaxed);
  result.allocated_bytes = allocated_bytes_.load(std::memory_order_relaxed);
  result.file_count = file_count_.load(std::memory_order_relaxed);
  result.folder_count = folder_count_.load(std::memory_order_relaxed);
  result.is_partial = partial_.load(std::memory_order_relaxed);
  if (child_folders_ready_.load(std::memory_order_acquire))
  {
    result.child_folder_names = child_folder_names_;
    result.has_more_child_folders = has_more_child_folders_;
  }
  return result;
}

void ScanJob::Publish(const ScanResult& result) noexcept
{
  total_bytes_.store(result.total_bytes, std::memory_order_relaxed);
  allocated_bytes_.store(result.allocated_bytes, std::memory_order_relaxed);
  file_count_.store(result.file_count, std::memory_order_relaxed);
  folder_count_.store(result.folder_count, std::memory_order_relaxed);
  partial_.store(result.is_partial, std::memory_order_relaxed);
}

void ScanJob::Run(const std::stop_token& stop)
{
  ScanResult local;
  bool cancelled = false;
  bool is_root = true;
  auto last_notify = std::chrono::steady_clock::now();

  // new[] は 16 バイト境界に揃う (GetFileInformationByHandleEx の要件は 8 バイト境界)
  const auto buffer = std::make_unique<std::byte[]>(kDirectoryBufferSize);
  // FileID (128bit) 付きの FileIdExtdDirectoryInfo を優先し、対応しない FS (FAT 等) では FileFullDirectoryInfo を使う
  FILE_INFO_BY_HANDLE_CLASS info_class = FileIdExtdDirectoryInfo;

  std::vector<std::wstring> pending;
  pending.push_back(ToExtendedLengthPath(root_));

  while (!pending.empty())
  {
    if (stop.stop_requested())
    {
      cancelled = true;
      break;
    }

    std::wstring dir = std::move(pending.back());
    pending.pop_back();

    const auto on_entry = [&](const DirEntry& entry)
    {
      if (IsDotEntry(entry.name))
      {
        return;
      }
      if (entry.attributes & FILE_ATTRIBUTE_DIRECTORY)
      {
        ++local.folder_count;
        if (is_root)
        {
          if (local.child_folder_names.size() < kMaxChildFolderNames)
          {
            local.child_folder_names.emplace_back(entry.name);
          }
          else
          {
            local.has_more_child_folders = true;
          }
        }
        // ジャンクション・シンボリックリンクは辿らない (二重計上と循環を防ぐ)
        if (!(entry.attributes & FILE_ATTRIBUTE_REPARSE_POINT))
        {
          pending.push_back(JoinPath(dir, entry.name));
        }
      }
      else
      {
        ++local.file_count;
        local.total_bytes += entry.size;
        local.allocated_bytes += entry.allocated;
      }
    };

    HANDLE handle = CreateFileW(dir.c_str(), FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
    {
      local.is_partial = true;
    }
    else
    {
      while (true)
      {
        if (!GetFileInformationByHandleEx(handle, info_class, buffer.get(), kDirectoryBufferSize))
        {
          const DWORD error = GetLastError();
          if (error == ERROR_NO_MORE_FILES)
          {
            break;
          }
          if (info_class == FileIdExtdDirectoryInfo && (error == ERROR_INVALID_PARAMETER || error == ERROR_NOT_SUPPORTED || error == ERROR_INVALID_FUNCTION))
          {
            // 失敗した呼び出しでは列挙位置が進まないので、同じハンドルのまま切り替えられる
            info_class = FileFullDirectoryInfo;
            continue;
          }
          local.is_partial = true;
          break;
        }

        if (info_class == FileIdExtdDirectoryInfo)
        {
          ForEachEntry<FILE_ID_EXTD_DIR_INFO>(buffer.get(), on_entry);
        }
        else
        {
          ForEachEntry<FILE_FULL_DIR_INFO>(buffer.get(), on_entry);
        }
        if (stop.stop_requested())
        {
          cancelled = true;
          break;
        }
      }
      CloseHandle(handle);
    }

    if (is_root)
    {
      // 直下の列挙が終わった時点で子フォルダー名を公開する (以降は書き換えない)
      is_root = false;
      child_folder_names_ = local.child_folder_names;
      has_more_child_folders_ = local.has_more_child_folders;
      child_folders_ready_.store(true, std::memory_order_release);
    }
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
