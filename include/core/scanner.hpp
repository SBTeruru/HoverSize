#pragma once

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <stop_token>
#include <string>
#include <thread>

namespace hoversize::core
{

// フォルダー配下の集計値
struct ScanResult
{
  uint64_t total_bytes = 0;
  uint32_t file_count = 0;
  uint32_t folder_count = 0;
  bool is_partial = false; // アクセスできない項目があり、実際より少ない可能性がある
};

// 1 フォルダー分の非同期走査 (Phase 1: FindFirstFileExW による単一スレッド走査)。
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

  // 走査ループはディレクトリごと (および 256 エントリごと) に停止要求を確認する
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

  ScanResult Snapshot() const noexcept;

private:
  void Run(const std::stop_token& stop);
  void Publish(const ScanResult& result) noexcept;

  std::wstring root_;
  uint32_t id_;
  HWND notify_hwnd_;
  UINT notify_message_;

  std::atomic<uint64_t> total_bytes_{ 0 };
  std::atomic<uint32_t> file_count_{ 0 };
  std::atomic<uint32_t> folder_count_{ 0 };
  std::atomic<bool> partial_{ false };
  std::atomic<bool> cancelled_{ false };
  std::atomic<bool> finished_{ false };

  // 最後に宣言する: 他のメンバーの初期化後に起動し、破棄時は最初に停止要求と join を行う
  std::jthread worker_;
};

} // namespace hoversize::core
