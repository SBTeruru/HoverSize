#include "ui/overlay_style.hpp"

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <string_view>

using namespace hoversize;

namespace
{

ui::OverlayContent MakeFolder()
{
  ui::OverlayContent content;
  content.title = L"folder";
  content.stats.total_bytes = 2048;
  content.stats.allocated_bytes = 4096;
  content.stats.file_count = 3;
  content.stats.folder_count = 1;
  return content;
}

bool Contains(const std::wstring& text, std::wstring_view part)
{
  return text.find(part) != std::wstring::npos;
}

// サイズの行と件数の行 (子フォルダー名が無いので 2 行目と 3 行目)
void CheckMarker(const std::vector<ui::OverlayLine>& lines, std::wstring_view marker)
{
  REQUIRE(lines.size() >= 3);
  CHECK(Contains(lines[1].text, marker));
  CHECK(Contains(lines[2].text, marker));
}

// 占有率の分母を設定したフォルダー (allocated_bytes / base_bytes)
ui::OverlayContent MakeShare(uint64_t allocated_bytes, uint64_t base_bytes, ui::OverlayContent::ShareBase base = ui::OverlayContent::ShareBase::kParentFolder)
{
  ui::OverlayContent content = MakeFolder();
  content.stats.is_complete = true;
  content.stats.allocated_bytes = allocated_bytes;
  content.share_base_bytes = base_bytes;
  content.share_base = base;
  return content;
}

// サイズの行の直後に占有率の行があればその文字列、無ければ空
std::wstring ShareLine(const ui::OverlayContent& content)
{
  const auto lines = ui::BuildOverlayLines(content);
  REQUIRE(lines.size() >= 3);
  REQUIRE(lines[1].text.starts_with(L"サイズ: "));
  if (lines[2].text.starts_with(L"ファイル "))
  {
    return {};
  }
  CHECK(lines[2].style == ui::LineStyle::kSub);
  return lines[2].text;
}

} // namespace

TEST_CASE("A folder shows its share of the parent folder", "[overlay][share]")
{
  CHECK(ShareLine(MakeShare(169, 1000)) == L"親フォルダーの 16.9%");
  // 端数は切り捨てる
  CHECK(ShareLine(MakeShare(1699, 10000)) == L"親フォルダーの 16.9%");
  CHECK(ShareLine(MakeShare(1000, 1000)) == L"親フォルダーの 100.0%");
  CHECK(ShareLine(MakeShare(999, 1000)) == L"親フォルダーの 99.9%");
}

TEST_CASE("A folder directly under the root shows its share of the drive usage", "[overlay][share]")
{
  CHECK(ShareLine(MakeShare(18, 1000, ui::OverlayContent::ShareBase::kVolumeUsage)) == L"ドライブ使用量の 1.8%");
}

TEST_CASE("Tiny and empty shares are not shown as 0.0%", "[overlay][share]")
{
  CHECK(ShareLine(MakeShare(1, 100000)) == L"親フォルダーの < 0.1%");
  CHECK(ShareLine(MakeShare(0, 1000)) == L"親フォルダーの 0%");
}

TEST_CASE("No share is shown without a usable base", "[overlay][share]")
{
  // 分母が無い (親がキャッシュに無い・概算)
  CHECK(ShareLine(MakeFolder()).empty());
  // 分母が 0
  CHECK(ShareLine(MakeShare(0, 0)).empty());
  // 分子 > 分母 (親のキャッシュが子より古い等)
  CHECK(ShareLine(MakeShare(2000, 1000)).empty());
}

TEST_CASE("The share carries the same marker as the size", "[overlay][share]")
{
  ui::OverlayContent scanning = MakeShare(169, 1000);
  scanning.stats.is_complete = false;
  scanning.scanning = true;
  CHECK(ShareLine(scanning) == L"親フォルダーの 16.9%…");

  ui::OverlayContent partial = MakeShare(169, 1000);
  partial.stats.is_partial = true;
  CHECK(ShareLine(partial) == L"親フォルダーの 16.9%+");
}

TEST_CASE("A drive root shows its usage above the scanned size", "[overlay][share]")
{
  constexpr uint64_t kGiB = 1024ull * 1024 * 1024;
  ui::OverlayContent content = MakeFolder();
  content.title = L"Windows (C:)";
  content.scanning = true;
  content.volume_usage = core::VolumeUsage{ 951 * kGiB, 252 * kGiB, 699 * kGiB };
  const auto lines = ui::BuildOverlayLines(content);
  REQUIRE(lines.size() >= 4);
  CHECK(lines[0].text == L"Windows (C:)");
  CHECK(lines[1].text == L"使用量: 699 GB / 951 GB (73.5%)");
  CHECK(lines[1].style == ui::LineStyle::kBody);
  // 走査は続けるので、サイズ・件数・経過時間も出す
  CHECK(lines[2].text.starts_with(L"サイズ: "));
  CHECK(lines.back().text.starts_with(L"走査中… "));
}

TEST_CASE("A complete folder shows exact values without a marker", "[overlay]")
{
  ui::OverlayContent content = MakeFolder();
  content.stats.is_complete = true;
  const auto lines = ui::BuildOverlayLines(content);
  REQUIRE(lines.size() == 3);
  CHECK(lines[0].text == L"folder");
  for (size_t i = 1; i < lines.size(); ++i)
  {
    CHECK_FALSE(Contains(lines[i].text, L"+"));
    CHECK_FALSE(Contains(lines[i].text, L"…"));
  }
}

TEST_CASE("A folder link says that the values are of the link target", "[overlay]")
{
  ui::OverlayContent content = MakeFolder();
  content.stats.is_complete = true;
  content.is_folder_link = true;
  const auto lines = ui::BuildOverlayLines(content);
  REQUIRE_FALSE(lines.empty());
  CHECK(lines[0].text == L"folder (リンク先)");
  CHECK(lines[0].style == ui::LineStyle::kTitle);
}

TEST_CASE("A scanning folder shows an ellipsis and the elapsed time", "[overlay]")
{
  ui::OverlayContent content = MakeFolder();
  content.scanning = true;
  content.scan_elapsed_ms = 3200;
  const auto lines = ui::BuildOverlayLines(content);
  CheckMarker(lines, L"…");
  CHECK(lines.back().text == L"走査中… 3.2 秒");
}

TEST_CASE("Values stay marked as growing while scanning even if some items are unreadable", "[overlay]")
{
  ui::OverlayContent content = MakeFolder();
  content.scanning = true;
  content.stats.is_partial = true;
  const auto lines = ui::BuildOverlayLines(content);
  CheckMarker(lines, L"…");
  CHECK_FALSE(Contains(lines[1].text, L"+"));
}

TEST_CASE("A folder with unreadable items shows a plus and the reason", "[overlay]")
{
  ui::OverlayContent content = MakeFolder();
  content.stats.is_complete = true;
  content.stats.is_partial = true;
  const auto lines = ui::BuildOverlayLines(content);
  CheckMarker(lines, L"+");
  CHECK(lines.back().text == L"一部の項目にアクセスできませんでした");
  CHECK(lines.back().style == ui::LineStyle::kWarning);
}

TEST_CASE("A timed-out folder shows a plus and the reason", "[overlay]")
{
  ui::OverlayContent content = MakeFolder();
  content.stats.timed_out = true;
  const auto lines = ui::BuildOverlayLines(content);
  CheckMarker(lines, L"+");
  CHECK(lines.back().text == L"走査がタイムアウトしました (一部の項目のみ集計)");
}
