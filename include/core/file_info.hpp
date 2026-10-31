#pragma once

#include <windows.h>

#include <cstdint>
#include <optional>
#include <string>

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
// 「表示名 + 拡張子 1 つ」に当たるファイルがちょうど 1 つのときだけ返す (0 個・複数なら nullopt)
std::optional<std::wstring> FindFileByStem(const std::wstring& folder, const std::wstring& stem);

} // namespace hoversize::core
