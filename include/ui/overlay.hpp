#pragma once

#include "core/disk_space.hpp"
#include "core/file_info.hpp"
#include "core/scanner.hpp"

#include <windows.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>

namespace hoversize::ui
{

struct OverlayContent
{
  std::wstring title;
  std::optional<core::FileInfo> file; // ファイルなら設定する (以下のフォルダー用の値は使わない)
  bool is_folder_link = false; // フォルダーへのリンク (値はリンク先のもの)
  core::ScanResult stats;
  bool scanning = false;
  uint64_t scan_elapsed_ms = 0; // 走査を始めてからの時間 (走査中のみ)

  // ドライブのルートのとき、そのドライブの使用量・総容量 (「使用量: 699 GB / 951 GB (73.5%)」)
  std::optional<core::VolumeUsage> volume_usage;
  // 占有率 (%) の分母 (割り当て単位で数えたバイト数)。分子は stats.allocated_bytes。分母が無ければ % を出さない
  enum class ShareBase : uint8_t
  {
    kParentFolder, // 親フォルダーのディスク上のサイズ (キャッシュにある完了済みの結果)
    kVolumeUsage, // ドライブの使用量 (ルート直下のフォルダー)
  };
  std::optional<uint64_t> share_base_bytes;
  ShareBase share_base = ShareBase::kParentFolder;
};

// クリックを透過する枠なしツールチップ。内容が変わったときだけ描画する
class Overlay
{
public:
  virtual ~Overlay() = default;

  // cursor を基準に表示位置を決めて表示する
  virtual void Show(const OverlayContent& content, POINT cursor) = 0;
  // 表示位置の基準を保ったまま内容だけ更新する
  virtual void Update(const OverlayContent& content) = 0;
  virtual void Hide() = 0;
  [[nodiscard]] virtual bool IsVisible() const noexcept = 0;
};

enum class OverlayRenderer : uint8_t
{
  kAuto, // DirectComposition を試し、使えなければ GDI
  kDirectComposition,
  kGdi,
};

// 失敗したら nullptr
std::unique_ptr<Overlay> CreateOverlay(HINSTANCE instance, OverlayRenderer renderer);

} // namespace hoversize::ui
