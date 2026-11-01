#pragma once

#include <windows.h>

namespace hoversize::core
{

// プロセスのトークンの特権を有効 / 無効にする。成功したら true。
// トークンに無い特権 (昇格していないプロセスの SeBackupPrivilege など) は有効にできないので false
bool SetPrivilege(const wchar_t* name, bool enable);
// プロセスのトークンで特権が有効か
bool IsPrivilegeEnabled(const wchar_t* name);

// 管理者として実行されている (UAC で昇格したトークンで動いている) か
bool IsProcessElevated();

// バックアップ特権 (SeBackupPrivilege) を有効にしてみる。有効にできたら true。
// 有効なら、走査でディレクトリを開くとき (FILE_FLAG_BACKUP_SEMANTICS / FILE_OPEN_FOR_BACKUP_INTENT) に ACL の読み取り制限を越えられる。
// 昇格したプロセス (管理者として実行) でしか有効にできない。失敗しても今まで通り動く (読めない項目は「概算」になる)
bool EnableBackupPrivilege();

} // namespace hoversize::core
