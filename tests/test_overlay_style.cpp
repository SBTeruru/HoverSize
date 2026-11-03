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

} // namespace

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
