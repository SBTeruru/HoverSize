#pragma once

// 計測用のログ (起動引数 --trace のときだけ有効)。
// ホバー 1 回ごとに、パス取得の各段階の時間と Explorer へのプロセス間呼び出しの回数、表示・走査の時間を 1 行ずつ書き出す。
// 有効でなければ何も書かず、時間も取らない (呼び出し回数の加算だけはスレッドローカル変数への加算なので常に行う)

#include <windows.h>

#include <cstdint>
#include <string>
#include <string_view>

namespace hoversize::core::trace
{

// path に追記で書き出し始める。開けなければ有効にしない
void Enable(const std::wstring& path);
[[nodiscard]] bool Enabled() noexcept;
// 「時:分:秒.ミリ秒 」を先頭に付けて 1 行書く (UTF-8、CRLF)。有効でなければ何もしない
void Write(std::wstring_view line);

// QueryPerformanceCounter の値と、2 つの値の差 (ミリ秒)
[[nodiscard]] int64_t Now() noexcept;
[[nodiscard]] double ElapsedMs(int64_t from, int64_t to) noexcept;

// このスレッドで行った Explorer へのプロセス間呼び出しの累計
[[nodiscard]] uint32_t ExplorerCalls() noexcept;
// Explorer へのプロセス間呼び出しを 1 回数え、結果をそのまま返す (例: if (FAILED(Counted(view->Item(...)))))
HRESULT Counted(HRESULT hr) noexcept;
void CountExplorerCall() noexcept;

// 区間ごとの時間と呼び出し回数を集める。Mark(名前) で、前の Mark (または Reset) からの区間を閉じる
class Stages
{
public:
  void Reset() noexcept;
  void Mark(std::wstring_view name);
  // 例: 「total=3.21ms calls=7 | uia=1.10ms/2 folder=0.80ms/3」
  [[nodiscard]] std::wstring Format() const;

private:
  int64_t start_ = 0;
  int64_t last_ = 0;
  uint32_t start_calls_ = 0;
  uint32_t last_calls_ = 0;
  std::wstring stages_;
};

} // namespace hoversize::core::trace
