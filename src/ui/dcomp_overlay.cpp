// DirectComposition + Direct2D + DirectWrite による描画。
// 内容が変わったときだけ描画し (常時のフレームループは持たない)、非表示が続いたら GPU リソースを解放する。

#include "overlay_factories.hpp"
#include "ui/overlay_style.hpp"

#include <d2d1_1.h>
#include <d2d1_1helper.h>
#include <d2d1effects.h>
#include <d3d11.h>
#include <dcomp.h>
#include <dwrite.h>
#include <shellscalingapi.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace hoversize::ui
{

namespace
{

constexpr wchar_t kWindowClass[] = L"HoverSize.DCompOverlay";

// 影 (DIP)
constexpr float kShadowMargin = 16.0f; // 影を描くためにウィンドウを広げる幅
constexpr float kShadowBlur = 6.0f; // ぼかしの標準偏差
constexpr float kShadowOffsetY = 2.0f;
constexpr float kShadowOpacity = 0.35f;
constexpr float kBackgroundOpacity = 0.96f;

constexpr UINT_PTR kReleaseTimerId = 1;
// 非表示がこの時間続いたら GPU リソースを解放する (次の表示で作り直す)
constexpr UINT kReleaseDelayMs = 10'000;

D2D1_COLOR_F ToColor(COLORREF color, float alpha = 1.0f) noexcept
{
  return D2D1::ColorF(GetRValue(color) / 255.0f, GetGValue(color) / 255.0f, GetBValue(color) / 255.0f, alpha);
}

class DCompOverlay final : public Overlay
{
public:
  ~DCompOverlay() override;

  bool Create(HINSTANCE instance);

  void Show(const OverlayContent& content, POINT cursor) override;
  void Update(const OverlayContent& content) override;
  void Hide() override;

  [[nodiscard]] bool IsVisible() const noexcept override
  {
    return visible_;
  }

private:
  static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);

  bool CreateTextFormats();
  bool EnsureDevice();
  void ReleaseDevice();
  bool Render();

  HWND hwnd_ = nullptr;
  POINT anchor_{};
  OverlayContent content_;
  bool visible_ = false;

  // デバイスに依存しないリソース (常駐中ずっと保持する)
  ComPtr<ID2D1Factory1> d2d_factory_;
  ComPtr<IDWriteFactory> dwrite_factory_;
  ComPtr<IDWriteTextFormat> title_format_;
  ComPtr<IDWriteTextFormat> body_format_;

  // GPU リソース (非表示が続いたら解放する)
  ComPtr<ID3D11Device> d3d_device_;
  ComPtr<ID2D1DeviceContext> d2d_context_;
  ComPtr<ID2D1Effect> shadow_;
  ComPtr<IDCompositionDevice> dcomp_device_;
  ComPtr<IDCompositionTarget> dcomp_target_;
  ComPtr<IDCompositionVisual> visual_;
  ComPtr<IDCompositionSurface> surface_;
  SIZE surface_size_{};
};

DCompOverlay::~DCompOverlay()
{
  ReleaseDevice();
  if (hwnd_)
  {
    DestroyWindow(hwnd_);
  }
}

bool DCompOverlay::Create(HINSTANCE instance)
{
  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.lpfnWndProc = WindowProc;
  wc.hInstance = instance;
  wc.lpszClassName = kWindowClass;
  RegisterClassExW(&wc);

  // WS_EX_TRANSPARENT + WS_EX_LAYERED でマウス操作をすべて下のウィンドウへ透過する。
  // 内容は DirectComposition で描くので、GDI のリダイレクトサーフェスは作らない
  hwnd_ = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_NOREDIRECTIONBITMAP, kWindowClass, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, instance, nullptr);
  if (!hwnd_)
  {
    return false;
  }
  SetWindowLongPtrW(hwnd_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
  SetLayeredWindowAttributes(hwnd_, 0, 255, LWA_ALPHA);

  if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d_factory_.GetAddressOf())) || FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(dwrite_factory_.GetAddressOf()))) || !CreateTextFormats())
  {
    return false;
  }

  // この環境で使えるかを確かめる (使えなければ呼び出し側が GDI にフォールバックする)。
  // 確かめた後は表示されるまで不要なので、解放タイマーを始めておく
  if (!EnsureDevice())
  {
    return false;
  }
  SetTimer(hwnd_, kReleaseTimerId, kReleaseDelayMs, nullptr);
  return true;
}

bool DCompOverlay::CreateTextFormats()
{
  // システムの UI フォント (日本語環境では Yu Gothic UI)。96 DPI での値がそのまま DIP になる
  NONCLIENTMETRICSW metrics{};
  metrics.cbSize = sizeof(metrics);
  SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0, 96);
  const LOGFONTW& font = metrics.lfStatusFont;
  const auto size = static_cast<float>(font.lfHeight < 0 ? -font.lfHeight : font.lfHeight);
  std::array<wchar_t, LOCALE_NAME_MAX_LENGTH> locale{};
  GetUserDefaultLocaleName(locale.data(), static_cast<int>(locale.size()));

  if (FAILED(dwrite_factory_->CreateTextFormat(font.lfFaceName, nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, locale.data(), &title_format_)) || FAILED(dwrite_factory_->CreateTextFormat(font.lfFaceName, nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, locale.data(), &body_format_)))
  {
    return false;
  }
  title_format_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
  body_format_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
  return true;
}

bool DCompOverlay::EnsureDevice()
{
  if (dcomp_device_)
  {
    return true;
  }

  // ソフトウェアラスタライザー (WARP) で描く。ツールチップ程度の大きさなら描画は CPU で十分速く、
  // GPU ドライバーを読み込むと常駐メモリが大きく増える (実測: プライベートバイトが表示中 65 MB / 解放後も 21 MB。WARP は 17 MB / 4 MB)。
  // 画面への合成は DWM が GPU で行う
  const HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &d3d_device_, nullptr, nullptr);

  ComPtr<IDXGIDevice> dxgi_device;
  ComPtr<ID2D1Device> d2d_device;
  if (FAILED(hr) || FAILED(d3d_device_.As(&dxgi_device)) || FAILED(d2d_factory_->CreateDevice(dxgi_device.Get(), &d2d_device)) || FAILED(d2d_device->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &d2d_context_)) || FAILED(d2d_context_->CreateEffect(CLSID_D2D1Shadow, &shadow_)) || FAILED(DCompositionCreateDevice(dxgi_device.Get(), IID_PPV_ARGS(&dcomp_device_))) || FAILED(dcomp_device_->CreateTargetForHwnd(hwnd_, TRUE, &dcomp_target_)) || FAILED(dcomp_device_->CreateVisual(&visual_)) || FAILED(dcomp_target_->SetRoot(visual_.Get())))
  {
    ReleaseDevice();
    return false;
  }

  shadow_->SetValue(D2D1_SHADOW_PROP_COLOR, D2D1::Vector4F(0.0f, 0.0f, 0.0f, kShadowOpacity));
  // 背景が透明なサーフェスなので ClearType は使えない
  d2d_context_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
  return true;
}

void DCompOverlay::ReleaseDevice()
{
  surface_.Reset();
  surface_size_ = {};
  visual_.Reset();
  dcomp_target_.Reset();
  dcomp_device_.Reset();
  shadow_.Reset();
  d2d_context_.Reset();
  if (d3d_device_)
  {
    // 遅延破棄されるリソースをすぐに解放させる
    ComPtr<ID3D11DeviceContext> immediate;
    d3d_device_->GetImmediateContext(&immediate);
    immediate->ClearState();
    immediate->Flush();
  }
  d3d_device_.Reset();
}

void DCompOverlay::Show(const OverlayContent& content, POINT cursor)
{
  content_ = content;
  anchor_ = cursor;
  KillTimer(hwnd_, kReleaseTimerId);
  if (!Render())
  {
    return;
  }
  // Explorer のツールチップなど、他の最前面ウィンドウよりも手前に出す
  SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
  visible_ = true;
}

void DCompOverlay::Update(const OverlayContent& content)
{
  content_ = content;
  if (visible_)
  {
    Render();
  }
}

void DCompOverlay::Hide()
{
  if (visible_)
  {
    ShowWindow(hwnd_, SW_HIDE);
    visible_ = false;
    SetTimer(hwnd_, kReleaseTimerId, kReleaseDelayMs, nullptr);
  }
}

LRESULT CALLBACK DCompOverlay::WindowProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam)
{
  if (message == WM_TIMER && wparam == kReleaseTimerId)
  {
    KillTimer(hwnd, kReleaseTimerId);
    auto* overlay = reinterpret_cast<DCompOverlay*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (overlay && !overlay->visible_)
    {
      overlay->ReleaseDevice();
    }
    return 0;
  }
  return DefWindowProcW(hwnd, message, wparam, lparam);
}

bool DCompOverlay::Render()
{
  if (!EnsureDevice())
  {
    return false;
  }

  HMONITOR monitor = MonitorFromPoint(anchor_, MONITOR_DEFAULTTONEAREST);
  UINT dpi = 96;
  UINT dpi_y = 96;
  GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpi, &dpi_y);
  const float scale = static_cast<float>(dpi) / 96.0f;
  const Palette& palette = CurrentPalette();
  const std::vector<OverlayLine> lines = BuildOverlayLines(content_);

  // レイアウトは DIP で行い、描画時に DPI で拡縮する
  std::vector<ComPtr<IDWriteTextLayout>> layouts(lines.size());
  std::vector<float> heights(lines.size());
  float text_width = 0.0f;
  float text_height = kLineGap * static_cast<float>(lines.size() - 1);
  for (size_t i = 0; i < lines.size(); ++i)
  {
    IDWriteTextFormat* format = lines[i].style == LineStyle::kTitle ? title_format_.Get() : body_format_.Get();
    DWRITE_TEXT_METRICS metrics{};
    if (FAILED(dwrite_factory_->CreateTextLayout(lines[i].text.c_str(), static_cast<UINT32>(lines[i].text.size()), format, 4096.0f, 4096.0f, &layouts[i])) || FAILED(layouts[i]->GetMetrics(&metrics)))
    {
      return false;
    }
    text_width = std::max(text_width, metrics.widthIncludingTrailingWhitespace);
    heights[i] = metrics.height;
    text_height += metrics.height;
  }
  const float box_width = std::ceil(text_width) + kPaddingX * 2.0f;
  const float box_height = std::ceil(text_height) + kPaddingY * 2.0f;

  // 本体 (影の余白を除いた部分) がカーソルの右下に来るよう配置する
  MONITORINFO monitor_info{};
  monitor_info.cbSize = sizeof(monitor_info);
  GetMonitorInfoW(monitor, &monitor_info);
  const SIZE box_pixels{ static_cast<LONG>(std::ceil(box_width * scale)), static_cast<LONG>(std::ceil(box_height * scale)) };
  const POINT box_position = PlaceOverlay(anchor_, box_pixels, static_cast<int>(std::lround(kCursorOffset * scale)), monitor_info.rcWork);
  const auto margin_pixels = static_cast<int>(std::ceil(kShadowMargin * scale));
  const SIZE window_size{ box_pixels.cx + margin_pixels * 2, box_pixels.cy + margin_pixels * 2 };
  SetWindowPos(hwnd_, nullptr, box_position.x - margin_pixels, box_position.y - margin_pixels, window_size.cx, window_size.cy, SWP_NOZORDER | SWP_NOACTIVATE);

  if (!surface_ || surface_size_.cx != window_size.cx || surface_size_.cy != window_size.cy)
  {
    surface_.Reset();
    if (FAILED(dcomp_device_->CreateSurface(window_size.cx, window_size.cy, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED, &surface_)) || FAILED(visual_->SetContent(surface_.Get())))
    {
      ReleaseDevice();
      return false;
    }
    surface_size_ = window_size;
  }

  // 影の形 (角丸) をコマンドリストに記録しておく
  const float margin = static_cast<float>(margin_pixels) / scale;
  const D2D1_ROUNDED_RECT box = D2D1::RoundedRect(D2D1::RectF(margin, margin, margin + box_width, margin + box_height), static_cast<float>(kCornerRadius), static_cast<float>(kCornerRadius));
  ComPtr<ID2D1CommandList> shape;
  ComPtr<ID2D1SolidColorBrush> brush;
  if (FAILED(d2d_context_->CreateCommandList(&shape)) || FAILED(d2d_context_->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f), &brush)))
  {
    ReleaseDevice();
    return false;
  }
  d2d_context_->SetDpi(static_cast<float>(dpi), static_cast<float>(dpi));
  d2d_context_->SetTarget(shape.Get());
  d2d_context_->BeginDraw();
  d2d_context_->SetTransform(D2D1::Matrix3x2F::Identity());
  d2d_context_->FillRoundedRectangle(box, brush.Get());
  d2d_context_->EndDraw();
  shape->Close();
  shadow_->SetInput(0, shape.Get());
  shadow_->SetValue(D2D1_SHADOW_PROP_BLUR_STANDARD_DEVIATION, kShadowBlur);

  POINT offset{};
  ComPtr<IDXGISurface> dxgi_surface;
  if (FAILED(surface_->BeginDraw(nullptr, IID_PPV_ARGS(&dxgi_surface), &offset)))
  {
    // デバイスの消失など。次の描画で作り直す
    ReleaseDevice();
    return false;
  }
  const D2D1_BITMAP_PROPERTIES1 properties = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), static_cast<float>(dpi), static_cast<float>(dpi));
  ComPtr<ID2D1Bitmap1> target;
  if (FAILED(d2d_context_->CreateBitmapFromDxgiSurface(dxgi_surface.Get(), &properties, &target)))
  {
    surface_->EndDraw();
    ReleaseDevice();
    return false;
  }

  d2d_context_->SetTarget(target.Get());
  d2d_context_->BeginDraw();
  // サーフェスの描画位置 (offset) は物理ピクセルなので DIP に直す
  d2d_context_->SetTransform(D2D1::Matrix3x2F::Translation(static_cast<float>(offset.x) / scale, static_cast<float>(offset.y) / scale));
  d2d_context_->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
  d2d_context_->DrawImage(shadow_.Get(), D2D1::Point2F(0.0f, kShadowOffsetY));

  brush->SetColor(ToColor(palette.background, kBackgroundOpacity));
  d2d_context_->FillRoundedRectangle(box, brush.Get());
  // 枠線は物理ピクセルで 1px にする
  const float stroke = 1.0f / scale;
  const D2D1_ROUNDED_RECT border = D2D1::RoundedRect(D2D1::RectF(box.rect.left + stroke / 2, box.rect.top + stroke / 2, box.rect.right - stroke / 2, box.rect.bottom - stroke / 2), box.radiusX, box.radiusY);
  brush->SetColor(ToColor(palette.border));
  d2d_context_->DrawRoundedRectangle(border, brush.Get(), stroke);

  float y = margin + kPaddingY;
  for (size_t i = 0; i < lines.size(); ++i)
  {
    brush->SetColor(ToColor(LineColor(palette, lines[i].style)));
    d2d_context_->DrawTextLayout(D2D1::Point2F(margin + kPaddingX, y), layouts[i].Get(), brush.Get());
    y += heights[i] + kLineGap;
  }

  const HRESULT hr = d2d_context_->EndDraw();
  d2d_context_->SetTarget(nullptr);
  surface_->EndDraw();
  if (FAILED(hr))
  {
    ReleaseDevice();
    return false;
  }
  return SUCCEEDED(dcomp_device_->Commit());
}

} // namespace

std::unique_ptr<Overlay> CreateDCompOverlay(HINSTANCE instance)
{
  auto overlay = std::make_unique<DCompOverlay>();
  if (!overlay->Create(instance))
  {
    return nullptr;
  }
  return overlay;
}

} // namespace hoversize::ui
