#include "common.h"

#include <gdiplus.h>
#include <algorithm>
#include <cmath>
#include <cwchar>
#include <cwctype>
#include <array>

namespace {
constexpr wchar_t windowClass[] = L"AntiTEST.Overlay";
constexpr UINT_PTR pageTimer = 1;

HWND window = nullptr;
MONITORINFO monitorInfo{};
Settings settings{};
std::vector<std::vector<std::wstring>> pages;
size_t pageIndex = 0;
float fontPixels = 16;
int boxWidth = 0;
int padding = 0;
int margin = 0;
int lineHeight = 0;
bool hasPageIndicator = false;
COLORREF pageColor = CLR_INVALID;

// Sample the destination once, before the overlay covers the page.
// Channel medians ignore isolated text, borders and icons.
COLORREF samplePage(HDC target, int x, int y, int width, int height) {
    HDC screen = GetDC(nullptr);
    if (!screen) return CLR_INVALID;
    const BOOL copied = BitBlt(target,0,0,width,height,screen,x,y,SRCCOPY);
    ReleaseDC(nullptr,screen);
    if (!copied) return CLR_INVALID;
    std::array<BYTE,81> red{}, green{}, blue{};
    int n = 0;
    for (int row=0; row<9; ++row) {
        for (int col=0; col<9; ++col) {
            COLORREF c = GetPixel(target,(2*col+1)*width/18,(2*row+1)*height/18);
            if (c == CLR_INVALID) continue;
            red[n]=GetRValue(c); green[n]=GetGValue(c); blue[n]=GetBValue(c);
            ++n;
        }
    }
    if (!n) return CLR_INVALID;
    auto median = [n](auto& channel) {
        std::nth_element(channel.begin(),channel.begin()+n/2,channel.begin()+n);
        return channel[n/2];
    };
    return RGB(median(red),median(green),median(blue));
}

bool useDarkInk(COLORREF c) {
    auto linear = [](BYTE v) {
        double t=v/255.0;
        return t<=0.04045 ? t/12.92 : std::pow((t+0.055)/1.055,2.4);
    };
    return 0.2126*linear(GetRValue(c))+0.7152*linear(GetGValue(c))+
           0.0722*linear(GetBValue(c)) > 0.179;
}

BYTE inkAlpha(double opacity) {
    // Keep a faint glyph even when the background is fully transparent.
    return static_cast<BYTE>(std::lround(255*std::sqrt(std::clamp(opacity,0.01,1.0))));
}

Gdiplus::Color color(const std::wstring& value, BYTE alpha, DWORD fallback) {
    wchar_t* end = nullptr;
    DWORD rgb = fallback;
    if (value.size() == 7 && value.front() == L'#') {
        const auto parsed = std::wcstoul(value.c_str() + 1, &end, 16);
        if (end == value.c_str() + 7) rgb = parsed;
    }
    return Gdiplus::Color(alpha, static_cast<BYTE>(rgb >> 16),
                         static_cast<BYTE>(rgb >> 8), static_cast<BYTE>(rgb));
}

UINT monitorDpi(HMONITOR monitor) {
    using GetDpi = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);
    static HMODULE shcore = LoadLibraryW(L"shcore.dll");
    static auto getDpi = shcore ? reinterpret_cast<GetDpi>(
        GetProcAddress(shcore, "GetDpiForMonitor")) : nullptr;
    UINT x = 96, y = 96;
    if (getDpi && SUCCEEDED(getDpi(monitor, 0, &x, &y))) return x;
    return GetDpiForSystem();
}

void configureText(Gdiplus::StringFormat& format) {
    format.SetFormatFlags(format.GetFormatFlags() | Gdiplus::StringFormatFlagsNoWrap |
                          Gdiplus::StringFormatFlagsMeasureTrailingSpaces);
}

void render() {
    if (!window || pages.empty()) return;
    const auto& lines = pages[pageIndex];
    const int height = 2 * padding + lineHeight *
        static_cast<int>(lines.size() + (hasPageIndicator ? 1 : 0));
    const auto& area = monitorInfo.rcWork;
    const auto& position = settings.position;
    int x = area.right - margin - boxWidth;
    int y = area.bottom - margin - height;
    if (position.find(L"left") != std::wstring::npos) x = area.left + margin;
    if (position.find(L"top") != std::wstring::npos) y = area.top + margin;
    if (position == L"center" || position == L"top-center" || position == L"bottom-center")
        x = area.left + (area.right - area.left - boxWidth) / 2;
    if (position == L"center") y = area.top + (area.bottom - area.top - height) / 2;

    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = boxWidth;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* pixels = nullptr;
    HDC dc = CreateCompatibleDC(nullptr);
    if (!dc) return;
    HBITMAP dib = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
    if (!dib || !pixels) {
        if (dib) DeleteObject(dib);
        DeleteDC(dc);
        return;
    }
    HGDIOBJ previous = SelectObject(dc, dib);
    if (settings.autoColors && pageColor==CLR_INVALID && !IsWindowVisible(window)) {
        pageColor=samplePage(dc,x,y,boxWidth,height);
        GdiFlush();
    }
    {
        Gdiplus::Bitmap bitmap(boxWidth, height, boxWidth * 4, PixelFormat32bppPARGB,
                               static_cast<BYTE*>(pixels));
        Gdiplus::Graphics graphics(&bitmap);
        graphics.Clear(Gdiplus::Color(0, 0, 0, 0));
        graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        graphics.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);

        const float width = static_cast<float>(boxWidth);
        const float h = static_cast<float>(height);
        const float diameter = (std::min)({static_cast<float>(padding * 2), width, h});
        Gdiplus::GraphicsPath shape;
        shape.AddArc(0.f, 0.f, diameter, diameter, 180.f, 90.f);
        shape.AddArc(width - diameter, 0.f, diameter, diameter, 270.f, 90.f);
        shape.AddArc(width - diameter, h - diameter, diameter, diameter, 0.f, 90.f);
        shape.AddArc(0.f, h - diameter, diameter, diameter, 90.f, 90.f);
        shape.CloseFigure();
        const auto alpha = static_cast<BYTE>(std::lround(255 * std::clamp(settings.backgroundOpacity, 0.0, 1.0)));
        const auto ink=inkAlpha(settings.backgroundOpacity);
        const bool automatic=settings.autoColors && pageColor!=CLR_INVALID;
        const BYTE tone=automatic && useDarkInk(pageColor) ? 0 : 255;
        Gdiplus::SolidBrush background(automatic
            ? Gdiplus::Color(alpha,GetRValue(pageColor),GetGValue(pageColor),GetBValue(pageColor))
            : color(settings.backgroundColor, alpha, 0));
        graphics.FillPath(&background, &shape);

        Gdiplus::Font font(L"Segoe UI", fontPixels, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
        Gdiplus::SolidBrush foreground(automatic ? Gdiplus::Color(ink,tone,tone,tone)
                                                : color(settings.fontColor,ink,0xffffff));
        Gdiplus::StringFormat format(Gdiplus::StringFormat::GenericTypographic());
        configureText(format);
        float textY = static_cast<float>(padding);
        for (const auto& line : lines) {
            graphics.DrawString(line.data(), static_cast<INT>(line.size()), &font,
                Gdiplus::PointF(static_cast<float>(padding), textY), &format, &foreground);
            textY += lineHeight;
        }
        if (hasPageIndicator) {
            const auto label = std::to_wstring(pageIndex + 1) + L" / " + std::to_wstring(pages.size());
            graphics.DrawString(label.c_str(), static_cast<INT>(label.size()), &font,
                Gdiplus::PointF(static_cast<float>(padding), textY), &format, &foreground);
        }
        graphics.Flush(Gdiplus::FlushIntentionSync);
#ifdef TEST_APP
        if(settings.fontSize==12 && settings.pageIntervalSeconds==1 && pages.size()==1){
            const CLSID png={0x557cf406,0x1a04,0x11d3,{0x9a,0x73,0,0,0xf8,0x1e,0xf3,0x2e}};
            bitmap.Save(L"docs/overlay.png",&png,nullptr);
        }
#endif
    }
    POINT destination{x, y};
    POINT source{0, 0};
    SIZE size{boxWidth, height};
    BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    if (UpdateLayeredWindow(window, nullptr, &destination, &size, dc, &source, 0, &blend, ULW_ALPHA)) {
        SetWindowPos(window, HWND_TOPMOST, 0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
    SelectObject(dc, previous);
    DeleteObject(dib);
    DeleteDC(dc);
}

LRESULT CALLBACK overlayProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_TIMER:
        if (wParam == pageTimer && pages.size() > 1 && IsWindowVisible(hwnd)) {
            pageIndex = (pageIndex + 1) % pages.size();
            render();
        }
        return 0;
    case WM_NCHITTEST:
        return HTTRANSPARENT;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_NCDESTROY:
        window = nullptr;
        break;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

bool ensureWindow() {
    if (window) return true;
    const auto instance = GetModuleHandleW(nullptr);
    WNDCLASSW cls{};
    cls.hInstance = instance;
    cls.lpszClassName = windowClass;
    cls.lpfnWndProc = overlayProc;
    if (!RegisterClassW(&cls) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
    window = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST |
            WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, windowClass, L"AntiTEST", WS_POPUP,
            0, 0, 0, 0, nullptr, nullptr, instance, nullptr);
    return window != nullptr;
}

std::vector<std::wstring> wrap(const std::wstring& text, Gdiplus::Graphics& graphics,
                              const Gdiplus::Font& font, float width) {
    std::vector<std::wstring> lines;
    Gdiplus::StringFormat format(Gdiplus::StringFormat::GenericTypographic());
    configureText(format);
    size_t start = 0;
    do {
        const auto next = text.find_first_of(L"\r\n", start);
        const size_t end = next == std::wstring::npos ? text.size() : next;
        if (start == end) lines.emplace_back();
        while (start < end) {
            // Search UTF-16 boundaries so fallback wrapping preserves surrogate pairs.
            size_t low = 1, high = (std::min)(end - start, size_t{4096}), fit = 0;
            while (low <= high) {
                const size_t count = low + (high - low) / 2;
                Gdiplus::RectF bounds;
                graphics.MeasureString(text.data() + start, static_cast<INT>(count),
                    &font, Gdiplus::PointF(0.f, 0.f), &format, &bounds);
                if (bounds.Width <= width) {
                    fit = count;
                    low = count + 1;
                } else {
                    high = count - 1;
                }
            }
            fit = (std::max)(fit, size_t{1});
            if (start + fit < end && text[start + fit] >= 0xdc00 && text[start + fit] <= 0xdfff &&
                text[start + fit - 1] >= 0xd800 && text[start + fit - 1] <= 0xdbff) {
                if (fit == 1) ++fit;
                else --fit;
            }
            if (start + fit < end && !std::iswspace(text[start + fit])) {
                size_t wordEnd = fit;
                while (wordEnd > 0 && !std::iswspace(text[start + wordEnd - 1])) --wordEnd;
                if (wordEnd > 0) fit = wordEnd;
            }
            size_t visible = fit;
            while (visible > 0 && std::iswspace(text[start + visible - 1])) --visible;
            lines.emplace_back(text, start, visible);
            start += fit;
            while (start < end && std::iswspace(text[start])) ++start;
        }
        if (next == std::wstring::npos) break;
        start = next + 1;
        if (text[next] == L'\r' && start < text.size() && text[start] == L'\n') ++start;
    } while (start <= text.size());
    return lines;
}
}

void showOverlay(HMONITOR monitor, const Settings& s, const std::wstring& text, bool processing) {
    if (!monitor) monitor = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    monitorInfo.cbSize = sizeof(monitorInfo);
    if (!GetMonitorInfoW(monitor, &monitorInfo) || !ensureWindow()) return;
    KillTimer(window, pageTimer);
    pageIndex = 0;
    pages.clear();
    settings = s;
    pageColor = CLR_INVALID;
    const UINT dpi = monitorDpi(monitor);
    const auto& area = monitorInfo.rcWork;
    margin = std::clamp(MulDiv(s.margin, dpi, 96), 0,
        static_cast<int>((std::max)(0L, (std::min)(area.right - area.left, area.bottom - area.top) / 4)));
    padding = (std::max)(1, MulDiv(14, dpi, 96));
    boxWidth = (std::min)(static_cast<int>(area.right - area.left) - 2 * margin,
                         (std::max)(2 * padding + 1, MulDiv(s.maxWidth, dpi, 96)));
    if (boxWidth <= 0) return;
    fontPixels = static_cast<float>((std::max)(1, MulDiv(s.fontSize, dpi, 96)));
    Gdiplus::Bitmap scratch(1, 1, PixelFormat32bppPARGB);
    Gdiplus::Graphics graphics(&scratch);
    Gdiplus::Font font(L"Segoe UI", fontPixels, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    lineHeight = (std::max)(1, static_cast<int>(std::ceil(font.GetHeight(&graphics) * 1.12f)));
    auto lines = wrap(text, graphics, font, static_cast<float>((std::max)(1, boxWidth - 2 * padding)));
    const int pageHeight = (std::min)(static_cast<int>(area.bottom - area.top) - 2 * margin, MulDiv(320, dpi, 96));
    const int available = pageHeight - 2 * padding;
    const size_t capacity = static_cast<size_t>((std::max)(1, available / lineHeight));
    hasPageIndicator = !processing && lines.size() > capacity && capacity > 1;
    const size_t stride = capacity - (hasPageIndicator ? 1 : 0);
    for (size_t i = 0; i < lines.size(); i += stride) {
        const auto end = (std::min)(i + stride, lines.size());
        pages.emplace_back(lines.begin() + i, lines.begin() + end);
        if (processing) break;
    }
    render();
    if (pages.size() > 1) {
        SetTimer(window, pageTimer, 1000U * static_cast<UINT>(std::clamp(s.pageIntervalSeconds, 1, 86400)), nullptr);
    }
}

void hideOverlay() {
    if (!window) return;
    KillTimer(window, pageTimer);
    ShowWindow(window, SW_HIDE);
}

HWND overlayHandle() {
    return window;
}

