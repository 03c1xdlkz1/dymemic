// ==WindhawkMod==
// @id              dynamic-island-messenger
// @name            Dynamic Island Messenger
// @description     Liquid-glass media and notification island for Windows.
// @version         1.0.0
// @author          OpenAI
// @include         explorer.exe
// @compilerOptions -ldwmapi -ld2d1 -ldwrite -luser32 -lgdi32 -lwinmm -lwindowsapp -lole32 -lshell32 -lwindowscodecs
// ==/WindhawkMod==

// ==WindhawkModSettings==
// - opacity: 35
//   $name: Background opacity
//   $description: Surface opacity from 0 (clear) to 255 (opaque).
// - glassRimIntensity: 180
//   $name: Glass rim intensity
//   $description: Brightness of the specular edge from 0 to 255.
// - offsetX: 0
//   $name: Horizontal offset
// - offsetY: 8
//   $name: Vertical offset
// - width: 220
//   $name: Collapsed width
// - height: 48
//   $name: Collapsed height
// ==/WindhawkModSettings==

#include <windows.h>
#include <windowsx.h>
#include <dwmapi.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <shellapi.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Media.Control.h>
#include <winrt/Windows.Storage.Streams.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <string_view>
#include <string>
#include <thread>
#include <vector>

using Microsoft::WRL::ComPtr;
using namespace winrt;
using namespace Windows::Media::Control;

namespace {

constexpr UINT kFrameMessage = WM_APP + 1;
constexpr UINT kSettingsMessage = WM_APP + 2;
constexpr UINT_PTR kFrameTimer = 1;
constexpr UINT kMenuOpacityBase = 4100;
constexpr UINT kMenuHide = 4200;
constexpr UINT kMenuSettings = 4201;
constexpr UINT kMenuQuit = 4202;
constexpr wchar_t kNotificationPipe[] = L"\\\\.\\pipe\\DynamicIslandMessenger";

enum class AccentState {
    Disabled = 0,
    EnableAcrylicBlurBehind = 4,
};

struct AccentPolicy {
    AccentState state;
    DWORD flags;
    DWORD gradientColor;
    DWORD animationId;
};

struct WindowCompositionAttributeData {
    int attribute;
    void* data;
    size_t size;
};

using SetWindowCompositionAttributeFn = BOOL(WINAPI*)(HWND, WindowCompositionAttributeData*);

class ApartmentScope {
public:
    explicit ApartmentScope(apartment_type type) {
        init_apartment(type);
    }

    ~ApartmentScope() {
        uninit_apartment();
    }

    ApartmentScope(const ApartmentScope&) = delete;
    ApartmentScope& operator=(const ApartmentScope&) = delete;
};

struct Settings {
    int opacity = 35;
    int rim = 180;
    int offsetX = 0;
    int offsetY = 8;
    int width = 220;
    int height = 48;
};

struct LiveInfo {
    std::wstring song;
    std::wstring artist;
    std::wstring app;
    std::wstring notificationTitle;
    std::wstring notificationBody;
    std::wstring appId;
    bool playing = false;
    bool hasSession = false;
    bool notificationActive = false;
    uint64_t artVersion = 0;
    std::shared_ptr<const std::vector<uint8_t>> art;
};

struct UiSnapshot {
    LiveInfo info;
    Settings settings;
    bool expanded = false;
    float width = 0;
    float height = 0;
    float hover = 0;
};

std::mutex g_stateMutex;
LiveInfo g_live;
Settings g_settings;
std::atomic<bool> g_stopping{false};
std::atomic<bool> g_expanded{false};
std::atomic<int> g_runtimeOpacity{-1};
std::atomic<DWORD> g_hideUntil{0};
std::atomic<unsigned> g_pendingAction{0};
HANDLE g_stopEvent = nullptr;
std::atomic<HWND> g_window{nullptr};
std::thread g_uiThread;
std::thread g_workerThread;
std::thread g_pipeThread;
std::atomic<DWORD> g_uiThreadId{0};

ComPtr<ID2D1Factory> g_d2dFactory;
ComPtr<ID2D1RenderTarget> g_renderTarget;
ComPtr<ID2D1LinearGradientBrush> g_rimBrush;
ComPtr<ID2D1LinearGradientBrush> g_innerBrush;
ComPtr<ID2D1SolidColorBrush> g_surfaceBrush;
ComPtr<ID2D1SolidColorBrush> g_shadowBrush;
ComPtr<ID2D1SolidColorBrush> g_textShadowBrush;
ComPtr<ID2D1SolidColorBrush> g_textBrush;
ComPtr<ID2D1SolidColorBrush> g_discBrush;
ComPtr<ID2D1SolidColorBrush> g_barBrush;
ComPtr<IDWriteFactory> g_writeFactory;
ComPtr<IDWriteTextFormat> g_textFormat;
ComPtr<IDWriteTextFormat> g_smallTextFormat;
ComPtr<IWICImagingFactory> g_wicFactory;
ComPtr<IWICBitmap> g_wicBitmap;
std::vector<uint8_t> g_pixels;
ComPtr<ID2D1Bitmap> g_albumBitmap;
uint64_t g_loadedArtVersion = 0;
int g_surfaceWidth = 0;
int g_surfaceHeight = 0;
HDC g_memoryDc = nullptr;
HBITMAP g_layeredBitmap = nullptr;
HGDIOBJ g_previousBitmap = nullptr;
void* g_layeredBits = nullptr;
bool g_layeredErrorLogged = false;
float g_animWidth = 220;
float g_animHeight = 48;
float g_velocityWidth = 0;
float g_velocityHeight = 0;
float g_velocityHover = 0;
float g_hover = 0;
bool g_isHovered = false;
bool g_isExpanded = false;
bool g_hidden = false;
DWORD g_lastTick = 0;

void ReadSettings() {
    Settings settings;
    settings.opacity = std::clamp(Wh_GetIntSetting(L"opacity"), 0, 255);
    settings.rim = std::clamp(Wh_GetIntSetting(L"glassRimIntensity"), 0, 255);
    settings.offsetX = std::clamp(Wh_GetIntSetting(L"offsetX"), -2000, 2000);
    settings.offsetY = std::clamp(Wh_GetIntSetting(L"offsetY"), -500, 1000);
    settings.width = std::clamp(Wh_GetIntSetting(L"width"), 160, 420);
    settings.height = std::clamp(Wh_GetIntSetting(L"height"), 36, 100);
    std::lock_guard<std::mutex> lock(g_stateMutex);
    g_settings = settings;
}

UiSnapshot GetSnapshot() {
    UiSnapshot snapshot;
    {
        std::lock_guard<std::mutex> lock(g_stateMutex);
        snapshot.info = g_live;
        snapshot.settings = g_settings;
    }
    int opacity = g_runtimeOpacity.load();
    if (opacity >= 0) {
        snapshot.settings.opacity = opacity;
    }
    snapshot.expanded = g_expanded.load();
    snapshot.width = g_animWidth;
    snapshot.height = g_animHeight;
    snapshot.hover = g_hover;
    return snapshot;
}

void SetNotification(const std::wstring& app,
                     const std::wstring& title,
                     const std::wstring& body,
                     const std::wstring& appId) {
    std::lock_guard<std::mutex> lock(g_stateMutex);
    g_live.app = app;
    g_live.notificationTitle = title;
    g_live.notificationBody = body;
    g_live.appId = appId;
    g_live.notificationActive = !title.empty() || !body.empty();
}

void UpdateAcrylic(HWND hwnd) {
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    auto setCompositionAttribute = reinterpret_cast<SetWindowCompositionAttributeFn>(
        GetProcAddress(user32, "SetWindowCompositionAttribute"));
    if (!setCompositionAttribute) {
        return;
    }
    AccentPolicy policy{};
    policy.state = AccentState::EnableAcrylicBlurBehind;
    policy.gradientColor = (18u << 24) | 0x00FFFFFFu;
    WindowCompositionAttributeData data{19, &policy, sizeof(policy)};
    setCompositionAttribute(hwnd, &data);
}

void ResetLayeredSurface() {
    if (g_memoryDc && g_previousBitmap) {
        SelectObject(g_memoryDc, g_previousBitmap);
    }
    if (g_layeredBitmap) {
        DeleteObject(g_layeredBitmap);
        g_layeredBitmap = nullptr;
    }
    if (g_memoryDc) {
        DeleteDC(g_memoryDc);
        g_memoryDc = nullptr;
    }
    g_previousBitmap = nullptr;
    g_layeredBits = nullptr;
}

bool CreateLayeredSurface(int width, int height) {
    ResetLayeredSurface();
    HDC screenDc = GetDC(nullptr);
    if (!screenDc) {
        Wh_Log(L"Unable to acquire screen DC for the overlay surface: %u", GetLastError());
        return false;
    }
    g_memoryDc = CreateCompatibleDC(screenDc);
    BITMAPINFO dibInfo{};
    dibInfo.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    dibInfo.bmiHeader.biWidth = width;
    dibInfo.bmiHeader.biHeight = -height;
    dibInfo.bmiHeader.biPlanes = 1;
    dibInfo.bmiHeader.biBitCount = 32;
    dibInfo.bmiHeader.biCompression = BI_RGB;
    g_layeredBitmap = CreateDIBSection(screenDc, &dibInfo, DIB_RGB_COLORS,
                                       &g_layeredBits, nullptr, 0);
    ReleaseDC(nullptr, screenDc);
    if (!g_memoryDc || !g_layeredBitmap || !g_layeredBits) {
        Wh_Log(L"Unable to create layered-window DIB surface: %u", GetLastError());
        ResetLayeredSurface();
        return false;
    }
    g_previousBitmap = SelectObject(g_memoryDc, g_layeredBitmap);
    if (!g_previousBitmap || g_previousBitmap == HGDI_ERROR) {
        Wh_Log(L"Unable to select overlay DIB into memory DC: %u", GetLastError());
        ResetLayeredSurface();
        return false;
    }
    g_layeredErrorLogged = false;
    return true;
}

bool CreateGraphics(int width, int height) {
    g_albumBitmap.Reset();
    g_rimBrush.Reset();
    g_innerBrush.Reset();
    g_surfaceBrush.Reset();
    g_shadowBrush.Reset();
    g_textShadowBrush.Reset();
    g_textBrush.Reset();
    g_discBrush.Reset();
    g_barBrush.Reset();
    g_renderTarget.Reset();
    g_wicBitmap.Reset();
    g_pixels.clear();
    if (FAILED(g_wicFactory->CreateBitmap(width, height, GUID_WICPixelFormat32bppPBGRA,
                                          WICBitmapCacheOnLoad, &g_wicBitmap))) {
        return false;
    }
    auto properties = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_UNKNOWN, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
    if (FAILED(g_d2dFactory->CreateWicBitmapRenderTarget(g_wicBitmap.Get(), properties,
                                                         &g_renderTarget))) {
        return false;
    }

    D2D1_GRADIENT_STOP rimStops[] = {
        {0.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.94f)},
        {0.42f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.10f)},
        {1.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.56f)},
    };
    ComPtr<ID2D1GradientStopCollection> stops;
    if (FAILED(g_renderTarget->CreateGradientStopCollection(rimStops, ARRAYSIZE(rimStops),
                                                             &stops))) {
        return false;
    }
    auto brushProperties = D2D1::LinearGradientBrushProperties(
        D2D1::Point2F(0, 0), D2D1::Point2F(0, static_cast<float>(height)));
    if (FAILED(g_renderTarget->CreateLinearGradientBrush(brushProperties, stops.Get(),
                                                          &g_rimBrush))) {
        return false;
    }
    D2D1_GRADIENT_STOP innerStops[] = {
        {0.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.16f)},
        {0.55f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.015f)},
        {1.0f, D2D1::ColorF(0.05f, 0.08f, 0.12f, 0.13f)},
    };
    ComPtr<ID2D1GradientStopCollection> innerStopsCollection;
    if (FAILED(g_renderTarget->CreateGradientStopCollection(
            innerStops, ARRAYSIZE(innerStops), &innerStopsCollection)) ||
        FAILED(g_renderTarget->CreateLinearGradientBrush(brushProperties,
                                                          innerStopsCollection.Get(),
                                                          &g_innerBrush))) {
        return false;
    }
    if (FAILED(g_renderTarget->CreateSolidColorBrush(D2D1::ColorF(0.025f, 0.035f, 0.05f, 0),
                                                      &g_surfaceBrush)) ||
        FAILED(g_renderTarget->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 0.34f),
                                                      &g_shadowBrush)) ||
        FAILED(g_renderTarget->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 0.48f),
                                                      &g_textShadowBrush)) ||
        FAILED(g_renderTarget->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1),
                                                      &g_textBrush)) ||
        FAILED(g_renderTarget->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 0.16f),
                                                      &g_discBrush)) ||
        FAILED(g_renderTarget->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 0.92f),
                                                      &g_barBrush))) {
        return false;
    }
    if (!CreateLayeredSurface(width, height)) {
        return false;
    }
    const UINT32 bufferSize = static_cast<UINT32>(width * height * 4);
    g_pixels.resize(bufferSize);
    g_surfaceWidth = width;
    g_surfaceHeight = height;
    g_loadedArtVersion = 0;
    return true;
}

bool CreateAlbumBitmap(const std::vector<uint8_t>& bytes) {
    g_albumBitmap.Reset();
    if (bytes.empty() || bytes.size() > MAXDWORD) {
        return false;
    }
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICFormatConverter> converter;
    if (FAILED(g_wicFactory->CreateStream(&stream)) ||
        FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(bytes.data()),
                                            static_cast<DWORD>(bytes.size()))) ||
        FAILED(g_wicFactory->CreateDecoderFromStream(stream.Get(), nullptr,
                                                      WICDecodeMetadataCacheOnLoad, &decoder)) ||
        FAILED(decoder->GetFrame(0, &frame)) ||
        FAILED(g_wicFactory->CreateFormatConverter(&converter)) ||
        FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA,
                                     WICBitmapDitherTypeNone, nullptr, 0,
                                     WICBitmapPaletteTypeCustom)) ||
        FAILED(g_renderTarget->CreateBitmapFromWicBitmap(converter.Get(), nullptr,
                                                          &g_albumBitmap))) {
        g_albumBitmap.Reset();
        return false;
    }
    return true;
}

void DrawText(const wchar_t* text, UINT32 length, IDWriteTextFormat* format,
              const D2D1_RECT_F& rect, float opacity = 1.0f) {
    if (!text || !length) {
        return;
    }
    g_textShadowBrush->SetColor(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.48f * opacity));
    g_textBrush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, opacity));
    D2D1_RECT_F shadowRect = rect;
    shadowRect.top += 1.0f;
    shadowRect.bottom += 1.0f;
    g_renderTarget->DrawText(text, length, format, shadowRect, g_textShadowBrush.Get(),
                             D2D1_DRAW_TEXT_OPTIONS_CLIP);
    g_renderTarget->DrawText(text, length, format, rect, g_textBrush.Get(),
                             D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

void RenderIsland(HWND hwnd, const UiSnapshot& snapshot) {
    if (!g_renderTarget || g_surfaceWidth <= 0 || g_surfaceHeight <= 0) {
        return;
    }
    if (snapshot.info.artVersion != g_loadedArtVersion) {
        if (snapshot.info.art &&
            !CreateAlbumBitmap(*snapshot.info.art)) {
            Wh_Log(L"Unable to decode media thumbnail.");
        }
        g_loadedArtVersion = snapshot.info.artVersion;
    }

    g_surfaceBrush->SetColor(
        D2D1::ColorF(0.025f, 0.035f, 0.05f,
                     static_cast<float>(snapshot.settings.opacity) / 255.0f));
    g_renderTarget->BeginDraw();
    g_renderTarget->Clear(D2D1::ColorF(0, 0, 0, 0));

    const float x = (g_surfaceWidth - snapshot.width) * 0.5f;
    const float y = (g_surfaceHeight - snapshot.height) * 0.5f;
    const float radius = snapshot.height * 0.5f;
    D2D1_ROUNDED_RECT shadowRect = D2D1::RoundedRect(
        D2D1::RectF(x - 2, y + 2, x + snapshot.width + 2, y + snapshot.height + 5),
        radius + 3, radius + 3);
    g_renderTarget->FillRoundedRectangle(shadowRect, g_shadowBrush.Get());

    D2D1_ROUNDED_RECT pill = D2D1::RoundedRect(
        D2D1::RectF(x, y, x + snapshot.width, y + snapshot.height), radius, radius);
    g_renderTarget->FillRoundedRectangle(pill, g_surfaceBrush.Get());
    g_renderTarget->FillRoundedRectangle(pill, g_innerBrush.Get());

    const float rimOpacity = static_cast<float>(snapshot.settings.rim) / 255.0f;
    g_rimBrush->SetOpacity(rimOpacity);
    g_renderTarget->DrawRoundedRectangle(pill, g_rimBrush.Get(), 1.5f);

    const bool showNotification = snapshot.info.notificationActive && snapshot.expanded;
    if (snapshot.expanded) {
        if (showNotification) {
            const float textLeft = x + 24;
            DrawText(snapshot.info.app.c_str(), static_cast<UINT32>(snapshot.info.app.size()),
                     g_smallTextFormat.Get(), D2D1::RectF(textLeft, y + 17, x + snapshot.width - 22,
                                                        y + 39), 0.78f);
            DrawText(snapshot.info.notificationTitle.c_str(),
                     static_cast<UINT32>(snapshot.info.notificationTitle.size()),
                     g_textFormat.Get(), D2D1::RectF(textLeft, y + 39, x + snapshot.width - 22,
                                                   y + 70));
            DrawText(snapshot.info.notificationBody.c_str(),
                     static_cast<UINT32>(snapshot.info.notificationBody.size()),
                     g_smallTextFormat.Get(), D2D1::RectF(textLeft, y + 70, x + snapshot.width - 22,
                                                        y + snapshot.height - 15), 0.88f);
        } else {
            const float artSize = std::min(58.0f, snapshot.height - 28.0f);
            const float artX = x + 20;
            const float artY = y + (snapshot.height - artSize) * 0.5f;
            if (g_albumBitmap) {
                g_renderTarget->DrawBitmap(g_albumBitmap.Get(),
                    D2D1::RectF(artX, artY, artX + artSize, artY + artSize), 1.0f,
                    D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            } else {
                g_renderTarget->FillEllipse(D2D1::Ellipse(
                    D2D1::Point2F(artX + artSize / 2, artY + artSize / 2),
                    artSize / 2, artSize / 2), g_discBrush.Get());
            }
            const float textX = x + 96;
            DrawText(snapshot.info.song.c_str(), static_cast<UINT32>(snapshot.info.song.size()),
                     g_textFormat.Get(), D2D1::RectF(textX, y + 21, x + snapshot.width - 24,
                                                   y + 52));
            DrawText(snapshot.info.artist.c_str(), static_cast<UINT32>(snapshot.info.artist.size()),
                     g_smallTextFormat.Get(), D2D1::RectF(textX, y + 55, x + snapshot.width - 24,
                                                        y + 79), 0.82f);
            const float controlsY = y + snapshot.height - 34;
            DrawText(L"|<", 2, g_smallTextFormat.Get(),
                     D2D1::RectF(x + snapshot.width - 146, controlsY, x + snapshot.width - 112,
                                 controlsY + 25));
            DrawText(snapshot.info.playing ? L"||" : L">", snapshot.info.playing ? 2 : 1,
                     g_smallTextFormat.Get(),
                     D2D1::RectF(x + snapshot.width - 96, controlsY, x + snapshot.width - 62,
                                 controlsY + 25));
            DrawText(L">|", 2, g_smallTextFormat.Get(),
                     D2D1::RectF(x + snapshot.width - 46, controlsY, x + snapshot.width - 20,
                                 controlsY + 25));
        }
    } else {
        if (g_albumBitmap) {
            const float size = snapshot.height - 14;
            g_renderTarget->DrawBitmap(g_albumBitmap.Get(),
                D2D1::RectF(x + 7, y + 7, x + 7 + size, y + 7 + size), 1.0f,
                D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        }
        const float barWidth = 2.4f;
        const float centerX = x + snapshot.width - 25;
        const float centerY = y + snapshot.height * 0.5f;
        for (int i = 0; i < 5; ++i) {
            float phase = static_cast<float>(GetTickCount64() % 1000) * 0.008f + i * 0.9f;
            float amplitude = snapshot.info.playing ? (0.25f + 0.75f * std::abs(std::sin(phase))) : 0.18f;
            float barHeight = std::max(3.0f, (snapshot.height - 20.0f) * amplitude);
            g_renderTarget->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(centerX + i * 5, centerY - barHeight / 2,
                                              centerX + i * 5 + barWidth,
                                              centerY + barHeight / 2), 1.2f, 1.2f),
                g_barBrush.Get());
        }
    }
    HRESULT drawResult = g_renderTarget->EndDraw();
    if (FAILED(drawResult)) {
        CreateGraphics(g_surfaceWidth, g_surfaceHeight);
        return;
    }
    if (FAILED(g_wicBitmap->CopyPixels(nullptr, static_cast<UINT>(g_surfaceWidth * 4),
                                       static_cast<UINT>(g_pixels.size()), g_pixels.data()))) {
        return;
    }

    if (!g_layeredBits || !g_memoryDc) {
        return;
    }
    memcpy(g_layeredBits, g_pixels.data(), g_pixels.size());
    HDC screenDc = GetDC(nullptr);
    if (!screenDc) {
        if (!g_layeredErrorLogged) {
            Wh_Log(L"Unable to acquire screen DC for layered update: %u", GetLastError());
            g_layeredErrorLogged = true;
        }
        return;
    }
    POINT source{0, 0};
    RECT windowRect{};
    GetWindowRect(hwnd, &windowRect);
    POINT destination{windowRect.left, windowRect.top};
    SIZE size{g_surfaceWidth, g_surfaceHeight};
    BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    if (!UpdateLayeredWindow(hwnd, screenDc, &destination, &size, g_memoryDc, &source,
                             0, &blend, ULW_ALPHA)) {
        if (!g_layeredErrorLogged) {
            Wh_Log(L"UpdateLayeredWindow failed: %u", GetLastError());
            g_layeredErrorLogged = true;
        }
    } else {
        g_layeredErrorLogged = false;
    }
    ReleaseDC(nullptr, screenDc);
}

int HexDigit(char value) {
    if (value >= '0' && value <= '9') return value - '0';
    if (value >= 'A' && value <= 'F') return value - 'A' + 10;
    if (value >= 'a' && value <= 'f') return value - 'a' + 10;
    return -1;
}

bool DecodePipeField(std::string_view encoded, std::wstring* decoded) {
    std::string utf8;
    utf8.reserve(encoded.size());
    for (size_t i = 0; i < encoded.size(); ++i) {
        if (encoded[i] != '%') {
            const unsigned char value = static_cast<unsigned char>(encoded[i]);
            if (value < 0x20 || value == 0x7f) return false;
            utf8.push_back(encoded[i]);
            continue;
        }
        if (i + 2 >= encoded.size()) return false;
        int high = HexDigit(encoded[i + 1]);
        int low = HexDigit(encoded[i + 2]);
        if (high < 0 || low < 0) return false;
        utf8.push_back(static_cast<char>((high << 4) | low));
        i += 2;
    }
    if (utf8.empty()) {
        decoded->clear();
        return true;
    }
    int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(),
                                     static_cast<int>(utf8.size()), nullptr, 0);
    if (length <= 0) return false;
    decoded->resize(length);
    return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(),
                               static_cast<int>(utf8.size()), decoded->data(), length) == length;
}

void HandlePipeLine(const std::string& line) {
    std::string_view fields[4];
    size_t start = 0;
    for (int i = 0; i < 4; ++i) {
        size_t end = line.find('\t', start);
        if (i < 3 && end == std::string::npos) return;
        if (i == 3 && end != std::string::npos) return;
        fields[i] = std::string_view(line).substr(
            start, end == std::string::npos ? line.size() - start : end - start);
        start = end == std::string::npos ? line.size() : end + 1;
    }

    std::wstring values[4];
    for (int i = 0; i < 4; ++i) {
        if (!DecodePipeField(fields[i], &values[i])) return;
    }
    for (const auto& value : values) {
        if (value.find(L'\0') != std::wstring::npos) return;
    }
    if (values[0].size() > 256 || values[1].size() > 512 ||
        values[2].size() > 4096 || values[3].size() > 512) {
        return;
    }
    SetNotification(values[0], values[1], values[2], values[3]);
    bool active = !values[1].empty() || !values[2].empty();
    g_expanded.store(active);
    if (HWND hwnd = g_window.load()) PostMessageW(hwnd, kFrameMessage, 0, 0);
}

bool WaitForPipeIo(HANDLE pipe, OVERLAPPED* overlapped, DWORD* transferred) {
    HANDLE handles[] = {g_stopEvent, overlapped->hEvent};
    DWORD result = WaitForMultipleObjects(ARRAYSIZE(handles), handles, FALSE, INFINITE);
    if (result == WAIT_OBJECT_0) {
        CancelIoEx(pipe, overlapped);
        GetOverlappedResult(pipe, overlapped, transferred, TRUE);
        return false;
    }
    return result == WAIT_OBJECT_0 + 1 &&
           GetOverlappedResult(pipe, overlapped, transferred, FALSE);
}

void NotificationPipeWorker() {
    while (!g_stopping.load()) {
        HANDLE pipe = CreateNamedPipeW(
            kNotificationPipe, PIPE_ACCESS_INBOUND | FILE_FLAG_OVERLAPPED,
            PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
            1, 0, 4096, 0, nullptr);
        if (pipe == INVALID_HANDLE_VALUE) {
            Wh_Log(L"Unable to create notification pipe: %u", GetLastError());
            WaitForSingleObject(g_stopEvent, 1000);
            continue;
        }

        OVERLAPPED overlapped{};
        overlapped.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!overlapped.hEvent) {
            CloseHandle(pipe);
            WaitForSingleObject(g_stopEvent, 1000);
            continue;
        }

        BOOL connected = ConnectNamedPipe(pipe, &overlapped);
        if (!connected) {
            DWORD error = GetLastError();
            if (error == ERROR_PIPE_CONNECTED) {
                connected = TRUE;
            } else if (error == ERROR_IO_PENDING) {
                DWORD transferred = 0;
                connected = WaitForPipeIo(pipe, &overlapped, &transferred);
            }
        }

        if (connected && !g_stopping.load()) {
            std::string message;
            char buffer[1024];
            while (!g_stopping.load() && message.size() < 32768) {
                ResetEvent(overlapped.hEvent);
                DWORD bytesRead = 0;
                BOOL read = ReadFile(pipe, buffer, sizeof(buffer), &bytesRead, &overlapped);
                if (!read) {
                    DWORD error = GetLastError();
                    if (error == ERROR_IO_PENDING) {
                        if (!WaitForPipeIo(pipe, &overlapped, &bytesRead)) break;
                    } else {
                        break;
                    }
                }
                if (!bytesRead) break;
                if (message.size() + bytesRead > 32768) break;
                message.append(buffer, bytesRead);
                size_t newline = message.find('\n');
                if (newline != std::string::npos) {
                    if (newline == message.size() - 1) {
                        HandlePipeLine(message.substr(0, newline));
                    }
                    break;
                }
            }
        }

        CancelIoEx(pipe, nullptr);
        DisconnectNamedPipe(pipe);
        CloseHandle(pipe);
        CloseHandle(overlapped.hEvent);
    }
}

void MediaWorker() {
    try {
        ApartmentScope apartment(apartment_type::multi_threaded);
        GlobalSystemMediaTransportControlsSessionManager manager =
            WaitForWinRt(GlobalSystemMediaTransportControlsSessionManager::RequestAsync());
        auto lastMediaPoll = DWORD{0};
        auto lastMediaErrorLog = DWORD{0};
        bool thumbnailErrorLogged = false;
        while (!g_stopping.load()) {
            unsigned action = g_pendingAction.exchange(0);
            try {
                auto session = manager.GetCurrentSession();
                if (session) {
                    if (action & 1u) WaitForWinRt(session.TrySkipPreviousAsync());
                    if (action & 2u) WaitForWinRt(session.TryTogglePlayPauseAsync());
                    if (action & 4u) WaitForWinRt(session.TrySkipNextAsync());
                }
            } catch (const hresult_error& error) {
                if (!g_stopping.load()) {
                    Wh_Log(L"Media transport command failed: 0x%08X",
                           static_cast<unsigned>(error.code()));
                }
            }
            DWORD now = GetTickCount();
            if (now - lastMediaPoll >= 800) {
                lastMediaPoll = now;
                try {
                    auto session = manager.GetCurrentSession();
                    if (session) {
                        auto properties = WaitForWinRt(session.TryGetMediaPropertiesAsync());
                        auto playback = session.GetPlaybackInfo();
                        std::vector<uint8_t> art;
                        bool thumbnailReadFailed = false;
                        try {
                            auto reference = properties.Thumbnail();
                            if (reference) {
                                auto stream = WaitForWinRt(reference.OpenReadAsync());
                                uint32_t size = static_cast<uint32_t>(
                                    std::min<uint64_t>(stream.Size(), 8 * 1024 * 1024));
                                if (size) {
                                    Windows::Storage::Streams::DataReader reader(
                                        stream.GetInputStreamAt(0));
                                    WaitForWinRt(reader.LoadAsync(size));
                                    art.resize(size);
                                    reader.ReadBytes(array_view<uint8_t>(art));
                                }
                            }
                        } catch (const hresult_error& error) {
                            thumbnailReadFailed = true;
                            if (!thumbnailErrorLogged) {
                                Wh_Log(L"Album thumbnail retrieval failed: 0x%08X",
                                       static_cast<unsigned>(error.code()));
                                thumbnailErrorLogged = true;
                            }
                        }
                        if (!thumbnailReadFailed) thumbnailErrorLogged = false;
                        std::lock_guard<std::mutex> lock(g_stateMutex);
                        bool artChanged = !art.empty() &&
                            (!g_live.art || *g_live.art != art);
                        g_live.song = properties.Title().c_str();
                        g_live.artist = properties.Artist().c_str();
                        g_live.playing = playback.PlaybackStatus() ==
                            GlobalSystemMediaTransportControlsSessionPlaybackStatus::Playing;
                        g_live.hasSession = true;
                        if (artChanged) {
                            g_live.art = std::make_shared<const std::vector<uint8_t>>(std::move(art));
                            ++g_live.artVersion;
                        }
                    } else {
                        std::lock_guard<std::mutex> lock(g_stateMutex);
                        g_live.song.clear();
                        g_live.artist.clear();
                        g_live.playing = false;
                        g_live.hasSession = false;
                        g_live.art.reset();
                        ++g_live.artVersion;
                    }
                } catch (const hresult_error& error) {
                    if (!g_stopping.load() &&
                        (!lastMediaErrorLog || now - lastMediaErrorLog >= 10000)) {
                        Wh_Log(L"Media session poll failed: 0x%08X",
                               static_cast<unsigned>(error.code()));
                        lastMediaErrorLog = now;
                    }
                }
            }
            WaitForSingleObject(g_stopEvent, 100);
        }
    } catch (const hresult_error& error) {
        Wh_Log(L"Media worker initialization failed: 0x%08X",
               static_cast<unsigned>(error.code()));
    } catch (...) {
        Wh_Log(L"Media worker initialization failed.");
    }
}

bool UpdateSurfaceSize() {
    HMONITOR monitor = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO monitorInfo{sizeof(monitorInfo)};
    if (!GetMonitorInfoW(monitor, &monitorInfo)) {
        Wh_Log(L"Unable to query primary monitor bounds: %u", GetLastError());
        return false;
    }
    Settings settings;
    {
        std::lock_guard<std::mutex> lock(g_stateMutex);
        settings = g_settings;
    }
    const int monitorWidth = monitorInfo.rcMonitor.right - monitorInfo.rcMonitor.left;
    const int monitorHeight = monitorInfo.rcMonitor.bottom - monitorInfo.rcMonitor.top;
    const int width = std::min(std::max(settings.width, 500), monitorWidth);
    const int height = std::min(std::max(settings.height, 176), monitorHeight);
    if (width != g_surfaceWidth || height != g_surfaceHeight) {
        if (!CreateGraphics(width, height)) {
            Wh_Log(L"Unable to resize Direct2D surface to %d x %d.", width, height);
            return false;
        }
    }
    return true;
}

void PositionWindow(HWND hwnd) {
    HMONITOR monitor = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO monitorInfo{sizeof(monitorInfo)};
    if (!GetMonitorInfoW(monitor, &monitorInfo)) {
        Wh_Log(L"Unable to position overlay on primary monitor: %u", GetLastError());
        return;
    }
    Settings settings;
    {
        std::lock_guard<std::mutex> lock(g_stateMutex);
        settings = g_settings;
    }
    const int monitorWidth = monitorInfo.rcMonitor.right - monitorInfo.rcMonitor.left;
    const int x = monitorInfo.rcMonitor.left + (monitorWidth - g_surfaceWidth) / 2 +
                  settings.offsetX;
    const int y = monitorInfo.rcMonitor.top + settings.offsetY;
    SetWindowPos(hwnd, HWND_TOPMOST, x, y, g_surfaceWidth, g_surfaceHeight,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

void ApplySettings(HWND hwnd) {
    ReadSettings();
    UpdateSurfaceSize();
    PositionWindow(hwnd);
    InvalidateRect(hwnd, nullptr, FALSE);
}

void OpenNotificationApp() {
    std::wstring appId;
    {
        std::lock_guard<std::mutex> lock(g_stateMutex);
        appId = g_live.appId;
    }
    if (!appId.empty()) {
        std::wstring target = L"shell:AppsFolder\\" + appId;
        ShellExecuteW(nullptr, L"open", target.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
}

void ShowQuickMenu(HWND hwnd, POINT point) {
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    AppendMenuW(menu, MF_STRING, kMenuOpacityBase + 20, L"Opacity: 20");
    AppendMenuW(menu, MF_STRING, kMenuOpacityBase + 35, L"Opacity: 35");
    AppendMenuW(menu, MF_STRING, kMenuOpacityBase + 55, L"Opacity: 55");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kMenuHide, L"Hide for 30 seconds");
    AppendMenuW(menu, MF_STRING, kMenuSettings, L"Windhawk settings...");
    AppendMenuW(menu, MF_STRING, kMenuQuit, L"Dismiss overlay");
    SetForegroundWindow(hwnd);
    UINT command = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON,
                                  point.x, point.y, 0, hwnd, nullptr);
    DestroyMenu(menu);
    if (command >= kMenuOpacityBase + 20 && command <= kMenuOpacityBase + 55) {
        g_runtimeOpacity.store(static_cast<int>(command - kMenuOpacityBase));
        InvalidateRect(hwnd, nullptr, FALSE);
    } else if (command == kMenuHide) {
        g_hideUntil.store(GetTickCount() + 30000);
        ShowWindow(hwnd, SW_HIDE);
    } else if (command == kMenuSettings) {
        MessageBoxW(hwnd,
            L"Open Windhawk, select Dynamic Island Messenger, then choose Settings.\n\n"
            L"Quick opacity changes apply only until the next settings reload.",
            L"Dynamic Island Messenger", MB_OK | MB_ICONINFORMATION);
    } else if (command == kMenuQuit) {
        g_hidden = true;
        ShowWindow(hwnd, SW_HIDE);
    }
}

template <typename AsyncOperation>
auto WaitForWinRt(const AsyncOperation& operation) {
    while (operation.Status() == Windows::Foundation::AsyncStatus::Started) {
        if (g_stopping.load()) {
            operation.Cancel();
            winrt::throw_hresult(HRESULT_FROM_WIN32(ERROR_CANCELLED));
        }
        WaitForSingleObject(g_stopEvent, 40);
    }
    return operation.get();
}

LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
        case WM_CREATE:
            UpdateAcrylic(hwnd);
            SetTimer(hwnd, kFrameTimer, 16, nullptr);
            PositionWindow(hwnd);
            return 0;
        case WM_TIMER:
        case kFrameMessage: {
            if (g_stopping.load()) {
                DestroyWindow(hwnd);
                return 0;
            }
            if (g_hidden) return 0;
            DWORD hideUntil = g_hideUntil.load();
            if (hideUntil && static_cast<LONG>(GetTickCount() - hideUntil) >= 0) {
                g_hideUntil.store(0);
                ShowWindow(hwnd, SW_SHOWNA);
            }
            DWORD now = GetTickCount();
            float dt = g_lastTick ? std::clamp((now - g_lastTick) / 1000.0f, 0.001f, 0.05f)
                                  : 0.016f;
            g_lastTick = now;
            UiSnapshot snapshot = GetSnapshot();
            float targetWidth = snapshot.expanded ? 460.0f :
                static_cast<float>(snapshot.settings.width);
            float targetHeight = snapshot.expanded ? 152.0f :
                static_cast<float>(snapshot.settings.height);
            if (snapshot.expanded && snapshot.info.notificationActive) targetHeight = 164.0f;
            targetWidth = std::min(targetWidth, static_cast<float>(g_surfaceWidth - 8));
            auto spring = [dt](float& value, float& velocity, float target) {
                constexpr float stiffness = 250.0f;
                constexpr float damping = 27.0f;
                velocity += (stiffness * (target - value) - damping * velocity) * dt;
                value += velocity * dt;
                if (std::abs(target - value) < 0.08f && std::abs(velocity) < 0.08f) {
                    value = target;
                    velocity = 0;
                }
            };
            spring(g_animWidth, g_velocityWidth, targetWidth);
            spring(g_animHeight, g_velocityHeight, targetHeight);
            spring(g_hover, g_velocityHover, g_isHovered ? 1.0f : 0.0f);
            snapshot.width = g_animWidth + g_hover * 4.0f;
            snapshot.height = g_animHeight + g_hover * 2.0f;
            snapshot.hover = g_hover;
            RenderIsland(hwnd, snapshot);
            return 0;
        }
        case WM_MOUSEMOVE: {
            TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&track);
            g_isHovered = true;
            return 0;
        }
        case WM_MOUSELEAVE:
            g_isHovered = false;
            return 0;
        case WM_NCHITTEST: {
            POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            ScreenToClient(hwnd, &point);
            RECT client{};
            GetClientRect(hwnd, &client);
            const float hitWidth = g_animWidth + g_hover * 4.0f;
            const float hitHeight = g_animHeight + g_hover * 2.0f;
            float left = (client.right - hitWidth) * 0.5f;
            float top = (client.bottom - hitHeight) * 0.5f;
            if (point.x < left || point.x > left + hitWidth ||
                point.y < top || point.y > top + hitHeight) {
                return HTTRANSPARENT;
            }
            return HTCLIENT;
        }
        case WM_DISPLAYCHANGE:
        case WM_DPICHANGED:
            if (UpdateSurfaceSize()) {
                PositionWindow(hwnd);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_LBUTTONUP: {
            POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            UiSnapshot snapshot = GetSnapshot();
            float x = (g_surfaceWidth - snapshot.width) * 0.5f;
            if (snapshot.expanded && snapshot.info.notificationActive) {
                OpenNotificationApp();
                g_expanded.store(false);
            } else if (snapshot.expanded && snapshot.info.hasSession) {
                const float y = (g_surfaceHeight - snapshot.height) * 0.5f;
                const float controlsTop = y + snapshot.height - 34.0f;
                const D2D1_RECT_F previousButton{
                    x + snapshot.width - 146.0f, controlsTop,
                    x + snapshot.width - 112.0f, controlsTop + 25.0f};
                const D2D1_RECT_F playButton{
                    x + snapshot.width - 96.0f, controlsTop,
                    x + snapshot.width - 62.0f, controlsTop + 25.0f};
                const D2D1_RECT_F nextButton{
                    x + snapshot.width - 46.0f, controlsTop,
                    x + snapshot.width - 20.0f, controlsTop + 25.0f};
                unsigned action = 0;
                if (point.y >= previousButton.top && point.y <= previousButton.bottom &&
                    point.x >= previousButton.left && point.x <= previousButton.right) {
                    action = 1u;
                } else if (point.y >= playButton.top && point.y <= playButton.bottom &&
                           point.x >= playButton.left && point.x <= playButton.right) {
                    action = 2u;
                } else if (point.y >= nextButton.top && point.y <= nextButton.bottom &&
                           point.x >= nextButton.left && point.x <= nextButton.right) {
                    action = 4u;
                }
                if (action) {
                    g_pendingAction.fetch_or(action);
                } else {
                    g_expanded.store(false);
                }
            } else {
                g_expanded.store(!snapshot.expanded);
            }
            return 0;
        }
        case WM_RBUTTONUP: {
            POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            ClientToScreen(hwnd, &point);
            ShowQuickMenu(hwnd, point);
            return 0;
        }
        case WM_APP + 4:
            g_hidden = false;
            g_expanded.store(false);
            ShowWindow(hwnd, SW_SHOWNA);
            return 0;
        case kSettingsMessage:
            ApplySettings(hwnd);
            return 0;
        case WM_DESTROY:
            KillTimer(hwnd, kFrameTimer);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

void ResetGraphics() {
    ResetLayeredSurface();
    g_albumBitmap.Reset();
    g_renderTarget.Reset();
    g_wicBitmap.Reset();
    g_rimBrush.Reset();
    g_innerBrush.Reset();
    g_surfaceBrush.Reset();
    g_shadowBrush.Reset();
    g_textShadowBrush.Reset();
    g_textBrush.Reset();
    g_discBrush.Reset();
    g_barBrush.Reset();
    g_textFormat.Reset();
    g_smallTextFormat.Reset();
    g_wicFactory.Reset();
    g_writeFactory.Reset();
    g_d2dFactory.Reset();
    g_pixels.clear();
}

void UiThread() {
    g_uiThreadId.store(GetCurrentThreadId());
    MSG initialMessage{};
    PeekMessageW(&initialMessage, nullptr, WM_USER, WM_USER, PM_NOREMOVE);
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(hr) && hr != RPC_E_CHANGED_MODE) {
        Wh_Log(L"Overlay COM initialization failed: 0x%08X", static_cast<unsigned>(hr));
        return;
    }
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &g_d2dFactory)) ||
        FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   reinterpret_cast<IUnknown**>(g_writeFactory.GetAddressOf()))) ||
        FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&g_wicFactory)))) {
        Wh_Log(L"Unable to initialize Direct2D/DirectWrite/WIC.");
        ResetGraphics();
        if (SUCCEEDED(hr)) CoUninitialize();
        return;
    }
    HRESULT textFormatHr = g_writeFactory->CreateTextFormat(
        L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
        DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 15.0f, L"en-us",
        &g_textFormat);
    if (SUCCEEDED(textFormatHr)) {
        textFormatHr = g_writeFactory->CreateTextFormat(
            L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
            DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 12.0f, L"en-us",
            &g_smallTextFormat);
    }
    if (FAILED(textFormatHr)) {
        Wh_Log(L"Unable to create DirectWrite text formats: 0x%08X",
               static_cast<unsigned>(textFormatHr));
        ResetGraphics();
        if (SUCCEEDED(hr)) CoUninitialize();
        return;
    }
    g_textFormat->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    g_smallTextFormat->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);

    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = WindowProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"WindhawkDynamicIslandWindow";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    if (!RegisterClassExW(&wc)) {
        Wh_Log(L"Unable to register overlay window class: %u", GetLastError());
        ResetGraphics();
        if (SUCCEEDED(hr)) CoUninitialize();
        return;
    }

    Settings settings;
    {
        std::lock_guard<std::mutex> lock(g_stateMutex);
        settings = g_settings;
    }
    HMONITOR monitor = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO monitorInfo{sizeof(monitorInfo)};
    GetMonitorInfoW(monitor, &monitorInfo);
    int screenWidth = monitorInfo.rcMonitor.right - monitorInfo.rcMonitor.left;
    g_surfaceWidth = std::min(std::max(settings.width, 500), screenWidth);
    g_surfaceHeight = std::min(std::max(settings.height, 176),
                               monitorInfo.rcMonitor.bottom - monitorInfo.rcMonitor.top);
    g_animWidth = static_cast<float>(settings.width);
    g_animHeight = static_cast<float>(settings.height);
    if (!CreateGraphics(g_surfaceWidth, g_surfaceHeight)) {
        Wh_Log(L"Unable to create Direct2D render surface.");
        UnregisterClassW(wc.lpszClassName, wc.hInstance);
        ResetGraphics();
        if (SUCCEEDED(hr)) CoUninitialize();
        return;
    }

    HWND hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED |
                                WS_EX_NOACTIVATE, wc.lpszClassName, L"Dynamic Island",
                                WS_POPUP, 0, 0, g_surfaceWidth, g_surfaceHeight,
                                nullptr, nullptr, wc.hInstance, nullptr);
    if (!hwnd) {
        Wh_Log(L"Unable to create overlay window: %u", GetLastError());
        UnregisterClassW(wc.lpszClassName, wc.hInstance);
        ResetGraphics();
        if (SUCCEEDED(hr)) CoUninitialize();
        return;
    }
    g_window.store(hwnd);
    PositionWindow(hwnd);
    ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    DestroyWindow(hwnd);
    g_window.store(nullptr);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    ResetGraphics();
    g_uiThreadId.store(0);
    if (SUCCEEDED(hr)) CoUninitialize();
}

}  // namespace

BOOL Wh_ModInit() {
    ReadSettings();
    g_stopping.store(false);
    g_expanded.store(false);
    g_runtimeOpacity.store(-1);
    g_hidden = false;
    g_stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!g_stopEvent) {
        Wh_Log(L"Unable to create worker stop event: %u", GetLastError());
        return FALSE;
    }
    try {
        g_uiThread = std::thread(UiThread);
        g_workerThread = std::thread(MediaWorker);
        g_pipeThread = std::thread(NotificationPipeWorker);
    } catch (...) {
        g_stopping.store(true);
        SetEvent(g_stopEvent);
        if (HWND hwnd = g_window.load()) PostMessageW(hwnd, WM_CLOSE, 0, 0);
        if (DWORD threadId = g_uiThreadId.load()) {
            PostThreadMessageW(threadId, WM_QUIT, 0, 0);
        }
        if (g_uiThread.joinable()) g_uiThread.join();
        if (g_workerThread.joinable()) g_workerThread.join();
        if (g_pipeThread.joinable()) g_pipeThread.join();
        CloseHandle(g_stopEvent);
        g_stopEvent = nullptr;
        Wh_Log(L"Unable to start Dynamic Island threads.");
        return FALSE;
    }
    Wh_Log(L"Dynamic Island Messenger initialized.");
    return TRUE;
}

void Wh_ModUninit() {
    g_stopping.store(true);
    if (g_stopEvent) SetEvent(g_stopEvent);
    HWND hwnd = g_window.load();
    if (hwnd) PostMessageW(hwnd, WM_CLOSE, 0, 0);
    if (DWORD threadId = g_uiThreadId.load()) {
        PostThreadMessageW(threadId, WM_QUIT, 0, 0);
    }
    if (g_workerThread.joinable()) g_workerThread.join();
    if (g_pipeThread.joinable()) g_pipeThread.join();
    if (g_uiThread.joinable()) g_uiThread.join();
    if (g_stopEvent) {
        CloseHandle(g_stopEvent);
        g_stopEvent = nullptr;
    }
    Wh_Log(L"Dynamic Island Messenger stopped.");
}

void Wh_ModSettingsChanged() {
    ReadSettings();
    HWND hwnd = g_window;
    if (hwnd) PostMessageW(hwnd, kSettingsMessage, 0, 0);
}