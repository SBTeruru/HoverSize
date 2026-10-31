// テストのエントリーポイント。Debug ビルドでは MSVC CRT のデバッグヒープでメモリリークを検出し、
// テストの実行中に確保して解放されなかったブロックが 1 つ (1 バイト) でもあれば、テストが成功していても終了コードを 1 にする。
//
// * テストの登録 (静的初期化) で確保したメモリは実行前のチェックポイントより前なので、リークとして数えない
// * 「ヒープの合計サイズの増減」では判定しない。実行中に、実行前から確保されていたメモリが解放されると相殺されて、
//   リークを見逃すため (実測)。チェックポイント以降に確保されてまだ生きているブロックを 1 つずつ数える
// * Catch2 のセッションは別スレッドで実行し、スレッドの終了後に確認する。Catch2 はメッセージ (CAPTURE 等) を
//   thread_local の変数に持っていて、メインスレッドで実行するとプロセスの終了まで解放されず、リークに見えるため (実測)
// * ctest は catch_discover_tests でテストケースごとにプロセスを起動するので、リークはテストケース単位で検出される
// * Release ビルドにはデバッグヒープが無いので検出しない。ASan ビルドでは確保が ASan に置き換わり、
//   デバッグヒープを通らないので検出できない (MSVC の ASan はリーク検出に対応していない)

#include <catch2/catch_session.hpp>

#include <crtdbg.h>
#include <cstdio>
#include <cstring>
#include <exception>
#include <print>
#include <thread>

namespace
{

#ifdef _DEBUG
int leaked_blocks = 0;

// _CrtMemDumpAllObjectsSince は 1 ブロックごとに「{番号} 」「normal block at 0x…, N bytes long.」を分けて出力する。
// 後者を数える
int __cdecl CountLeakedBlocks(int report_type, char* message, int* return_value)
{
  if (report_type == _CRT_WARN && message && (std::strstr(message, "normal block at ") || std::strstr(message, "client block at ")))
  {
    ++leaked_blocks;
  }
  *return_value = 0;
  return 0; // 0 (FALSE) を返すと、通常の出力 (デバッガー出力) も行われる
}

// チェックポイント以降に確保されて、まだ解放されていないブロックの数
int CountBlocksAllocatedSince(const _CrtMemState& checkpoint)
{
  leaked_blocks = 0;
  _CrtSetReportMode(_CRT_WARN, _CRTDBG_MODE_DEBUG);
  _CrtSetReportHook2(_CRT_RPTHOOK_INSTALL, CountLeakedBlocks);
  _CrtMemDumpAllObjectsSince(&checkpoint);
  _CrtSetReportHook2(_CRT_RPTHOOK_REMOVE, CountLeakedBlocks);
  return leaked_blocks;
}
#endif

int RunTests(int argc, char* argv[])
{
#ifdef _DEBUG
  _CrtSetDbgFlag(_CRTDBG_ALLOC_MEM_DF | _CRTDBG_LEAK_CHECK_DF);
  _CrtMemState before{};
  _CrtMemCheckpoint(&before);
#endif

  int result = 0;
  std::thread runner([&result, argc, argv]
  {
    Catch::Session session;
    result = session.run(argc, argv);
  });
  runner.join();

#ifdef _DEBUG
  if (const int blocks = CountBlocksAllocatedSince(before); blocks > 0)
  {
    std::println(stderr, "Memory leak detected: {} block(s) allocated during the tests were not freed", blocks);
    // リークしたブロック (確保の通し番号・サイズ・先頭の内容) を標準エラーへ出す。
    // 通し番号は _CrtSetBreakAlloc に渡すと、その確保の時点でデバッガーを止められる
    _CrtSetReportMode(_CRT_WARN, _CRTDBG_MODE_FILE | _CRTDBG_MODE_DEBUG);
    _CrtSetReportFile(_CRT_WARN, _CRTDBG_FILE_STDERR);
    _CrtMemDumpAllObjectsSince(&before);
    if (result == 0)
    {
      result = 1;
    }
  }
#endif
  return result;
}

} // namespace

int main(int argc, char* argv[])
{
  // スレッドの作成などで例外が出たら、テストの失敗として終了コード 2 を返す
  try
  {
    return RunTests(argc, argv);
  }
  catch (const std::exception& error)
  {
    std::fputs(error.what(), stderr);
    return 2;
  }
  catch (...)
  {
    return 2;
  }
}
