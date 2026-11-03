#pragma once

#include <windows.h>

#include <array>
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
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
  bool timed_out = false; // 走査が制限時間を超えたので打ち切った (件数・サイズは途中までの概算)
  bool is_complete = false; // 全サブツリーを最後まで走査した (停止要求・制限時間・プールの破棄で止まったら false)
};

// 走査を省ける、最後まで読めたフォルダーの結果 (キャッシュの写し。ScanOptions::known_children)
struct KnownFolder
{
  std::array<uint8_t, 16> file_id{};
  uint64_t total_bytes = 0;
  uint64_t allocated_bytes = 0;
  uint32_t file_count = 0;
  uint32_t folder_count = 0;
  bool is_partial = false;
};

struct ScanOptions
{
  // false にすると NtQueryDirectoryFileEx を使わず GetFileInformationByHandleEx で列挙する (比較・テスト用)。
  // true でも NtQueryDirectoryFileEx が無い環境 (Windows 10 1709 より前) では自動的に後者を使う。
  bool use_native_api = true;
  // 1 つの走査で同時に使うスレッド数の上限。0 ならボリュームの種類から決める
  // (HDD: 1、ネットワーク: 4、SSD 等: プールのスレッド数)
  uint32_t max_workers = 0;
  // 走査の制限時間。超えたら走査を打ち切り、それまでの集計を概算として返す (ScanResult::timed_out)。0 なら無制限。
  // 1 回の I/O が返らない場合も、制限時間でその I/O を取り消して打ち切る
  std::chrono::milliseconds timeout{ 0 };
  // true なら、直下の子フォルダーのうち、配下を最後まで読み終えたものの結果を集める (ScanJob::TakeCompletedChildren)。
  // 親の走査が終わる前でも、止めた後でも、それまでに読み終えた子の結果は取り出せる。
  // 子の識別に FileID を使うので、FileID を返さないファイルシステム (FAT 等) では集めない
  bool collect_children = false;
  // 集める子の大きさの下限 (配下のファイル数 + フォルダー数)。小さい子は読み直してもすぐ終わるので集めない
  uint32_t child_min_entries = 1000;
  // 直下の子フォルダーのうち、ここに FileID があるものは配下を読まずにその値を足す (file_id の昇順に並べる)。
  // 中身が変わっていないことが保証できる結果 (変更を追跡しているボリュームで、追跡中に最後まで読んだもの) だけを渡す
  std::shared_ptr<const std::vector<KnownFolder>> known_children;
};

// 直下の子フォルダー 1 つ分の、最後まで読み終えた結果 (ScanOptions::collect_children)
struct ChildScanResult
{
  std::array<uint8_t, 16> file_id{}; // 子フォルダーの FileID (ボリュームのシリアル番号と組み合わせてキャッシュのキーにする)
  ScanResult stats; // is_complete = true。読めない項目があれば is_partial
};

namespace detail
{
struct ScanState;
}

// 走査用のスレッドプール。アプリ全体で 1 つ作り、すべての ScanJob で共有する。
// 待機中のスレッドはブロックしているので CPU を使わない。
class ScanPool
{
public:
  // thread_count = 0 なら論理プロセッサー数 (最大 8)
  explicit ScanPool(uint32_t thread_count = 0);
  // 実行中の走査に停止を要求し、すべてのスレッドの終了を待つ
  ~ScanPool();

  ScanPool(const ScanPool&) = delete;
  ScanPool& operator=(const ScanPool&) = delete;

  [[nodiscard]] uint32_t thread_count() const noexcept;

private:
  friend class ScanJob;
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

// 1 フォルダー分の非同期走査。生成と同時に pool で走査を始め、経過と完了を notify_hwnd へ
// notify_message (wParam = job_id) で通知する (notify_hwnd が nullptr なら通知しない)。経過の通知は 100ms 間隔に間引く。
class ScanJob
{
public:
  ScanJob(ScanPool& pool, std::wstring root, uint32_t job_id, HWND notify_hwnd, UINT notify_message, const ScanOptions& options = {});
  // 停止を要求する。走査スレッドの終了は待たない (走査の状態はスレッド側が使い終わるまで残る)
  ~ScanJob();

  ScanJob(const ScanJob&) = delete;
  ScanJob& operator=(const ScanJob&) = delete;

  [[nodiscard]] uint32_t id() const noexcept
  {
    return id_;
  }

  // 走査はディレクトリごと (および列挙バッファーごと) に停止要求を確認する。
  // 1 回の I/O が返らない (応答しないネットワークドライブ等) 場合も、その I/O を取り消して終わらせる
  void RequestStop() noexcept;
  [[nodiscard]] bool IsFinished() const noexcept;
  // 停止要求やプールの破棄で中断した (制限時間による打ち切りは中断ではなく、概算の結果として終了する)
  [[nodiscard]] bool IsCancelled() const noexcept;
  // 走査の終了 (完了・中断) まで待つ。テスト・ベンチマーク用 (UI スレッドからは呼ばない)
  void Wait() const noexcept;
  [[nodiscard]] ScanResult Snapshot() const;
  // 前回の呼び出しより後に読み終えた直下の子フォルダーの結果 (ScanOptions::collect_children)。走査中・終了後・停止後に呼べる
  [[nodiscard]] std::vector<ChildScanResult> TakeCompletedChildren();
  // 配下を読まずに ScanOptions::known_children の値を使った直下の子の数 (計測用)
  [[nodiscard]] uint32_t ReusedChildren() const noexcept;

private:
  std::shared_ptr<detail::ScanState> state_;
  uint32_t id_;
};

} // namespace hoversize::core
