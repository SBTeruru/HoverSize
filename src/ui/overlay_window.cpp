#include "ui/overlay_window.hpp"

#include <shellscalingapi.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <format>
#include <vector>

namespace hoversize::ui
{

namespace
{

constexpr wchar_t kWindowClass[] = L"HoverSize.Overlay";

// 96 DPI 基準の寸法
constexpr int kPaddingX = 12;
constexpr int kPaddingY = 8;
constexpr int kLineGap = 2;
constexpr int kCornerRadius = 8;
constexpr int kCursorOffset = 16; // カーソル位置から右下へのオフセット
constexpr BYTE kOpacity = 245;
constexpr size_t kMaxChildNameLength = 24;

struct Palette
{
  COLORREF background;
  COLORREF border;
  COLORREF text;
  COLORREF sub_text;
  COLORREF warning;
};

// 文字色に純粋な黒 (0,0,0) を使わないこと。描画後に RGB が 0 の画素を透明として扱うため。
constexpr Palette kLightPalette{ RGB(249, 249, 249), RGB(200, 200, 200), RGB(26, 26, 26), RGB(96, 96, 96), RGB(170, 90, 0) };
constexpr Palette kDarkPalette{ RGB(43, 43, 43), RGB(80, 80, 80), RGB(240, 240, 240), RGB(180, 180, 180), RGB(255, 196, 80) };

bool UsesLightTheme()
{
  DWORD value = 1;
  DWORD size = sizeof(value);
  RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &value, &size);
  return value != 0;
}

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

  double value = static_cast<double>(bytes);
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

struct Line
{
  std::wstring text;
  HFONT font;
  COLORREF color;
  SIZE extent{};
};

} // namespace

OverlayWindow::~OverlayWindow()
{
  if (hwnd_)
  {
    DestroyWindow(hwnd_);
  }
  ReleaseFonts();
}

bool OverlayWindow::Create(HINSTANCE instance)
{
  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.lpfnWndProc = DefWindowProcW;
  wc.hInstance = instance;
  wc.lpszClassName = kWindowClass;
  RegisterClassExW(&wc);

  // WS_EX_TRANSPARENT + WS_EX_LAYERED でマウス操作をすべて下のウィンドウへ透過する
  hwnd_ = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kWindowClass, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, instance, nullptr);
  return hwnd_ != nullptr;
}

void OverlayWindow::Show(const OverlayContent& content, POINT cursor)
{
  content_ = content;
  anchor_ = cursor;
  Render();
  // Explorer のツールチップなど、他の最前面ウィンドウよりも手前に出す
  SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
  visible_ = true;
}

void OverlayWindow::Update(const OverlayContent& content)
{
  content_ = content;
  if (visible_)
  {
    Render();
  }
}

void OverlayWindow::Hide()
{
  if (visible_)
  {
    ShowWindow(hwnd_, SW_HIDE);
    visible_ = false;
  }
}

void OverlayWindow::EnsureFonts(UINT dpi)
{
  if (font_dpi_ == dpi && title_font_ && body_font_)
  {
    return;
  }
  ReleaseFonts();

  // システムの UI フォント (日本語環境では Yu Gothic UI) を DPI に合わせて取得する
  NONCLIENTMETRICSW metrics{};
  metrics.cbSize = sizeof(metrics);
  SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0, dpi);
  LOGFONTW font = metrics.lfStatusFont;
  body_font_ = CreateFontIndirectW(&font);
  font.lfWeight = FW_SEMIBOLD;
  title_font_ = CreateFontIndirectW(&font);
  font_dpi_ = dpi;
}

void OverlayWindow::ReleaseFonts()
{
  if (title_font_)
  {
    DeleteObject(title_font_);
    title_font_ = nullptr;
  }
  if (body_font_)
  {
    DeleteObject(body_font_);
    body_font_ = nullptr;
  }
  font_dpi_ = 0;
}

void OverlayWindow::Render()
{
  HMONITOR monitor = MonitorFromPoint(anchor_, MONITOR_DEFAULTTONEAREST);
  UINT dpi = 96;
  UINT dpi_y = 96;
  GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpi, &dpi_y);
  EnsureFonts(dpi);
  const auto scale = [dpi](int value)
  {
    return MulDiv(value, static_cast<int>(dpi), 96);
  };
  const Palette& palette = UsesLightTheme() ? kLightPalette : kDarkPalette;

  const core::ScanResult& stats = content_.stats;
  std::vector<Line> lines;
  lines.push_back({ content_.title, title_font_, palette.text });
  lines.push_back({ std::format(L"サイズ: {} (ディスク上 {})", FormatSize(stats.total_bytes), FormatSize(stats.allocated_bytes)), body_font_, palette.text });
  if (!stats.child_folder_names.empty())
  {
    lines.push_back({ FormatChildFolders(stats), body_font_, palette.sub_text });
  }
  lines.push_back({ std::format(L"ファイル {}  /  フォルダー {}", FormatThousands(stats.file_count), FormatThousands(stats.folder_count)), body_font_, palette.sub_text });
  if (content_.scanning)
  {
    lines.push_back({ L"走査中…", body_font_, palette.sub_text });
  }
  else if (stats.is_partial)
  {
    lines.push_back({ L"一部の項目にアクセスできませんでした", body_font_, palette.warning });
  }

  HDC dc = CreateCompatibleDC(nullptr);
  int text_width = 0;
  int text_height = 0;
  for (Line& line : lines)
  {
    SelectObject(dc, line.font);
    GetTextExtentPoint32W(dc, line.text.c_str(), static_cast<int>(line.text.size()), &line.extent);
    text_width = std::max(text_width, static_cast<int>(line.extent.cx));
    text_height += line.extent.cy;
  }
  text_height += scale(kLineGap) * static_cast<int>(lines.size() - 1);
  const int width = text_width + scale(kPaddingX) * 2;
  const int height = text_height + scale(kPaddingY) * 2;

  BITMAPINFO bitmap_info{};
  bitmap_info.bmiHeader.biSize = sizeof(bitmap_info.bmiHeader);
  bitmap_info.bmiHeader.biWidth = width;
  bitmap_info.bmiHeader.biHeight = -height; // トップダウン
  bitmap_info.bmiHeader.biPlanes = 1;
  bitmap_info.bmiHeader.biBitCount = 32;
  bitmap_info.bmiHeader.biCompression = BI_RGB;
  void* bits = nullptr;
  HBITMAP bitmap = CreateDIBSection(dc, &bitmap_info, DIB_RGB_COLORS, &bits, nullptr, 0);
  if (!bitmap)
  {
    DeleteDC(dc);
    return;
  }
  HGDIOBJ old_bitmap = SelectObject(dc, bitmap);
  auto* pixels = static_cast<uint32_t*>(bits);
  std::memset(pixels, 0, static_cast<size_t>(width) * height * sizeof(uint32_t));

  const int diameter = scale(kCornerRadius) * 2;
  HRGN region = CreateRoundRectRgn(0, 0, width + 1, height + 1, diameter, diameter);
  HBRUSH background = CreateSolidBrush(palette.background);
  HBRUSH border = CreateSolidBrush(palette.border);
  FillRgn(dc, region, background);
  FrameRgn(dc, region, border, 1, 1);
  DeleteObject(border);
  DeleteObject(background);
  DeleteObject(region);

  SetBkMode(dc, TRANSPARENT);
  int y = scale(kPaddingY);
  for (const Line& line : lines)
  {
    SelectObject(dc, line.font);
    SetTextColor(dc, line.color);
    TextOutW(dc, scale(kPaddingX), y, line.text.c_str(), static_cast<int>(line.text.size()));
    y += line.extent.cy + scale(kLineGap);
  }
  GdiFlush();

  // GDI はアルファ値を書かないので、塗った画素 (角丸の内側) を不透明にする
  for (size_t i = 0, count = static_cast<size_t>(width) * height; i < count; ++i)
  {
    pixels[i] = (pixels[i] & 0x00FFFFFF) ? (pixels[i] | 0xFF000000) : 0;
  }

  // 標準のツールチップと同じくカーソルの右下に出す (標準のものは TooltipSuppressor で隠している)。
  // 下に収まらなければカーソルの上に出す
  MONITORINFO monitor_info{};
  monitor_info.cbSize = sizeof(monitor_info);
  GetMonitorInfoW(monitor, &monitor_info);
  const RECT& work = monitor_info.rcWork;
  int x = anchor_.x + scale(kCursorOffset);
  int top = anchor_.y + scale(kCursorOffset);
  if (top + height > work.bottom)
  {
    top = anchor_.y - height - scale(kCursorOffset);
  }
  x = std::clamp(x, static_cast<int>(work.left), std::max(static_cast<int>(work.left), static_cast<int>(work.right) - width));
  top = std::clamp(top, static_cast<int>(work.top), std::max(static_cast<int>(work.top), static_cast<int>(work.bottom) - height));

  POINT position{ x, top };
  SIZE size{ width, height };
  POINT source{};
  BLENDFUNCTION blend{ AC_SRC_OVER, 0, kOpacity, AC_SRC_ALPHA };
  UpdateLayeredWindow(hwnd_, nullptr, &position, &size, dc, &source, 0, &blend, ULW_ALPHA);

  SelectObject(dc, old_bitmap);
  DeleteObject(bitmap);
  DeleteDC(dc);
}

} // namespace hoversize::ui
