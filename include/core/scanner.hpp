#pragma once

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>

namespace hoversize::core
{

// 子フォルダー名を保持する最大数
inline constexpr size_t kMaxChildFolderNames = 3;

// フォルダー配下の集計値
struct ScanResult
{
  uint64_t total_bytes = 0; // 論理サイズ (EndOfFile) の合計
  uint64_t allocated_bytes = 0; // ディスク上のサイズ (AllocationSize) の合計
  uint32_t file_count = 0;
  uint32_t folder_count = 0;
  std::vector<std::wstring> child_folder_names; // 直下の子フォルダー名 (見つかった順に最大 kMaxChildFolderNames 個)
  bool has_more_child_folders = false; // 直下の子フォルダーが kMaxChildFolderNames 個より多い
  bool is_partial = false; // アクセスできない項目があり、実際より少ない可能性がある
};

// 1 フォルダー分の非同期走査 (GetFileInformationByHandleEx によるバッファー一括列挙、単一スレッド)。
// 生成と同時に専用スレッドで走査を始め、経過と完了を notify_hwnd へ
// notify_message (wParam = job_id) で通知する。経過の通知は 100ms 間隔に間引く。
class ScanJob
{
public:
  ScanJob(std::wstring root, uint32_t job_id, HWND notify_hwnd, UINT notify_message);

  ScanJob(const ScanJob&) = delete;
  ScanJob& operator=(const ScanJob&) = delete;

  uint32_t id() const noexcept
  {
    return id_;
  }

  // 走査ループはディレクトリごと (および列挙バッファーごと) に停止要求を確認する
  void RequestStop() noexcept
  {
    worker_.request_stop();
  }

  bool IsFinished() const noexcept
  {
    return finished_.load(std::memory_order_acquire);
  }

  bool IsCancelled() const noexcept
  {
    return cancelled_.load(std::memory_order_acquire);
  }

  ScanResult Snapshot() const;

private:
  void Run(const std::stop_token& stop);
  void Publish(const ScanResult& result) noexcept;

  std::wstring root_;
  uint32_t id_;
  HWND notify_hwnd_;
  UINT notify_message_;

  std::atomic<uint64_t> total_bytes_{ 0 };
  std::atomic<uint64_t> allocated_bytes_{ 0 };
  std::atomic<uint32_t> file_count_{ 0 };
  std::atomic<uint32_t> folder_count_{ 0 };
  std::atomic<bool> partial_{ false };
  std::atomic<bool> cancelled_{ false };
  std::atomic<bool> finished_{ false };

  // 直下の列挙が終わった時点で一度だけ書き込み、child_folders_ready_ で公開する
  std::vector<std::wstring> child_folder_names_;
  bool has_more_child_folders_ = false;
  std::atomic<bool> child_folders_ready_{ false };

  // 最後に宣言する: 他のメンバーの初期化後に起動し、破棄時は最初に停止要求と join を行う
  std::jthread worker_;
};

} // namespace hoversize::core
