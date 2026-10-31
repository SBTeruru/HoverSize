// GDI + UpdateLayeredWindow による描画 (DirectComposition が使えない環境向け)

#include "overlay_factories.hpp"
#include "ui/overlay_style.hpp"

#include <shellscalingapi.h>

#include <algorithm>
#include <cstring>
#include <vector>

namespace hoversize::ui
{

namespace
{

constexpr wchar_t kWindowClass[] = L"HoverSize.GdiOverlay";
constexpr BYTE kOpacity = 245;

class GdiOverlay final : public Overlay
{
public:
  ~GdiOverlay() override;

  bool Create(HINSTANCE instance);

  void Show(const OverlayContent& content, POINT cursor) override;
  void Update(const OverlayContent& content) override;
  void Hide() override;

  [[nodiscard]] bool IsVisible() const noexcept override
  {
    return visible_;
  }

private:
  void Render();
  void EnsureFonts(UINT dpi);
  void ReleaseFonts();

  HWND hwnd_ = nullptr;
  POINT anchor_{};
  OverlayContent content_;
  bool visible_ = false;

  // DPI が変わったときだけ作り直す
  UINT font_dpi_ = 0;
  HFONT title_font_ = nullptr;
  HFONT body_font_ = nullptr;
};

GdiOverlay::~GdiOverlay()
{
  if (hwnd_)
  {
    DestroyWindow(hwnd_);
  }
  ReleaseFonts();
}

bool GdiOverlay::Create(HINSTANCE instance)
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

void GdiOverlay::Show(const OverlayContent& content, POINT cursor)
{
  content_ = content;
  anchor_ = cursor;
  Render();
  // Explorer のツールチップなど、他の最前面ウィンドウよりも手前に出す
  SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
  visible_ = true;
}

void GdiOverlay::Update(const OverlayContent& content)
{
  content_ = content;
  if (visible_)
  {
    Render();
  }
}

void GdiOverlay::Hide()
{
  if (visible_)
  {
    ShowWindow(hwnd_, SW_HIDE);
    visible_ = false;
  }
}

void GdiOverlay::EnsureFonts(UINT dpi)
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

void GdiOverlay::ReleaseFonts()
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

void GdiOverlay::Render()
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
  const Palette& palette = CurrentPalette();
  const std::vector<OverlayLine> lines = BuildOverlayLines(content_);

  HDC dc = CreateCompatibleDC(nullptr);
  std::vector<SIZE> extents(lines.size());
  int text_width = 0;
  int text_height = 0;
  for (size_t i = 0; i < lines.size(); ++i)
  {
    SelectObject(dc, lines[i].style == LineStyle::kTitle ? title_font_ : body_font_);
    GetTextExtentPoint32W(dc, lines[i].text.c_str(), static_cast<int>(lines[i].text.size()), &extents[i]);
    text_width = std::max(text_width, static_cast<int>(extents[i].cx));
    text_height += extents[i].cy;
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
  for (size_t i = 0; i < lines.size(); ++i)
  {
    SelectObject(dc, lines[i].style == LineStyle::kTitle ? title_font_ : body_font_);
    SetTextColor(dc, LineColor(palette, lines[i].style));
    TextOutW(dc, scale(kPaddingX), y, lines[i].text.c_str(), static_cast<int>(lines[i].text.size()));
    y += extents[i].cy + scale(kLineGap);
  }
  GdiFlush();

  // GDI はアルファ値を書かないので、塗った画素 (角丸の内側) を不透明にする
  for (size_t i = 0, count = static_cast<size_t>(width) * height; i < count; ++i)
  {
    pixels[i] = (pixels[i] & 0x00FFFFFF) ? (pixels[i] | 0xFF000000) : 0;
  }

  MONITORINFO monitor_info{};
  monitor_info.cbSize = sizeof(monitor_info);
  GetMonitorInfoW(monitor, &monitor_info);
  SIZE size{ width, height };
  POINT position = PlaceOverlay(anchor_, size, scale(kCursorOffset), monitor_info.rcWork);
  POINT source{};
  BLENDFUNCTION blend{ AC_SRC_OVER, 0, kOpacity, AC_SRC_ALPHA };
  UpdateLayeredWindow(hwnd_, nullptr, &position, &size, dc, &source, 0, &blend, ULW_ALPHA);

  SelectObject(dc, old_bitmap);
  DeleteObject(bitmap);
  DeleteDC(dc);
}

} // namespace

std::unique_ptr<Overlay> CreateGdiOverlay(HINSTANCE instance)
{
  auto overlay = std::make_unique<GdiOverlay>();
  if (!overlay->Create(instance))
  {
    return nullptr;
  }
  return overlay;
}

} // namespace hoversize::ui
