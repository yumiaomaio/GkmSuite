/**
 * @file toast_overlay.cpp
 * @brief Standalone top-center click-through Direct2D global toast overlay.
 *
 * Key Mechanisms:
 * - Gakumas Two-Layer Asymmetric Card: Draws an outer warm-gray frame (4/18/4/18 radii) under
 *   an inset white card (10.5/17.5/22/17.5 radii) inside a 0.95-opacity D2D layer, creating
 *   smooth curved spandrel corners with high legibility over both bright and dark game scenes.
 * - Zero Game Render Pollution: Uses DCompHudWindow (WARP + layered/DComp) on the shared
 *   D2dUI::OverlayRuntime UI thread so toasts render crisp CJK/Latin glyphs without touching
 *   game render targets, screenshots, or focus.
 * - Permanent Click-Through: Registers an off-canvas dummy hit rect so WS_EX_TRANSPARENT stays
 *   active and mouse events always pass cleanly through to the game.
 * - Coalesced Updates: Rapid Show calls smoothly replace the text and reset the hold timer
 *   without flickering opacity back to zero, then auto-hide when fade-out completes.
 */

#include "view/toast/toast_overlay.hpp"
#include "view/common/overlay_runtime.hpp"
#include "view/common/overlay_window.hpp"
#include "view/common/utils.hpp"

#include "core/util/log.hpp"
#include "core/util/platform.hpp"

#include <d2d1_1.h>
#include <dwrite.h>
#include <windows.h>
#include <wrl/client.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <memory>
#include <numbers>
#include <string>

namespace GlobalToast {
namespace {

using Microsoft::WRL::ComPtr;

constexpr bool kLog = true;
constexpr float kCanvasWidth = 720.0f;
constexpr float kCanvasHeight = 64.0f;
constexpr float kCardHeight = 36.0f;
constexpr float kCardTop = 10.0f;
constexpr float kCardBaseOpacity = 0.95f;
constexpr float kFadeInMs = 170.0f;
constexpr float kFadeOutMs = 220.0f;

struct ToastState {
    bool active = false;
    bool fadeInComplete = false;
    bool hideQueued = false;
    std::wstring tag;
    std::wstring message;
    Tone tone = Tone::Neutral;
    float durationMs = 1600.0f;
    std::chrono::steady_clock::time_point phaseStart{};
};

struct ToneColors {
    D2D1_COLOR_F accent{};
    D2D1_COLOR_F tagText{};
};

// UI-thread-only state
std::unique_ptr<D2dUI::DCompHudWindow> toastWindow;
ToastState toastState{};
D2dUI::BrushCache brushCache;
ComPtr<IDWriteTextFormat> fmtMessage;
ComPtr<IDWriteTextFormat> fmtTag;
ComPtr<ID2D1StrokeStyle> roundStroke;
bool lifecycleHooksRegistered = false;

ToneColors ResolveToneColors(Tone tone, D2dUI::AccentTheme theme) {
    switch (tone) {
    case Tone::Success:
        return {
            .accent = D2dUI::HexColor(0x18A0FB),
            .tagText = D2dUI::HexColor(0x0369A1),
        };
    case Tone::Warning:
        return {
            .accent = D2dUI::HexColor(0xF59E0B),
            .tagText = D2dUI::HexColor(0xB45309),
        };
    case Tone::Neutral:
    default:
        if (theme == D2dUI::AccentTheme::Orange) {
            return {
                .accent = D2dUI::HexColor(0xF78E1E),
                .tagText = D2dUI::HexColor(0xC2410C),
            };
        }
        return {
            .accent = D2dUI::HexColor(0x29B6C1),
            .tagText = D2dUI::HexColor(0x0F766E),
        };
    }
}

ComPtr<ID2D1PathGeometry> CreateAsymmetricRectGeometry(
    ID2D1Factory* factory, D2D1_RECT_F rect, float topLeft, float topRight, float bottomRight, float bottomLeft
) {
    ComPtr<ID2D1PathGeometry> geo;
    if (!factory || FAILED(factory->CreatePathGeometry(&geo))) return nullptr;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(geo->Open(&sink))) return nullptr;
    D2dUI::AddRoundedRectFigure(sink.Get(), rect, topLeft, topRight, bottomRight, bottomLeft);
    if (FAILED(sink->Close())) return nullptr;
    return geo;
}

ComPtr<ID2D1PathGeometry>
CreateFourPointStarGeometry(ID2D1Factory* factory, D2D1_POINT_2F center, float outerRadius, float innerRadius) {
    ComPtr<ID2D1PathGeometry> geo;
    if (!factory || FAILED(factory->CreatePathGeometry(&geo))) return nullptr;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(geo->Open(&sink))) return nullptr;

    constexpr int kPoints = 8;
    sink->BeginFigure(D2D1::Point2F(center.x, center.y - outerRadius), D2D1_FIGURE_BEGIN_FILLED);
    for (int i = 1; i < kPoints; ++i) {
        const float angle = (static_cast<float>(i) * 45.0f - 90.0f) * std::numbers::pi_v<float> / 180.0f;
        const float radius = (i % 2 == 0) ? outerRadius : innerRadius;
        sink->AddLine(D2D1::Point2F(center.x + radius * std::cos(angle), center.y + radius * std::sin(angle)));
    }
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    if (FAILED(sink->Close())) return nullptr;
    return geo;
}

void DrawStatusGlyph(
    ID2D1DeviceContext* dc, ID2D1Factory* factory, ID2D1SolidColorBrush* brush, D2D1_POINT_2F center, Tone tone,
    D2D1_COLOR_F color
) {
    brush->SetColor(color);
    if (tone == Tone::Success) {
        ComPtr<ID2D1PathGeometry> checkGeo;
        if (factory && SUCCEEDED(factory->CreatePathGeometry(&checkGeo))) {
            ComPtr<ID2D1GeometrySink> sink;
            if (SUCCEEDED(checkGeo->Open(&sink))) {
                sink->BeginFigure(D2D1::Point2F(center.x - 5.2f, center.y + 0.3f), D2D1_FIGURE_BEGIN_HOLLOW);
                sink->AddLine(D2D1::Point2F(center.x - 1.4f, center.y + 4.0f));
                sink->AddLine(D2D1::Point2F(center.x + 5.2f, center.y - 3.6f));
                sink->EndFigure(D2D1_FIGURE_END_OPEN);
                if (SUCCEEDED(sink->Close())) {
                    dc->DrawGeometry(checkGeo.Get(), brush, 2.25f, roundStroke.Get());
                }
            }
        }
        return;
    }

    if (tone == Tone::Warning) {
        dc->DrawEllipse(D2D1::Ellipse(center, 6.2f, 6.2f), brush, 1.7f);
        dc->DrawLine(
            D2D1::Point2F(center.x, center.y - 3.1f), D2D1::Point2F(center.x, center.y + 0.8f), brush, 1.8f,
            roundStroke.Get()
        );
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(center.x, center.y + 3.2f), 1.0f, 1.0f), brush);
        return;
    }

    if (const auto starGeo = CreateFourPointStarGeometry(factory, center, 6.8f, 2.3f)) {
        dc->FillGeometry(starGeo.Get(), brush);
    }
}

void EnsureResources() {
    if (!toastWindow) return;
    IDWriteFactory* dw = toastWindow->DWrite();
    if (!dw) return;

    if (!fmtMessage) {
        fmtMessage = D2dUI::MakeFont(dw, L"Microsoft YaHei UI", 12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        if (fmtMessage) {
            ComPtr<IDWriteInlineObject> ellipsis;
            if (SUCCEEDED(dw->CreateEllipsisTrimmingSign(fmtMessage.Get(), &ellipsis))) {
                DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
                fmtMessage->SetTrimming(&trimming, ellipsis.Get());
            }
        }
    }
    if (!fmtTag) {
        fmtTag = D2dUI::MakeFont(dw, L"Segoe UI", 10.5f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
    }
    if (!roundStroke) {
        roundStroke = D2dUI::MakeRoundStrokeStyle(toastWindow->Factory());
    }
}

bool RenderToast(ID2D1DeviceContext* dc, D2D1_SIZE_F) {
    if (!toastState.active || !dc || !toastWindow) return false;
    EnsureResources();

    const auto now = std::chrono::steady_clock::now();
    const float elapsedMs = std::max(0.0f, D2dUI::ElapsedMs(toastState.phaseStart, now));

    float opacity = 1.0f;
    float slideY = 0.0f;
    if (!toastState.fadeInComplete) {
        if (elapsedMs < kFadeInMs) {
            const float u = D2dUI::EaseOutCubic(elapsedMs / kFadeInMs);
            opacity = std::max(0.15f, u);
            slideY = (1.0f - u) * -8.0f;
        } else {
            toastState.fadeInComplete = true;
            toastState.phaseStart = now;
        }
    }

    if (toastState.fadeInComplete) {
        const float holdElapsed = D2dUI::ElapsedMs(toastState.phaseStart, now);
        if (holdElapsed >= toastState.durationMs + kFadeOutMs) {
            toastState.active = false;
            if (!toastState.hideQueued) {
                toastState.hideQueued = true;
                D2dUI::OverlayRuntime::PostTask([] {
                    toastState.hideQueued = false;
                    if (toastWindow && !toastState.active) {
                        toastWindow->Hide();
                    }
                });
            }
            return false;
        }
        if (holdElapsed > toastState.durationMs) {
            const float u = 1.0f - std::clamp((holdElapsed - toastState.durationMs) / kFadeOutMs, 0.0f, 1.0f);
            opacity = u;
            slideY = (1.0f - u) * -5.0f;
        }
    }

    if (opacity <= 0.01f) {
        return true;
    }

    IDWriteFactory* dw = toastWindow->DWrite();
    ID2D1Factory* factory = toastWindow->Factory();
    auto* br = brushCache.Get(dc, D2dUI::HexColor(0xFFFFFF));
    if (!dw || !factory || !br || !fmtMessage) return false;

    const D2dUI::AccentTheme theme = D2dUI::OverlayRuntime::GetAccentTheme();
    const ToneColors tc = ResolveToneColors(toastState.tone, theme);

    const bool hasTag = !toastState.tag.empty() && fmtTag;
    const float padLeft = hasTag ? 11.0f : 13.0f;
    constexpr float padRight = 15.0f;
    const float gap = hasTag ? 9.0f : 8.0f;
    const float tagW = hasTag ? (D2dUI::MeasureWidth(dw, fmtTag.Get(), toastState.tag) + 14.0f) : 7.0f;
    const float msgRawW = D2dUI::MeasureWidth(dw, fmtMessage.Get(), toastState.message);
    constexpr float glyphGap = 8.0f;
    constexpr float glyphW = 16.0f;
    constexpr float maxCardW = kCanvasWidth - 24.0f;
    const float cardW =
        std::min(maxCardW, std::max(116.0f, padLeft + tagW + gap + msgRawW + glyphGap + glyphW + padRight));

    const float cardLeft = (kCanvasWidth - cardW) * 0.5f;
    const float cardTop = kCardTop + slideY;
    const D2D1_RECT_F cardRect = D2D1::RectF(cardLeft, cardTop, cardLeft + cardW, cardTop + kCardHeight);
    const float cardCy = (cardRect.top + cardRect.bottom) * 0.5f;

    const auto outerGeo = CreateAsymmetricRectGeometry(factory, cardRect, 4.0f, 18.0f, 4.0f, 18.0f);
    const D2D1_RECT_F innerRect =
        D2D1::RectF(cardRect.left + 0.6f, cardRect.top + 0.6f, cardRect.right - 0.6f, cardRect.bottom - 0.6f);
    const auto innerGeo = CreateAsymmetricRectGeometry(factory, innerRect, 10.5f, 17.5f, 22.0f, 17.5f);
    if (!outerGeo || !innerGeo) return false;

    // Draw soft multi-ring drop shadows outside the 0.95 card layer for bright-scene lift.
    static constexpr float kShadowAlphas[3] = {0.09f, 0.055f, 0.025f};
    static constexpr float kShadowOffsetsY[3] = {1.5f, 3.2f, 5.2f};
    static constexpr float kShadowExpandX[3] = {0.5f, 1.5f, 2.8f};
    for (int i = 0; i < 3; ++i) {
        const D2D1_RECT_F shadowRect = D2D1::RectF(
            cardRect.left - kShadowExpandX[i], cardRect.top + kShadowOffsetsY[i] * 0.4f,
            cardRect.right + kShadowExpandX[i], cardRect.bottom + kShadowOffsetsY[i]
        );
        if (const auto shadowGeo = CreateAsymmetricRectGeometry(factory, shadowRect, 4.5f, 18.5f, 4.5f, 18.5f)) {
            br->SetColor(D2dUI::RgbaColor(18, 22, 30, kShadowAlphas[i] * opacity));
            dc->FillGeometry(shadowGeo.Get(), br);
        }
    }

    // Group the two-layer card inside a 0.95 opacity layer so backing/white layers never compound alpha.
    const D2D1_RECT_F layerBounds =
        D2D1::RectF(cardRect.left - 2.0f, cardRect.top - 2.0f, cardRect.right + 2.0f, cardRect.bottom + 2.0f);
    dc->PushLayer(
        D2D1::LayerParameters(
            layerBounds, nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::Matrix3x2F::Identity(),
            kCardBaseOpacity * opacity
        ),
        nullptr
    );

    // 1. Warm-gray outer backing (exposed at TL & BR smooth arc spandrels)
    br->SetColor(D2dUI::HexColor(0xEBE7DF));
    dc->FillGeometry(outerGeo.Get(), br);

    // 2. Inset white card with larger TL & BR radii
    br->SetColor(D2dUI::HexColor(0xFFFFFF));
    dc->FillGeometry(innerGeo.Get(), br);

    // 3. Tiny 4-point star nested in the bottom-right spandrel
    if (const auto cornerStar = CreateFourPointStarGeometry(
            factory, D2D1::Point2F(cardRect.right - 5.8f, cardRect.bottom - 5.8f), 3.6f, 1.2f
        )) {
        br->SetColor(D2dUI::HexColor(0xCFCAC0));
        dc->FillGeometry(cornerStar.Get(), br);
    }

    // 4. Outer warm-gray border stroke
    br->SetColor(D2dUI::HexColor(0xD3CEC5));
    dc->DrawGeometry(outerGeo.Get(), br, 1.2f);

    // 5. Left Tag badge or indicator dot
    float contentX = cardLeft + padLeft;
    if (hasTag) {
        const D2D1_RECT_F tagRect = D2D1::RectF(contentX, cardCy - 10.0f, contentX + tagW, cardCy + 10.0f);
        if (const auto tagGeo = CreateAsymmetricRectGeometry(factory, tagRect, 5.5f, 8.5f, 5.5f, 8.5f)) {
            D2D1_COLOR_F tagBg = tc.accent;
            tagBg.a = 0.13f;
            br->SetColor(tagBg);
            dc->FillGeometry(tagGeo.Get(), br);

            D2D1_COLOR_F tagBd = tc.accent;
            tagBd.a = 0.45f;
            br->SetColor(tagBd);
            dc->DrawGeometry(tagGeo.Get(), br, 1.0f);
        }

        br->SetColor(tc.tagText);
        dc->DrawText(toastState.tag.c_str(), static_cast<UINT32>(toastState.tag.size()), fmtTag.Get(), tagRect, br);
        contentX = tagRect.right + gap;
    } else {
        const float dotCx = contentX + tagW * 0.5f;
        D2D1_COLOR_F halo = tc.accent;
        halo.a = 0.20f;
        br->SetColor(halo);
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(dotCx, cardCy), 5.5f, 5.5f), br);

        br->SetColor(tc.accent);
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(dotCx, cardCy), 3.0f, 3.0f), br);
        contentX += tagW + gap;
    }

    // 6. Right status glyph
    const D2D1_POINT_2F glyphCenter = D2D1::Point2F(cardRect.right - padRight - glyphW * 0.5f, cardCy);
    DrawStatusGlyph(dc, factory, br, glyphCenter, toastState.tone, tc.accent);

    // 7. Message text
    const D2D1_RECT_F msgRect = D2D1::RectF(
        contentX, cardRect.top, std::max(contentX, glyphCenter.x - glyphW * 0.5f - glyphGap), cardRect.bottom
    );
    br->SetColor(D2dUI::HexColor(0x252830));
    dc->DrawText(
        toastState.message.c_str(), static_cast<UINT32>(toastState.message.size()), fmtMessage.Get(), msgRect, br
    );

    dc->PopLayer();
    return true;
}

void EnsureToastWindowOnUIThread() {
    if (!lifecycleHooksRegistered) {
        lifecycleHooksRegistered = true;
        D2dUI::OverlayRuntime::AddUIShutdownHook([] {
            toastState.active = false;
            fmtMessage.Reset();
            fmtTag.Reset();
            roundStroke.Reset();
            brushCache.Reset();
            if (toastWindow) {
                D2dUI::OverlayRuntime::UntrackWindow(toastWindow.get());
                toastWindow->Destroy();
                toastWindow.reset();
            }
        });
        D2dUI::OverlayRuntime::AddProcessTerminateHook([] {
            toastState.active = false;
            fmtMessage.Detach();
            fmtTag.Detach();
            roundStroke.Detach();
            toastWindow.release();
        });
        D2dUI::OverlayRuntime::SubscribeThemeChanged([](D2dUI::AccentTheme) {
            D2dUI::OverlayRuntime::PostTask([] {
                if (toastWindow && toastState.active) {
                    toastWindow->RequestRender();
                }
            });
        });
    }

    if (toastWindow) return;

    HWND gameHwnd = GetHWnd();
    if (!gameHwnd || !IsWindow(gameHwnd)) {
        log_write<kLog>(L"[toast_d2d] Game HWND unavailable\n");
        return;
    }

    toastWindow = std::make_unique<D2dUI::DCompHudWindow>();
    if (!toastWindow->Create(
            gameHwnd, L"GkmD2dGlobalToastOverlay", L"GkmHook Global Toast", static_cast<int>(kCanvasWidth),
            static_cast<int>(kCanvasHeight), 0, true
        )) {
        log_write<kLog>(L"[toast_d2d] Failed to create Global Toast window\n");
        toastWindow.reset();
        return;
    }

    toastWindow->SetAnchor(D2dUI::AnchorMode::TopCenter, 12);
    toastWindow->SetAlwaysClickThrough(true);
    toastWindow->SetRenderCallback(RenderToast);
    D2dUI::OverlayRuntime::TrackWindow(toastWindow.get());
    RECT rc{};
    GetWindowRect(toastWindow->Hwnd(), &rc);
    log_write<kLog>(
        L"[toast_d2d] Created toastWindow={:p} host={:p} rect=({},{},{},{})\n", static_cast<void*>(toastWindow->Hwnd()),
        static_cast<void*>(gameHwnd), rc.left, rc.top, rc.right, rc.bottom
    );
}

} // namespace

void Show(std::wstring_view message, Tone tone, uint32_t durationMs) {
    ShowWithTag({}, message, tone, durationMs);
}

void ShowWithTag(std::wstring_view tag, std::wstring_view message, Tone tone, uint32_t durationMs) {
    if (message.empty()) return;
    if (!D2dUI::OverlayRuntime::EnsureStarted()) {
        log_write<kLog>(L"[toast_d2d] OverlayRuntime::EnsureStarted failed\n");
        return;
    }

    std::wstring tagCopy(tag);
    std::wstring msgCopy(message);
    const float clampedMs = static_cast<float>(std::clamp<uint32_t>(durationMs, 400, 10000));

    D2dUI::OverlayRuntime::PostTask([tagCopy = std::move(tagCopy), msgCopy = std::move(msgCopy), tone,
                                     clampedMs]() mutable {
        EnsureToastWindowOnUIThread();
        if (!toastWindow) return;

        const bool wasAlreadyShowing = toastState.active && toastWindow->IsVisible();
        toastState.active = true;
        toastState.fadeInComplete = wasAlreadyShowing;
        toastState.hideQueued = false;
        toastState.tag = std::move(tagCopy);
        toastState.message = std::move(msgCopy);
        toastState.tone = tone;
        toastState.durationMs = clampedMs;
        toastState.phaseStart = std::chrono::steady_clock::now();

        if (!toastWindow->IsVisible()) {
            toastWindow->Show();
        } else {
            toastWindow->RequestRender();
        }
    });
}

void Hide() {
    if (!D2dUI::OverlayRuntime::EnsureStarted()) return;
    D2dUI::OverlayRuntime::PostTask([] {
        toastState.active = false;
        toastState.hideQueued = false;
        if (toastWindow) {
            toastWindow->Hide();
        }
    });
}

} // namespace GlobalToast
