#pragma once

// ntdll.dll の Native API を実行時に取得して使うための宣言 (hoversize_core 内部専用)。
// winternl.h に無い / 不完全な定義はここで補う。

#include <windows.h>
#include <winternl.h>

namespace hoversize::core::nt
{

// FILE_INFORMATION_CLASS の値。winternl.h の列挙型には FileDirectoryInformation (1) しか無く、
// 範囲外の値を列挙型へキャストすると未定義動作になるので、ULONG のまま扱う (呼び出し規約上は同じ)
inline constexpr ULONG kFileFullDirectoryInformation = 2;
inline constexpr ULONG kFileIdExtdDirectoryInformation = 60;

// NtOpenFile の OpenOptions
inline constexpr ULONG kFileDirectoryFile = 0x00000001;
inline constexpr ULONG kFileSynchronousIoNonalert = 0x00000020;
inline constexpr ULONG kFileOpenForBackupIntent = 0x00004000;

inline constexpr NTSTATUS kStatusNoMoreFiles = static_cast<NTSTATUS>(0x80000006L);
inline constexpr NTSTATUS kStatusNoSuchFile = static_cast<NTSTATUS>(0xC000000FL);
inline constexpr NTSTATUS kStatusInvalidInfoClass = static_cast<NTSTATUS>(0xC0000003L);
inline constexpr NTSTATUS kStatusInvalidParameter = static_cast<NTSTATUS>(0xC000000DL);
inline constexpr NTSTATUS kStatusNotSupported = static_cast<NTSTATUS>(0xC00000BBL);

using NtOpenFileFn = NTSTATUS(NTAPI*)(PHANDLE file_handle, ACCESS_MASK desired_access, POBJECT_ATTRIBUTES object_attributes, PIO_STATUS_BLOCK io_status_block, ULONG share_access, ULONG open_options);
using NtQueryDirectoryFileExFn = NTSTATUS(NTAPI*)(HANDLE file_handle, HANDLE event, PIO_APC_ROUTINE apc_routine, PVOID apc_context, PIO_STATUS_BLOCK io_status_block, PVOID file_information, ULONG length, ULONG file_information_class, ULONG query_flags, PUNICODE_STRING file_name);

struct Api
{
  NtOpenFileFn open_file = nullptr; // NT 3.1 以降すべての Windows にある
  NtQueryDirectoryFileExFn query_directory_file_ex = nullptr; // Windows 10 1709 以降。無ければ nullptr
};

// 初回呼び出し時に ntdll.dll から解決する (ntdll はすべてのプロセスに読み込まれているので解放不要)
const Api& GetApi() noexcept;

// テスト用: GetApi() が返す Api を差し替える (返らない I/O の再現など)。nullptr で元に戻す。
// 走査していない間に呼ぶこと
void SetApiForTesting(const Api* api) noexcept;

} // namespace hoversize::core::nt
