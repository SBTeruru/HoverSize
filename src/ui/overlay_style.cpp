#include "ui/overlay_style.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <optional>

namespace hoversize::ui
{

namespace
{

constexpr size_t kMaxChildNameLength = 24;

// 文字色に純粋な黒 (0,0,0) を使わないこと。GDI 版は描画後に RGB が 0 の画素を透明として扱うため。
constexpr Palette kLightPalette{ RGB(249, 249, 249), RGB(200, 200, 200), RGB(26, 26, 26), RGB(96, 96, 96), RGB(170, 90, 0) };
constexpr Palette kDarkPalette{ RGB(43, 43, 43), RGB(80, 80, 80), RGB(240, 240, 240), RGB(180, 180, 180), RGB(255, 196, 80) };

std::wstring FormatThousands(uint64_t value)
{
  std::wstring digits = std::to_wstring(value);
  std::wstring grouped;
  grouped.reserve(digits.size() + digits.size() / 3);
  for (size_t i = 0; i < digits.size(); ++i)
  {
    if (i != 0 && (digits.size() - i) % 3 == 0)
    {
      grouped += L',';
    }
    grouped += digits[i];
  }
  return grouped;
}

// エクスプローラーと同じく 1024 単位、有効数字 3 桁 (端数は切り捨て) で表示する
std::wstring FormatSize(uint64_t bytes)
{
  static constexpr std::array<const wchar_t*, 6> kUnits{ L"バイト", L"KB", L"MB", L"GB", L"TB", L"PB" };
  if (bytes < 1024)
  {
    return std::format(L"{} バイト", bytes);
  }

  auto value = static_cast<double>(bytes);
  size_t unit = 0;
  while (value >= 1024.0 && unit + 1 < kUnits.size())
  {
    value /= 1024.0;
    ++unit;
  }
  if (value < 10.0)
  {
    return std::format(L"{:.2f} {}", std::floor(value * 100.0) / 100.0, kUnits[unit]);
  }
  if (value < 100.0)
  {
    return std::format(L"{:.1f} {}", std::floor(value * 10.0) / 10.0, kUnits[unit]);
  }
  return std::format(L"{:.0f} {}", std::floor(value), kUnits[unit]);
}

// 長い名前でツールチップが横に伸びすぎないよう、1 つの名前を kMaxChildNameLength 文字までに切り詰める
std::wstring TruncateName(const std::wstring& name)
{
  if (name.size() <= kMaxChildNameLength)
  {
    return name;
  }
  size_t length = kMaxChildNameLength - 1;
  if (IS_HIGH_SURROGATE(name[length - 1]))
  {
    --length; // サロゲートペアの途中で切らない
  }
  return name.substr(0, length) + L'…';
}

// 例: 「子フォルダー: folder1, folder2, folder3...」
std::wstring FormatChildFolders(const core::ScanResult& stats)
{
  std::wstring text = L"子フォルダー: ";
  for (size_t i = 0; i < stats.child_folder_names.size(); ++i)
  {
    if (i != 0)
    {
      text += L", ";
    }
    text += TruncateName(stats.child_folder_names[i]);
  }
  if (stats.has_more_child_folders)
  {
    text += L"...";
  }
  return text;
}

// 例: 「2026/10/31 20:44」(ローカル時刻)
std::optional<std::wstring> FormatLocalTime(const FILETIME& utc)
{
  SYSTEMTIME system{};
  SYSTEMTIME local{};
  if (!FileTimeToSystemTime(&utc, &system) || !SystemTimeToTzSpecificLocalTime(nullptr, &system, &local))
  {
    return std::nullopt;
  }
  return std::format(L"{:04}/{:02}/{:02} {:02}:{:02}", local.wYear, local.wMonth, local.wDay, local.wHour, local.wMinute);
}

// 例: 「テキスト ドキュメント (.txt)」。種類名が取れなければ拡張子だけ
std::optional<std::wstring> FormatFileType(const core::FileInfo& file)
{
  if (!file.type_name.empty() && !file.extension.empty())
  {
    return std::format(L"{} ({})", file.type_name, file.extension);
  }
  if (!file.type_name.empty())
  {
    return file.type_name;
  }
  if (!file.extension.empty())
  {
    return file.extension;
  }
  return std::nullopt;
}

bool UsesLightTheme()
{
  DWORD value = 1;
  DWORD size = sizeof(value);
  RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &value, &size);
  return value != 0;
}

} // namespace

const Palette& CurrentPalette()
{
  return UsesLightTheme() ? kLightPalette : kDarkPalette;
}

COLORREF LineColor(const Palette& palette, LineStyle style) noexcept
{
  switch (style)
  {
  case LineStyle::kSub:
    return palette.sub_text;
  case LineStyle::kWarning:
    return palette.warning;
  default:
    return palette.text;
  }
}

std::vector<OverlayLine> BuildOverlayLines(const OverlayContent& content)
{
  std::vector<OverlayLine> lines;
  // リンクの値はリンク先のもの (エクスプローラーのリンク自体の表示とは違う) なので、タイトルで示す
  lines.push_back({ content.is_folder_link ? content.title + L" (リンク先)" : content.title, LineStyle::kTitle });

  if (content.file)
  {
    const core::FileInfo& file = *content.file;
    lines.push_back({ std::format(L"サイズ: {} (ディスク上 {})", FormatSize(file.size), FormatSize(file.allocated_bytes)), LineStyle::kBody });
    if (auto modified = FormatLocalTime(file.last_write_time))
    {
      lines.push_back({ L"更新日時: " + *modified, LineStyle::kSub });
    }
    if (auto type = FormatFileType(file))
    {
      lines.push_back({ L"種類: " + *type, LineStyle::kSub });
    }
    return lines;
  }

  const core::ScanResult& stats = content.stats;
  // 走査中の値には「…」(まだ増える) を付ける。走査を終えた値でも、制限時間で打ち切った・読めない項目があった概算には
  // 「+」(実際はこれ以上ある) を付ける。どちらの理由かは状態の行で示す
  const wchar_t* more = content.scanning ? L"…" : (stats.timed_out || stats.is_partial) ? L"+" : L"";
  lines.push_back({ std::format(L"サイズ: {}{} (ディスク上 {}{})", FormatSize(stats.total_bytes), more, FormatSize(stats.allocated_bytes), more), LineStyle::kBody });
  if (!stats.child_folder_names.empty())
  {
    lines.push_back({ FormatChildFolders(stats), LineStyle::kSub });
  }
  lines.push_back({ std::format(L"ファイル {}{}  /  フォルダー {}{}", FormatThousands(stats.file_count), more, FormatThousands(stats.folder_count), more), LineStyle::kSub });
  if (content.scanning)
  {
    lines.push_back({ std::format(L"走査中… {:.1f} 秒", static_cast<double>(content.scan_elapsed_ms) / 1000.0), LineStyle::kSub });
    return lines;
  }
  if (stats.timed_out)
  {
    lines.push_back({ L"走査がタイムアウトしました (一部の項目のみ集計)", LineStyle::kWarning });
  }
  if (stats.is_partial)
  {
    lines.push_back({ L"一部の項目にアクセスできませんでした", LineStyle::kWarning });
  }
  return lines;
}

POINT PlaceOverlay(POINT cursor, SIZE size, int offset, const RECT& work_area) noexcept
{
  const LONG width = size.cx;
  const LONG height = size.cy;
  LONG x = cursor.x + offset;
  LONG y = cursor.y + offset;
  if (y + height > work_area.bottom)
  {
    y = cursor.y - height - offset;
  }
  x = std::clamp(x, work_area.left, std::max(work_area.left, work_area.right - width));
  y = std::clamp(y, work_area.top, std::max(work_area.top, work_area.bottom - height));
  return POINT{ x, y };
}

} // namespace hoversize::ui
