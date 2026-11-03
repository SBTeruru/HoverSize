#pragma once

#include <windows.h>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace hoversize::core
{

// 単一ファイルのメタデータ (ファイルにホバーしたときに表示する)
struct FileInfo
{
  uint64_t size = 0; // 論理サイズ (EndOfFile)
  uint64_t allocated_bytes = 0; // ディスク上のサイズ (AllocationSize)
  FILETIME last_write_time{}; // 更新日時 (UTC)
  std::wstring type_name; // 種類 (例: 「テキスト ドキュメント」)。取得できなければ空
  std::wstring extension; // 拡張子 (例: 「.txt」)。無ければ空
};

// ディレクトリ走査をせず、ファイル 1 つのメタデータだけを取得する。
// 属性の読み取り権限だけで開くので、中身を読めないファイルや OneDrive のオンライン専用ファイルでも
// 内容のダウンロードは起きない。取得できなければ nullopt
std::optional<FileInfo> QueryFileInfo(const std::wstring& path);

// 拡張子を非表示にしているエクスプローラーの表示名 (例: 「note」) から、folder 内の実際のファイル (例: 「note.txt」) を探す。
// 「表示名 + 拡張子 1 つ」に当たるファイルをすべて返す (フォルダーは含めない)
std::vector<std::wstring> FindFilesByStem(const std::wstring& folder, const std::wstring& stem);

// エクスプローラーの「種類」列と同じ種類名 (例: 「ファイル フォルダー」「ショートカット」)。
// ファイルの中身は読まない (属性と拡張子から引く)。取得できなければ空
std::wstring ShellTypeName(const std::wstring& path);

// フォルダーへのリンク (ディレクトリのシンボリックリンク・ジャンクション) か。走査はリンク先に対して行われる。
// ボリュームのマウントポイント (ドライブをフォルダーにマウントしたもの) と、OneDrive などのクラウドファイル・
// 重複除去などそれ以外のリパースポイントは、普通のフォルダーとして扱う (false)
bool IsFolderLink(const std::wstring& path);

// エクスプローラーに表示される名前 (拡張子の表示設定・常に拡張子を隠す種類 (.lnk 等)・desktop.ini による名前を反映する)。
// 取得できなければ空
std::wstring ShellDisplayName(const std::wstring& path);

} // namespace hoversize::core
