#pragma once

// テスト・ベンチマーク用のファイルツリー作成ヘルパー

#include <windows.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace hoversize::testing
{

// 内容を書かずにサイズだけ確保したファイルを作る (書き込むより速い)
inline void CreateSizedFile(const std::filesystem::path& path, uint64_t size)
{
  HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE)
  {
    throw std::runtime_error(std::format("CreateFileW failed: {}", GetLastError()));
  }
  LARGE_INTEGER end{};
  end.QuadPart = static_cast<LONGLONG>(size);
  const BOOL ok = SetFilePointerEx(file, end, nullptr, FILE_BEGIN) && SetEndOfFile(file);
  CloseHandle(file);
  if (!ok)
  {
    throw std::runtime_error("SetEndOfFile failed");
  }
}

// optional の値を取り出す。値が無ければ例外でテストを失敗させる
// (Catch2 の REQUIRE は clang-tidy の bugprone-unchecked-optional-access に検査済みと見なされないため)
template <typename T>
const T& Unwrap(const std::optional<T>& value)
{
  if (!value)
  {
    throw std::runtime_error("optional has no value");
  }
  return *value;
}

// ポインターの指す値を取り出す。nullptr なら例外でテストを失敗させる
template <typename T>
const T& Unwrap(const T* value)
{
  if (!value)
  {
    throw std::runtime_error("pointer is null");
  }
  return *value;
}

// ジャンクションを作る (管理者権限は不要)
inline void CreateJunction(const std::filesystem::path& link, const std::filesystem::path& target)
{
  const std::wstring command = std::format(L"mklink /J \"{}\" \"{}\" >nul", link.wstring(), target.wstring());
  if (_wsystem(command.c_str()) != 0)
  {
    throw std::runtime_error("mklink /J failed");
  }
}

// テストごとの一時フォルダー。破棄時に中身ごと削除する
class TempDir
{
public:
  TempDir()
  {
    static std::atomic<uint32_t> counter{ 0 };
    path_ = std::filesystem::temp_directory_path() / L"HoverSizeTests" / std::format(L"{}-{}", GetCurrentProcessId(), counter++);
    std::filesystem::remove_all(path_);
    std::filesystem::create_directories(path_);
  }

  ~TempDir()
  {
    // 後片付けの失敗 (使用中のファイルなど) はテストの結果に影響させない
    try
    {
      std::error_code error;
      std::filesystem::remove_all(path_, error);
    }
    catch (...)
    {
      OutputDebugStringW(L"HoverSize tests: failed to remove a temporary directory");
    }
  }

  TempDir(const TempDir&) = delete;
  TempDir& operator=(const TempDir&) = delete;

  [[nodiscard]] const std::filesystem::path& path() const noexcept
  {
    return path_;
  }

private:
  std::filesystem::path path_;
};

// フォルダーの DACL を空 (誰にもアクセスを許さない) にし、破棄で元の DACL に戻す (TempDir が消せるように)。
// 所有者は DACL に関係なく DACL を書き換えられる。
// SetNamedSecurityInfoW は中のファイルにも継承を伝える (ファイルの DACL まで空になり、後で消せなくなる) ので、
// 継承を伝えない SetFileSecurityW でフォルダー自身の DACL だけを書き換える
class LockedFolder
{
public:
  explicit LockedFolder(std::filesystem::path path)
    : path_(std::move(path))
  {
    DWORD size = 0;
    GetFileSecurityW(path_.c_str(), DACL_SECURITY_INFORMATION, nullptr, 0, &size);
    original_.resize(size);
    if (size == 0 || !GetFileSecurityW(path_.c_str(), DACL_SECURITY_INFORMATION, original_.data(), size, &size))
    {
      return;
    }
    InitializeAcl(&acl_, sizeof(acl_), ACL_REVISION);
    SECURITY_DESCRIPTOR descriptor{};
    InitializeSecurityDescriptor(&descriptor, SECURITY_DESCRIPTOR_REVISION);
    SetSecurityDescriptorDacl(&descriptor, TRUE, &acl_, FALSE);
    SetSecurityDescriptorControl(&descriptor, SE_DACL_PROTECTED, SE_DACL_PROTECTED);
    locked_ = SetFileSecurityW(path_.c_str(), DACL_SECURITY_INFORMATION, &descriptor) != FALSE;
  }

  ~LockedFolder()
  {
    if (locked_)
    {
      SetFileSecurityW(path_.c_str(), DACL_SECURITY_INFORMATION, original_.data());
    }
  }

  LockedFolder(const LockedFolder&) = delete;
  LockedFolder& operator=(const LockedFolder&) = delete;

  [[nodiscard]] bool locked() const noexcept
  {
    return locked_;
  }

private:
  std::filesystem::path path_;
  std::vector<std::byte> original_; // 元のセキュリティ記述子 (DACL)
  ACL acl_{};
  bool locked_ = false;
};

// ベンチマーク用のツリー。file_count 個のファイルを 100 個ずつのフォルダーに分け、
// さらにそのフォルダーを 10 個ずつ親フォルダーにまとめる。作成済みなら再利用する。
inline std::filesystem::path EnsureBenchTree(uint32_t file_count)
{
  const auto base = std::filesystem::temp_directory_path() / L"HoverSizeBench";
  const auto root = base / std::format(L"files_{}", file_count);
  // 完了の印はツリーの外に置く (走査結果に含めないため)
  const auto marker = base / std::format(L"files_{}.complete", file_count);
  if (std::filesystem::exists(marker))
  {
    return root;
  }

  std::filesystem::remove_all(root);
  constexpr uint32_t kFilesPerDir = 100;
  constexpr uint32_t kDirsPerGroup = 10;
  for (uint32_t i = 0; i < file_count; ++i)
  {
    const uint32_t dir = i / kFilesPerDir;
    const auto dir_path = root / std::format(L"group{:04}", dir / kDirsPerGroup) / std::format(L"dir{:05}", dir);
    if (i % kFilesPerDir == 0)
    {
      std::filesystem::create_directories(dir_path);
    }
    CreateSizedFile(dir_path / std::format(L"file{:06}.bin", i), (static_cast<uint64_t>(i) * 7919) % 65536);
  }
  CreateSizedFile(marker, 0);
  return root;
}

} // namespace hoversize::testing
