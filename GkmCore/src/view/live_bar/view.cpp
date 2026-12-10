/**
 * @file view.cpp
 * @brief Direct2D + DirectWrite renderer and hit-test controller for the Live playback HUD.
 *
 * Key Mechanisms:
 * - Dual Bar Modes: Renders Plan C (zero-occlusion compact bar with 2.2s auto-dim and inline
 *   tool subviews) and Plan A (capsule bar with collision-resolved animated flyouts).
 * - Custom Controls: Implements SeekBar dragging, Procrustes spring-morphed Play/Pause glyph,
 *   OptionChipRow, StepStepper/SupersamplingInput inline text editing, and HudTooltip.
 */

#include "view/live_bar/view.hpp"
#include "view/common/svg_path.hpp"

#include <d2d1helper.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <numbers>

namespace LiveBarUI {
using D2dUI::CreateGeometryFromSvgPath;
namespace {

constexpr char kIconViewportD[] =
    "M6.88 7.92a.5.5 0 0 1-.05.7l-1 .88H8.5a.5.5 0 0 1 0 1H5.83l1 .87a.5.5 0 1 1-.66.76l-2-1.75a.5.5 0 0 1 0-.76l2-1.75a.5.5 0 0 1 .7.05"
    "m7.29 2.58-1 .87a.5.5 0 0 0 .66.76l2-1.75a.5.5 0 0 0 0-.76l-2-1.75a.5.5 0 0 0-.66.76l1 .87H11.5a.5.5 0 0 0 0 1z"
    "M2 6c0-1.1.9-2 2-2h12a2 2 0 0 1 2 2v8a2 2 0 0 1-2 2H4a2 2 0 0 1-2-2z"
    "m2-1a1 1 0 0 0-1 1v8a1 1 0 0 0 1 1h12a1 1 0 0 0 1-1V6a1 1 0 0 0-1-1z";

constexpr char kIconPhotoD[] =
    "M10 6a4 4 0 1 0 0 8 4 4 0 0 0 0-8m-3 4a3 3 0 1 1 6 0 3 3 0 0 1-6 0"
    "m1.12-8a1.5 1.5 0 0 0-1.34.83L6.2 4H4.5A2.5 2.5 0 0 0 2 6.5v8A2.5 2.5 0 0 0 4.5 17h11a2.5 2.5 0 0 0 2.5-2.5v-8A2.5 2.5 0 0 0 15.5 4h-1.69l-.58-1.17A1.5 1.5 0 0 0 11.89 2z"
    "m-.44 1.28A.5.5 0 0 1 8.12 3h3.77q.3 0 .45.28l.72 1.44a.5.5 0 0 0 .45.28h2c.82 0 1.5.67 1.5 1.5v8c0 .83-.68 1.5-1.5 1.5h-11A1.5 1.5 0 0 1 3 14.5v-8C3 5.67 3.67 5 4.5 5h2a.5.5 0 0 0 .44-.28z";

constexpr char kIconCloseCD[] =
    "m4.09 4.22.06-.07a.5.5 0 0 1 .63-.06l.07.06L10 9.29l5.15-5.14a.5.5 0 0 1 .63-.06l.07.06c.18.17.2.44.06.63l-.06.07L10.71 10l5.14 5.15c.18.17.2.44.06.63l-.06.07a.5.5 0 0 1-.63.06l-.07-.06L10 10.71l-5.15 5.14a.5.5 0 0 1-.63.06l-.07-.06a.5.5 0 0 1-.06-.63l.06-.07L9.29 10 4.15 4.85a.5.5 0 0 1-.06-.63l.06-.07z";

constexpr char kIconChevronRightD[] =
    "M7.65 4.15c.2-.2.5-.2.7 0l5.49 5.46c.21.22.21.57 0 .78l-5.49 5.47a.5.5 0 0 1-.7-.71L12.8 10 7.65 4.85a.5.5 0 0 1 0-.7";

constexpr char kIconPinD[] =
    "M14 4v5l2 2.5V13h-3v6l-1 1.5L11 19v-6H8v-1.5L10 9V4h4z";

constexpr char kSeekBackwardD[] =
    "M228.1640625,-155.0390625C228.16404724121094,-152.9296875 227.44139099121094,-151.15234375 225.99609375,-149.70703125 224.55076599121094,-148.26171875 222.77342224121094,-147.5390625 220.6640625,-147.5390625 219.10154724121094,-147.5390625 217.79295349121094,-147.91015625 216.73828125,-148.65234375 215.68357849121094,-149.39453125 214.76560974121094,-150.390625 213.984375,-151.640625 212.65623474121094,-153.75 211.42576599121094,-155.87890625 210.29296875,-158.02734375 209.16014099121094,-160.17578125 207.89060974121094,-162.265625 206.484375,-164.296875 200.62498474121094,-172.8125 193.76951599121094,-180.25390625 185.91796875,-186.62109375 178.06640625,-192.98826599121094 169.375,-198.16404724121094 159.84375,-202.1484375 153.515625,-204.80467224121094 146.9921875,-206.77732849121094 140.2734375,-208.06640625 133.5546875,-209.35545349121094 126.75780487060547,-209.99998474121094 119.8828125,-210 111.28905487060547,-209.99998474121094 102.89061737060547,-208.96482849121094 94.6875,-206.89453125 86.484375,-204.82420349121094 78.671875,-201.85545349121094 71.25,-197.98828125 63.828121185302734,-194.12107849121094 56.933589935302734,-189.41404724121094 50.56640625,-183.8671875 44.19921875,-178.3203125 38.59375,-172.03125 33.75,-165L82.5,-165C84.53125,-165 86.2890625,-164.2578125 87.7734375,-162.7734375 89.2578125,-161.2890625 90,-159.53125 90,-157.5 90,-155.46875 89.2578125,-153.7109375 87.7734375,-152.2265625 86.2890625,-150.7421875 84.53125,-150 82.5,-150L22.5,-150C20.46875,-150 18.7109375,-150.7421875 17.2265625,-152.2265625 15.742186546325684,-153.7109375 14.999999046325684,-155.46875 15,-157.5L15,-217.5C14.999999046325684,-219.53123474121094 15.742186546325684,-221.28904724121094 17.2265625,-222.7734375 18.7109375,-224.25779724121094 20.46875,-224.99998474121094 22.5,-225 24.531248092651367,-224.99998474121094 26.289060592651367,-224.25779724121094 27.7734375,-222.7734375 29.257810592651367,-221.28904724121094 29.999998092651367,-219.53123474121094 30,-217.5L30,-184.3359375C35.703125,-190.82029724121094 41.97265625,-196.58201599121094 48.80859375,-201.62109375 55.644527435302734,-206.66014099121094 62.910152435302734,-210.91795349121094 70.60546875,-214.39453125 78.30078125,-217.87107849121094 86.2890625,-220.50779724121094 94.5703125,-222.3046875 102.85155487060547,-224.10154724121094 111.32811737060547,-224.99998474121094 120,-225 131.09375,-224.99998474121094 142.03125,-223.43748474121094 152.8125,-220.3125 163.59375,-217.18748474121094 173.73046875,-212.71482849121094 183.22265625,-206.89453125 192.71482849121094,-201.07420349121094 201.26951599121094,-194.06248474121094 208.88671875,-185.859375 216.50389099121094,-177.65625 222.69529724121094,-168.4765625 227.4609375,-158.3203125 227.92967224121094,-157.2265625 228.16404724121094,-156.1328125 228.1640625,-155.0390625z";

constexpr char kSeekForwardD[] =
    "M225.1171875,-217.5L225.1171875,-157.5C225.11717224121094,-155.46875 224.37498474121094,-153.7109375 222.890625,-152.2265625 221.40623474121094,-150.7421875 219.64842224121094,-150 217.6171875,-150L157.6171875,-150C155.5859375,-150 153.828125,-150.7421875 152.34375,-152.2265625 150.859375,-153.7109375 150.1171875,-155.46875 150.1171875,-157.5 150.1171875,-159.53125 150.859375,-161.2890625 152.34375,-162.7734375 153.828125,-164.2578125 155.5859375,-165 157.6171875,-165L206.25,-165C201.40623474121094,-172.03125 195.80076599121094,-178.3203125 189.43359375,-183.8671875 183.06640625,-189.41404724121094 176.171875,-194.12107849121094 168.75,-197.98828125 161.328125,-201.85545349121094 153.49609375,-204.82420349121094 145.25390625,-206.89453125 137.01171875,-208.96482849121094 128.6328125,-209.99998474121094 120.1171875,-210 113.24217987060547,-209.99998474121094 106.44530487060547,-209.35545349121094 99.7265625,-208.06640625 93.0078125,-206.77732849121094 86.484375,-204.80467224121094 80.15625,-202.1484375 70.625,-198.16404724121094 61.933589935302734,-192.98826599121094 54.08203125,-186.62109375 46.23046875,-180.25390625 39.375,-172.8125 33.515625,-164.296875 32.109375,-162.265625 30.839841842651367,-160.17578125 29.70703125,-158.02734375 28.574216842651367,-155.87890625 27.343748092651367,-153.75 26.015625,-151.640625 25.234373092651367,-150.390625 24.316404342651367,-149.39453125 23.26171875,-148.65234375 22.20703125,-147.91015625 20.8984375,-147.5390625 19.3359375,-147.5390625 17.3046875,-147.5390625 15.546874046325684,-148.2421875 14.0625,-149.6484375 12.578125,-151.0546875 11.8359375,-152.8125 11.8359375,-154.921875 11.8359375,-156.09375 12.109375,-157.2265625 12.65625,-158.3203125 17.578125,-168.4765625 23.828125,-177.67578125 31.40625,-185.91796875 38.984375,-194.16014099121094 47.4609375,-201.17185974121094 56.8359375,-206.953125 66.2109375,-212.73435974121094 76.26953125,-217.18748474121094 87.01171875,-220.3125 97.75389862060547,-223.43748474121094 108.74999237060547,-224.99998474121094 120,-225 128.671875,-224.99998474121094 137.16796875,-224.10154724121094 145.48828125,-222.3046875 153.80859375,-220.50779724121094 161.796875,-217.87107849121094 169.453125,-214.39453125 177.109375,-210.91795349121094 184.375,-206.66014099121094 191.25,-201.62109375 198.12498474121094,-196.58201599121094 204.41404724121094,-190.82029724121094 210.1171875,-184.3359375L210.1171875,-217.5C210.11717224121094,-219.53123474121094 210.85935974121094,-221.28904724121094 212.34375,-222.7734375 213.82810974121094,-224.25779724121094 215.58592224121094,-224.99998474121094 217.6171875,-225 219.64842224121094,-224.99998474121094 221.40623474121094,-224.25779724121094 222.890625,-222.7734375 224.37498474121094,-221.28904724121094 225.11717224121094,-219.53123474121094 225.1171875,-217.5z";

constexpr float kFlyoutMargin = 8.0f;
constexpr float kFlyoutGap = 8.0f;
constexpr float kFlyoutTriggerGap = 6.0f;

constexpr float kPlanALeft = 30.0f;
constexpr float kPlanABottom = 26.0f;
constexpr float kPlanAWidth = 920.0f;
constexpr float kPlanAHeight = 104.0f;

constexpr float kPlanCLeft = 46.0f;
constexpr float kPlanCBottom = 26.0f;
constexpr float kPlanCWidth = 888.0f;
constexpr float kPlanCHeight = 66.0f;

D2D1_COLOR_F MulAlpha(D2D1_COLOR_F c, float alphaScale) {
    c.a *= alphaScale;
    return c;
}

float EaseOutExpoish(float t) {
    // Approximates cubic-bezier(0.22, 1, 0.36, 1)
    t = std::clamp(t, 0.0f, 1.0f);
    const float u = 1.0f - t;
    return 1.0f - u * u * u * u;
}

ComPtr<IDWriteTextLayout> CreateEllipsisLayout(
    IDWriteFactory* dw,
    IDWriteTextFormat* fmt,
    const std::wstring& text,
    float maxWidth,
    float maxHeight)
{
    if (!dw || !fmt) return nullptr;
    ComPtr<IDWriteTextLayout> layout;
    if (FAILED(dw->CreateTextLayout(
            text.c_str(), static_cast<UINT32>(text.size()), fmt,
            std::max(1.0f, maxWidth), std::max(1.0f, maxHeight), &layout))) {
        return nullptr;
    }
    ComPtr<IDWriteInlineObject> ellipsis;
    if (SUCCEEDED(dw->CreateEllipsisTrimmingSign(fmt, &ellipsis))) {
        DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        layout->SetTrimming(&trim, ellipsis.Get());
    }
    return layout;
}

ComPtr<ID2D1LinearGradientBrush> CreateCssGradient(
    ID2D1RenderTarget* rt,
    D2D1_RECT_F rect,
    float cssDeg,
    const std::vector<std::pair<float, D2D1_COLOR_F>>& stops)
{
    const float rad = cssDeg * std::numbers::pi_v<float> / 180.0f;
    const float dx = std::sin(rad);
    const float dy = -std::cos(rad);
    const float w = rect.right - rect.left;
    const float h = rect.bottom - rect.top;
    const float halfLen = 0.5f * (std::abs(w * dx) + std::abs(h * dy));
    const float cx = (rect.left + rect.right) * 0.5f;
    const float cy = (rect.top + rect.bottom) * 0.5f;

    std::vector<D2D1_GRADIENT_STOP> raw;
    raw.reserve(stops.size());
    for (const auto& [pos, col] : stops) {
        raw.push_back({pos, col});
    }

    ComPtr<ID2D1GradientStopCollection> col;
    if (FAILED(rt->CreateGradientStopCollection(raw.data(), static_cast<UINT32>(raw.size()), &col))) {
        return nullptr;
    }
    ComPtr<ID2D1LinearGradientBrush> brush;
    rt->CreateLinearGradientBrush(
        D2D1::LinearGradientBrushProperties(
            D2D1::Point2F(cx - dx * halfLen, cy - dy * halfLen),
            D2D1::Point2F(cx + dx * halfLen, cy + dy * halfLen)),
        col.Get(),
        &brush);
    return brush;
}

bool ChipMatches(double itemVal, double currentVal, double tol) {
    if (!std::isfinite(currentVal)) return false;
    const double delta = std::abs(itemVal - currentVal);
    return tol > 0.0 ? delta < tol : delta == 0.0;
}

} // namespace

LiveBarView::LiveBarView(ID2D1Factory1* d2d, IDWriteFactory* dwrite)
    : d2d_(d2d), dwrite_(dwrite)
{
    EnsureResources();
    SyncInputTextsFromState();
    playMorphSpring_.SnapTo(state_.playing ? 1.0 : 0.0);
    cLastWakeTime_ = std::chrono::steady_clock::now();
    lastTickTime_ = cLastWakeTime_;
    RebuildLayout();
}

void LiveBarView::EnsureResources() {
    if (!dwrite_ || !d2d_) return;
    if (!fmtYaHei11_) {
        const wchar_t* uiFont = L"Segoe UI";
        const wchar_t* cjkFont = L"Microsoft YaHei UI";
        fmtYaHei11_ = D2dUI::MakeFont(dwrite_, cjkFont, 11.0f, DWRITE_FONT_WEIGHT_NORMAL);
        fmtYaHei11_5_ = D2dUI::MakeFont(dwrite_, cjkFont, 11.5f, DWRITE_FONT_WEIGHT_NORMAL);
        fmtYaHei11_5Center_ = D2dUI::MakeFont(dwrite_, cjkFont, 11.5f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER);
        fmtYaHei11_5SemiCenter_ = D2dUI::MakeFont(dwrite_, cjkFont, 11.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
        fmtYaHei12Center_ = D2dUI::MakeFont(dwrite_, cjkFont, 12.0f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER);
        fmtYaHei12Semi_ = D2dUI::MakeFont(dwrite_, cjkFont, 12.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        fmtYaHei13Semi_ = D2dUI::MakeFont(dwrite_, cjkFont, 13.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD);

        fmtUI8_5Semi_ = D2dUI::MakeFont(dwrite_, uiFont, 8.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
        fmtUI9_ = D2dUI::MakeFont(dwrite_, uiFont, 9.0f, DWRITE_FONT_WEIGHT_NORMAL);
        fmtUI9_5Semi_ = D2dUI::MakeFont(dwrite_, uiFont, 9.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
        fmtUI10_ = D2dUI::MakeFont(dwrite_, uiFont, 10.0f, DWRITE_FONT_WEIGHT_NORMAL);
        fmtUI10Right_ = D2dUI::MakeFont(dwrite_, uiFont, 10.0f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_TRAILING);
        fmtUI11_ = D2dUI::MakeFont(dwrite_, uiFont, 11.0f, DWRITE_FONT_WEIGHT_NORMAL);
        fmtUI11Center_ = D2dUI::MakeFont(dwrite_, uiFont, 11.0f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER);
        fmtUI11Semi_ = D2dUI::MakeFont(dwrite_, uiFont, 11.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
        fmtUI11BoldCenter_ = D2dUI::MakeFont(dwrite_, uiFont, 11.0f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
        fmtUI11_5_ = D2dUI::MakeFont(dwrite_, uiFont, 11.5f, DWRITE_FONT_WEIGHT_NORMAL);
        fmtUI11_5Center_ = D2dUI::MakeFont(dwrite_, uiFont, 11.5f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER);
        fmtUI11_5Semi_ = D2dUI::MakeFont(dwrite_, uiFont, 11.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        fmtUI12_ = D2dUI::MakeFont(dwrite_, uiFont, 12.0f, DWRITE_FONT_WEIGHT_NORMAL);
        fmtUI12Center_ = D2dUI::MakeFont(dwrite_, uiFont, 12.0f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER);
        fmtUI12Right_ = D2dUI::MakeFont(dwrite_, uiFont, 12.0f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_TRAILING);
        fmtUI12Semi_ = D2dUI::MakeFont(dwrite_, uiFont, 12.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        fmtUI13_ = D2dUI::MakeFont(dwrite_, uiFont, 13.0f, DWRITE_FONT_WEIGHT_NORMAL);
        fmtUI13Center_ = D2dUI::MakeFont(dwrite_, uiFont, 13.0f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER);
        fmtUI17Semi_ = D2dUI::MakeFont(dwrite_, uiFont, 17.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD);

        constexpr float kSeekSizes[4] = {11.5f, 10.6f, 8.8f, 7.4f};
        for (size_t i = 0; i < 4; ++i) {
            fmtSeekWide_[i] = D2dUI::MakeFont(
                dwrite_, uiFont, kSeekSizes[i],
                DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            fmtSeekCompact_[i] = D2dUI::MakeFont(
                dwrite_, uiFont, kSeekSizes[i] * (18.0f / 24.0f),
                DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }
    }

    if (!geoViewport_) {
        geoViewport_ = CreateGeometryFromSvgPath(d2d_, kIconViewportD);
        geoPhoto_ = CreateGeometryFromSvgPath(d2d_, kIconPhotoD);
        geoCloseC_ = CreateGeometryFromSvgPath(d2d_, kIconCloseCD);
        geoChevronRight_ = CreateGeometryFromSvgPath(d2d_, kIconChevronRightD);
        geoPin_ = CreateGeometryFromSvgPath(d2d_, kIconPinD);
        geoBackward_ = CreateGeometryFromSvgPath(d2d_, kSeekBackwardD, 0.1f, 0.1f, 0.0f, 24.0f);
        geoForward_ = CreateGeometryFromSvgPath(d2d_, kSeekForwardD, 0.1f, 0.1f, 0.0f, 24.0f);
        roundStroke_ = D2dUI::MakeRoundStrokeStyle(d2d_);
    }
}

ID2D1SolidColorBrush* LiveBarView::Brush(ID2D1DeviceContext* dc, D2D1_COLOR_F color) {
    return brushCache_.Get(dc, color);
}

void LiveBarView::SetState(const ViewState& next) {
    const bool prevPlaying = state_.playing;
    const LiveHudStyle prevStyle = state_.style;
    const Locale prevLocale = state_.locale;
    const bool stepChanged = std::abs(state_.seekStep - next.seekStep) > 0.0001f;
    const bool ssChanged = std::abs(state_.supersample - next.supersample) > 0.0001f;

    ViewState normalized = next;
    normalized.photoMaxRes = MapPhotoResolution(normalized.photoMaxRes);
    if (isSeeking_) {
        normalized.currentTime = seekPreviewTime_;
    }

    const bool visualChanged =
        state_.playing != normalized.playing ||
        state_.ended != normalized.ended ||
        state_.recording != normalized.recording ||
        state_.viewportMode != normalized.viewportMode ||
        std::abs(state_.nativeAspect - normalized.nativeAspect) > 0.01f ||
        state_.sweatLevel != normalized.sweatLevel ||
        state_.photoRatio != normalized.photoRatio ||
        state_.photoFitMode != normalized.photoFitMode ||
        state_.photoMaxRes != normalized.photoMaxRes ||
        state_.style != normalized.style ||
        state_.theme != normalized.theme ||
        state_.locale != normalized.locale ||
        state_.sourceWidth != normalized.sourceWidth ||
        state_.sourceHeight != normalized.sourceHeight ||
        ssChanged ||
        stepChanged ||
        std::abs(state_.playbackRate - normalized.playbackRate) > 0.001f ||
        std::abs(state_.currentTime - normalized.currentTime) > 0.005 ||
        std::abs(state_.duration - normalized.duration) > 0.005 ||
        state_.musicTitle != normalized.musicTitle ||
        state_.musicArtist != normalized.musicArtist ||
        state_.hasReceivedTitle != normalized.hasReceivedTitle;

    state_ = std::move(normalized);

    if (prevPlaying != state_.playing) {
        playMorphSpring_.AnimateTo(state_.playing ? 1.0 : 0.0);
        if (state_.style == LiveHudStyle::Compact) {
            WakePlanC();
        }
    }

    if (prevStyle != state_.style) {
        HideTooltip();
        if (state_.style == LiveHudStyle::Capsule) {
            cActiveTool_ = LiveTool::None;
            cDimmed_ = false;
            cBarOpacity_ = 1.0f;
            cBarOpacityTarget_ = 1.0f;
        } else {
            isEffectOpen_ = false;
            isStepOpen_ = false;
            sharedTool_ = LiveTool::None;
            for (auto& f : flyouts_) f.open = false;
            WakePlanC();
        }
        BlurInputs(false);
        layoutDirty_ = true;
    }

    if (prevLocale != state_.locale || stepChanged || ssChanged) {
        layoutDirty_ = true;
    }
    if (stepChanged && !stepEdit_.focused) {
        stepEdit_.text = FormatStepValue(state_.seekStep);
    }
    if (ssChanged && !ssEdit_.focused) {
        ssEdit_.text = FormatRatioValue(state_.supersample);
    }

    const bool hadLayoutDirty = layoutDirty_;
    if (layoutDirty_) {
        RebuildLayout();
        if (state_.style == LiveHudStyle::Capsule) {
            RelayoutFlyouts(-1);
        }
        NotifyLayoutChanged();
    }
    if (visualChanged || hadLayoutDirty) {
        RequestRender();
    }
}

float LiveBarView::BottomBandDip() const {
    const bool compact = state_.style == LiveHudStyle::Compact;
    const float bottom = compact ? kPlanCBottom : kPlanABottom;
    const float height = compact ? kPlanCHeight : kPlanAHeight;
    return bottom + height - kWindowBottomOffsetDip;
}

void LiveBarView::OnWindowDeactivated() {
    BlurInputs(true);
    HideTooltip();
    HideLiveTools();
}

bool LiveBarView::IsEditingText() const {
    return stepEdit_.focused || ssEdit_.focused;
}

double LiveBarView::DisplayedTime() const {
    return isSeeking_ ? seekPreviewTime_ : state_.currentTime;
}

void LiveBarView::RequestRender() const {
    if (requestRender_) requestRender_();
}

void LiveBarView::NotifyLayoutChanged() const {
    if (onLayoutChanged_) onLayoutChanged_();
}

void LiveBarView::WakePlanC() {
    const auto now = std::chrono::steady_clock::now();
    cLastWakeTime_ = now;
    if (cDimmed_ || cBarOpacityTarget_ < 0.99f) {
        cDimmed_ = false;
        cBarOpacityStart_ = cBarOpacity_;
        cBarOpacityTarget_ = 1.0f;
        cOpacityAnimStart_ = now;
    }
}

void LiveBarView::ToggleLiveTool(LiveTool tool) {
    HideTooltip();
    BlurInputs(true);

    if (state_.style == LiveHudStyle::Compact) {
        if (cActiveTool_ == tool) {
            ClosePlanCTool();
        } else {
            cActiveTool_ = tool;
            WakePlanC();
            layoutDirty_ = true;
            RebuildLayout();
            NotifyLayoutChanged();
        }
        RequestRender();
        return;
    }

    int directIdx = -1;
    if (tool == LiveTool::Effect) {
        isEffectOpen_ = !isEffectOpen_;
        if (isEffectOpen_) directIdx = 0;
    } else if (tool == LiveTool::Step) {
        isStepOpen_ = !isStepOpen_;
        if (isStepOpen_) directIdx = 1;
    } else {
        const bool prevOpen = sharedTool_ != LiveTool::None;
        const LiveTool next = (sharedTool_ == tool) ? LiveTool::None : tool;
        sharedTool_ = next;
        if (next != LiveTool::None && !prevOpen) directIdx = 2;
    }

    RelayoutFlyouts(directIdx);
    NotifyLayoutChanged();
    RequestRender();
}

void LiveBarView::ClosePlanCTool() {
    cActiveTool_ = LiveTool::None;
    BlurInputs(true);
    WakePlanC();
    layoutDirty_ = true;
    RebuildLayout();
    NotifyLayoutChanged();
    RequestRender();
}

void LiveBarView::HideLiveTools() {
    bool changed = false;
    if (!isEffectPinned_ && isEffectOpen_) {
        isEffectOpen_ = false;
        changed = true;
    }
    if (!isStepPinned_ && isStepOpen_) {
        isStepOpen_ = false;
        changed = true;
    }
    if (sharedTool_ != LiveTool::None) {
        sharedTool_ = LiveTool::None;
        changed = true;
    }
    if (changed) {
        RelayoutFlyouts(-1);
        NotifyLayoutChanged();
        RequestRender();
    }
}

// ==================== Layout Engine ====================

void LiveBarView::RebuildLayout() {
    layoutDirty_ = false;
    hitZones_.clear();
    chips_.clear();
    chipTroughRects_.clear();

    if (state_.style == LiveHudStyle::Capsule) {
        ComputePlanALayout(hitZones_, chips_);
    } else {
        ComputePlanCLayout(hitZones_, chips_);
    }
}

void LiveBarView::ComputePlanALayout(std::vector<HitZone>& zones, std::vector<ChipLayout>& chips) {
    const auto& str = GetStrings(state_.locale);
    constexpr float barTop = kCanvasRootHeight - kPlanABottom - kPlanAHeight;
    planABarRect_ = D2D1::RectF(kPlanALeft, barTop, kPlanALeft + kPlanAWidth, barTop + kPlanAHeight);

    // Row 1: Seek Row (height 30, margin 8 12 0 18 -> content height 22, top border 1)
    const float row1Left = planABarRect_.left + 18.0f;
    const float row1Right = planABarRect_.right - 12.0f;
    const float row1CenterY = planABarRect_.top + 1.0f + 8.0f + 11.0f;

    const float closeX = row1Right - 24.0f;
    const D2D1_RECT_F closeRect = D2D1::RectF(closeX, row1CenterY - 12.0f, closeX + 24.0f, row1CenterY + 12.0f);

    const float rightTimeX = closeX - 10.0f - 48.0f;
    const float seekLeft = row1Left + 48.0f + 16.0f;
    const float seekRight = rightTimeX - 16.0f;
    mainSeekBar_.rect = D2D1::RectF(seekLeft, row1CenterY - 11.0f, seekRight, row1CenterY + 11.0f);
    mainSeekBar_.thumbDiameter = 12.0f;

    // Row 2: Control Row (top + 31 .. top + 103, margin 0 18)
    const float row2Left = planABarRect_.left + 18.0f;
    const float row2Right = planABarRect_.right - 18.0f;
    const float row2CenterY = planABarRect_.top + 31.0f + 36.0f;

    // Center cluster: FX (36+10), Rew (36+8), Play (50+8), Fwd (36+8), STEP (36+10)
    constexpr float centerWidth = (6.0f + 36.0f + 4.0f) + (4.0f + 36.0f + 4.0f) + (4.0f + 50.0f + 4.0f) + (4.0f + 36.0f + 4.0f) + (4.0f + 36.0f + 6.0f);
    const float centerLeft = (planABarRect_.left + planABarRect_.right - centerWidth) * 0.5f;

    const float fxX = centerLeft + 6.0f;
    const D2D1_RECT_F fxRect = D2D1::RectF(fxX, row2CenterY - 18.0f, fxX + 36.0f, row2CenterY + 18.0f);
    const float rewX = fxX + 36.0f + 4.0f + 4.0f;
    const D2D1_RECT_F rewRect = D2D1::RectF(rewX, row2CenterY - 18.0f, rewX + 36.0f, row2CenterY + 18.0f);
    const float playX = rewX + 36.0f + 4.0f + 4.0f;
    const D2D1_RECT_F playRect = D2D1::RectF(playX, row2CenterY - 25.0f, playX + 50.0f, row2CenterY + 25.0f);
    const float fwdX = playX + 50.0f + 4.0f + 4.0f;
    const D2D1_RECT_F fwdRect = D2D1::RectF(fwdX, row2CenterY - 18.0f, fwdX + 36.0f, row2CenterY + 18.0f);
    const float stepX = fwdX + 36.0f + 4.0f + 4.0f;
    const D2D1_RECT_F stepRect = D2D1::RectF(stepX, row2CenterY - 18.0f, stepX + 36.0f, row2CenterY + 18.0f);

    // Right cluster: SS (46+8), Viewport (36+8), Photo (36+8)
    const float photoX = row2Right - 4.0f - 36.0f;
    const D2D1_RECT_F photoRect = D2D1::RectF(photoX, row2CenterY - 18.0f, photoX + 36.0f, row2CenterY + 18.0f);
    const float vpX = photoX - 8.0f - 36.0f;
    const D2D1_RECT_F vpRect = D2D1::RectF(vpX, row2CenterY - 18.0f, vpX + 36.0f, row2CenterY + 18.0f);
    const float ssX = vpX - 8.0f - 46.0f;
    const D2D1_RECT_F ssRect = D2D1::RectF(ssX, row2CenterY - 18.0f, ssX + 46.0f, row2CenterY + 18.0f);

    // Left cluster: NowPlayingInfo
    const float colWidth = std::max(0.0f, centerLeft - row2Left);
    planANowPlayingRect_ = D2D1::RectF(row2Left + 4.0f, row2CenterY - 24.0f, row2Left + colWidth - 12.0f, row2CenterY + 24.0f);

    // Corner scheme grip
    const D2D1_RECT_F gripRect = D2D1::RectF(
        planABarRect_.right - 4.0f - 18.0f,
        planABarRect_.bottom - 4.0f - 18.0f,
        planABarRect_.right - 4.0f,
        planABarRect_.bottom - 4.0f);

    // Open flyouts (topmost hit priority)
    constexpr std::array<int, 3> order = {2, 1, 0}; // shared, step, fx
    for (int idx : order) {
        if (!flyouts_[idx].open) continue;
        PopulateFlyoutZones(idx, zones, chips);
    }

    // Add Plan A controls (child hit zones before parent PlanABar)
    zones.push_back({ControlId::SchemeGrip, gripRect, -1, str.switchStyleTooltip, false, false});
    zones.push_back({ControlId::PlanASeekBar, mainSeekBar_.rect, -1, L"", false, true});
    zones.push_back({ControlId::PlanACloseBtn, closeRect, -1, str.closeTooltip, false, false});

    zones.push_back({ControlId::PlanAFXBtn, fxRect, -1, str.toolEffectTooltip, true, isEffectOpen_});
    zones.push_back({ControlId::PlanARewindBtn, rewRect, -1,
        str.rewindPrefix + FormatStepValue(state_.seekStep) + str.timeSuffix, false, false});
    zones.push_back({ControlId::PlanAPlayBtn, playRect, -1,
        state_.playing ? str.pauseTooltip : str.playTooltip, false, false});
    zones.push_back({ControlId::PlanAForwardBtn, fwdRect, -1,
        str.forwardPrefix + FormatStepValue(state_.seekStep) + str.timeSuffix, false, false});
    zones.push_back({ControlId::PlanAStepBtn, stepRect, -1, str.toolStep, true, isStepOpen_});

    zones.push_back({ControlId::PlanASSBtn, ssRect, -1, str.supersampleTooltip, true, sharedTool_ == LiveTool::Supersampling});
    zones.push_back({ControlId::PlanAViewportBtn, vpRect, -1, str.toolViewportLongTooltip, true, sharedTool_ == LiveTool::Viewport});
    zones.push_back({ControlId::PlanAPhotoBtn, photoRect, -1, str.toolPhoto, true, sharedTool_ == LiveTool::Photo});
    zones.push_back({ControlId::PlanABar, planABarRect_, -1, L"", false, true});
}

void LiveBarView::ComputeFlyoutMetrics(
    int flyoutIdx,
    float& outWidth,
    float& outHeight,
    float& outAnchorCenterX) const
{
    constexpr float maxAllowedW = kCanvasInnerWidth - kFlyoutMargin * 2.0f;

    auto findZoneCenterX = [&](ControlId id, float fallback) -> float {
        constexpr float barLeft = kPlanALeft;
        constexpr float barRight = kPlanALeft + kPlanAWidth;
        const float row2Right = barRight - 18.0f;
        constexpr float centerWidth = 238.0f;
        const float centerLeft = (barLeft + barRight - centerWidth) * 0.5f;
        if (id == ControlId::PlanAFXBtn) return centerLeft + 6.0f + 18.0f;
        if (id == ControlId::PlanAStepBtn) return centerLeft + centerWidth - 6.0f - 18.0f;
        const float photoX = row2Right - 4.0f - 36.0f;
        const float vpX = photoX - 8.0f - 36.0f;
        const float ssX = vpX - 8.0f - 46.0f;
        if (id == ControlId::PlanAPhotoBtn) return photoX + 18.0f;
        if (id == ControlId::PlanAViewportBtn) return vpX + 18.0f;
        if (id == ControlId::PlanASSBtn) return ssX + 23.0f;
        return fallback;
    };

    auto measureRowWidth = [&](const std::vector<OptionItem>& items) -> float {
        float maxCellW = 0.0f;
        for (const auto& item : items) {
            const float tw = D2dUI::MeasureWidth(dwrite_, fmtYaHei11_5_.Get(), item.Label(state_.locale));
            maxCellW = std::max(maxCellW, tw + 16.0f);
        }
        return maxCellW * static_cast<float>(items.size()) + 8.0f;
    };

    if (flyoutIdx == 0) { // FX
        outAnchorCenterX = findZoneCenterX(ControlId::PlanAFXBtn, 390.0f);
        outWidth = std::clamp(std::max(260.0f, measureRowWidth(EffectOptions()) + 20.0f), 260.0f, std::min(360.0f, maxAllowedW));
        outHeight = 6.0f + 26.0f + 6.0f + 30.0f + 2.0f + 6.0f; // 76px
    } else if (flyoutIdx == 1) { // Step
        outAnchorCenterX = findZoneCenterX(ControlId::PlanAStepBtn, 590.0f);
        outWidth = std::clamp(std::max(250.0f, measureRowWidth(StepPresetOptions()) + 20.0f), 250.0f, std::min(360.0f, maxAllowedW));
        outHeight = 6.0f + 26.0f + 6.0f + 30.0f + 6.0f + 30.0f + 2.0f + 6.0f; // 112px
    } else { // Shared
        if (sharedTool_ == LiveTool::Viewport) {
            outAnchorCenterX = findZoneCenterX(ControlId::PlanAViewportBtn, 860.0f);
            outWidth = std::clamp(std::max(260.0f, measureRowWidth(ViewportOptions()) + 20.0f), 260.0f, std::min(360.0f, maxAllowedW));
            outHeight = 6.0f + 24.0f + 6.0f + 30.0f + 2.0f + 6.0f; // 74px
        } else if (sharedTool_ == LiveTool::Supersampling) {
            outAnchorCenterX = findZoneCenterX(ControlId::PlanASSBtn, 810.0f);
            outWidth = std::clamp(278.0f, 260.0f, std::min(360.0f, maxAllowedW));
            outHeight = 6.0f + 24.0f + 6.0f + 32.0f + 30.0f + 2.0f + 6.0f; // 106px
        } else if (sharedTool_ == LiveTool::Photo) {
            outAnchorCenterX = findZoneCenterX(ControlId::PlanAPhotoBtn, 910.0f);
            const float needed = 12.0f + 8.0f + 42.0f + std::max({
                measureRowWidth(PhotoAspectOptions()),
                measureRowWidth(PhotoCropFlyoutOptions()),
                measureRowWidth(PhotoResolutionOptions())
            });
            outWidth = std::clamp(std::max(310.0f, needed), 310.0f, std::min(360.0f, maxAllowedW));
            outHeight = 6.0f + 24.0f + 6.0f + 30.0f + 6.0f + 30.0f + 6.0f + 30.0f + 2.0f + 6.0f; // 146px
        } else {
            outWidth = 0.0f;
            outHeight = 0.0f;
        }
    }
}

void LiveBarView::PopulateFlyoutZones(
    int flyoutIdx,
    std::vector<HitZone>& zones,
    std::vector<ChipLayout>& chips)
{
    float fw = 0.0f, fh = 0.0f, anchorCenterX = 0.0f;
    ComputeFlyoutMetrics(flyoutIdx, fw, fh, anchorCenterX);
    if (fw <= 0.0f || fh <= 0.0f) return;

    const auto& str = GetStrings(state_.locale);
    const FlyoutAnimState& fl = flyouts_[flyoutIdx];
    const float left = fl.left;
    const float bottomY = kCanvasRootHeight - fl.bottom;
    const float top = bottomY - fh;
    const D2D1_RECT_F shell = D2D1::RectF(left, top, left + fw, bottomY);
    const D2D1_RECT_F inner = D2D1::RectF(shell.left + 6.0f, shell.top + 6.0f, shell.right - 6.0f, shell.bottom - 6.0f);

    auto addGridChips = [&](D2D1_RECT_F troughRect, ChipGroup group, const std::vector<OptionItem>& items, double tol) {
        chipTroughRects_.push_back(troughRect);
        const float contentL = troughRect.left + 4.0f;
        const float contentR = troughRect.right - 4.0f;
        const float cellW = (contentR - contentL) / static_cast<float>(items.size());
        const float cellTop = troughRect.top + 4.0f;
        const float cellBottom = cellTop + 22.0f;
        for (size_t i = 0; i < items.size(); ++i) {
            const D2D1_RECT_F cRect = D2D1::RectF(
                contentL + static_cast<float>(i) * cellW + 1.0f,
                cellTop,
                contentL + static_cast<float>(i + 1) * cellW - 1.0f,
                cellBottom);
            const int idx = static_cast<int>(chips.size());
            chips.push_back({cRect, group, items[i].value, tol, items[i].Label(state_.locale)});
            zones.push_back({ControlId::OptionChip, cRect, idx, L"", false, true});
        }
    };

    if (flyoutIdx == 0) { // FX
        const float pinX = inner.right - 8.0f - 24.0f;
        const float pinY = inner.top + 2.0f;
        const D2D1_RECT_F pinRect = D2D1::RectF(pinX, pinY, pinX + 24.0f, pinY + 24.0f);
        zones.push_back({ControlId::FXPinBtn, pinRect, -1,
            isEffectPinned_ ? str.pinEffectOff : str.pinPanel, false, false});

        const D2D1_RECT_F trough = D2D1::RectF(inner.left + 4.0f, inner.top + 32.0f, inner.right - 4.0f, inner.top + 62.0f);
        addGridChips(trough, ChipGroup::Effect, EffectOptions(), 0.0);
        zones.push_back({ControlId::FXFlyout, shell, -1, L"", false, true});
    } else if (flyoutIdx == 1) { // Step
        const float pinX = inner.right - 8.0f - 24.0f;
        const float pinY = inner.top + 2.0f;
        const D2D1_RECT_F pinRect = D2D1::RectF(pinX, pinY, pinX + 24.0f, pinY + 24.0f);
        zones.push_back({ControlId::StepPinBtn, pinRect, -1,
            isStepPinned_ ? str.pinStepOff : str.pinPanel, false, false});

        const D2D1_RECT_F trough = D2D1::RectF(inner.left + 4.0f, inner.top + 32.0f, inner.right - 4.0f, inner.top + 62.0f);
        addGridChips(trough, ChipGroup::StepPreset, StepPresetOptions(), 0.001);

        const D2D1_RECT_F stepperTrough = D2D1::RectF(inner.left + 46.0f, inner.top + 68.0f, inner.right - 4.0f, inner.top + 98.0f);
        planAFlyoutStepStepperRect_ = stepperTrough;
        const D2D1_RECT_F minusRect = D2D1::RectF(stepperTrough.left + 4.0f, stepperTrough.top + 4.0f, stepperTrough.left + 32.0f, stepperTrough.top + 26.0f);
        const D2D1_RECT_F plusRect = D2D1::RectF(stepperTrough.right - 32.0f, stepperTrough.top + 4.0f, stepperTrough.right - 4.0f, stepperTrough.top + 26.0f);
        const D2D1_RECT_F inputRect = D2D1::RectF(minusRect.right + 4.0f, stepperTrough.top + 4.0f, plusRect.left - 4.0f, stepperTrough.top + 26.0f);
        zones.push_back({ControlId::StepMinusBtn, minusRect, -1, str.stepMinus, false, false});
        zones.push_back({ControlId::StepPlusBtn, plusRect, -1, str.stepPlus, false, false});
        zones.push_back({ControlId::StepInputBox, inputRect, -1, L"", false, true});
        zones.push_back({ControlId::StepFlyout, shell, -1, L"", false, true});
    } else { // Shared
        if (sharedTool_ == LiveTool::Viewport) {
            const D2D1_RECT_F trough = D2D1::RectF(inner.left + 4.0f, inner.top + 30.0f, inner.right - 4.0f, inner.top + 60.0f);
            addGridChips(trough, ChipGroup::Viewport, ViewportOptions(), 0.0);
        } else if (sharedTool_ == LiveTool::Supersampling) {
            const D2D1_RECT_F inputBox = D2D1::RectF(inner.right - 8.0f - 58.0f, inner.top + 2.0f, inner.right - 8.0f, inner.top + 24.0f);
            planAFlyoutSSInputRect_ = inputBox;
            zones.push_back({ControlId::SSInputBox, inputBox, -1, L"", false, true});

            constexpr float sliderW = 250.0f;
            const float sliderL = (inner.left + inner.right - sliderW) * 0.5f;
            ssSeekBar_.rect = D2D1::RectF(sliderL, inner.top + 30.0f, sliderL + sliderW, inner.top + 54.0f);
            ssSeekBar_.thumbDiameter = 12.0f;
            zones.push_back({ControlId::SSSlider, ssSeekBar_.rect, -1, L"", false, true});

            const D2D1_RECT_F trough = D2D1::RectF(inner.left + 4.0f, inner.top + 62.0f, inner.right - 4.0f, inner.top + 92.0f);
            addGridChips(trough, ChipGroup::Supersampling, SupersamplingOptions(), 0.05);
        } else if (sharedTool_ == LiveTool::Photo) {
            const float colL = inner.left + 46.0f;
            const float colR = inner.right - 4.0f;
            addGridChips(D2D1::RectF(colL, inner.top + 30.0f, colR, inner.top + 60.0f), ChipGroup::PhotoAspect, PhotoAspectOptions(), 0.0);
            addGridChips(D2D1::RectF(colL, inner.top + 66.0f, colR, inner.top + 96.0f), ChipGroup::PhotoCrop, PhotoCropFlyoutOptions(), 0.0);
            addGridChips(D2D1::RectF(colL, inner.top + 102.0f, colR, inner.top + 132.0f), ChipGroup::PhotoResolution, PhotoResolutionOptions(), 0.0);
        }
        zones.push_back({ControlId::SharedFlyout, shell, -1, L"", false, true});
    }
}

void LiveBarView::RelayoutFlyouts(int directKeyIndex) {
    if (state_.style != LiveHudStyle::Capsule) return;

    const auto now = std::chrono::steady_clock::now();
    if (directKeyIndex >= 0 && directKeyIndex < 3) {
        flyouts_[directKeyIndex].animatePos = false;
        flyouts_[directKeyIndex].opacity = 0.0f;
        flyouts_[directKeyIndex].startOpacity = 0.0f;
        flyouts_[directKeyIndex].targetOpacity = 1.0f;
        flyouts_[directKeyIndex].opacityStart = now;
    }

    flyouts_[0].open = isEffectOpen_;
    flyouts_[1].open = isStepOpen_;
    flyouts_[2].open = sharedTool_ != LiveTool::None;

    constexpr float maxWidth = std::max(kFlyoutMargin, kCanvasInnerWidth - kFlyoutMargin * 2.0f);
    constexpr float barTopFromBottom = kPlanABottom + kPlanAHeight;
    const float sharedBottom = barTopFromBottom + kFlyoutTriggerGap;

    struct Slot {
        int key;
        float width;
        float left;
        float bottom;
    };
    std::vector<Slot> slots;

    for (int i = 0; i < 3; ++i) {
        if (!flyouts_[i].open) {
            flyouts_[i].opacity = 0.0f;
            flyouts_[i].targetOpacity = 0.0f;
            flyouts_[i].animatePos = false;
            continue;
        }
        float fw = 0.0f, fh = 0.0f, anchorCenterX = 0.0f;
        ComputeFlyoutMetrics(i, fw, fh, anchorCenterX);
        fw = std::min(fw, maxWidth);
        if (fw <= 0.0f || fh <= 0.0f) continue;

        const float localAnchor = anchorCenterX - kCanvasInnerLeft;
        const float targetX = localAnchor - fw * 0.5f;
        const float maxX = std::max(kFlyoutMargin, kCanvasInnerWidth - fw - kFlyoutMargin);
        const float left = std::clamp(targetX, kFlyoutMargin, maxX);
        slots.push_back({i, fw, left, sharedBottom});
    }

    if (slots.size() > 1) {
        std::ranges::sort(slots, {}, &Slot::left);
        for (size_t i = 1; i < slots.size(); ++i) {
            auto& prev = slots[i - 1];
            auto& cur = slots[i];
            const float minAllowed = prev.left + prev.width + kFlyoutGap;
            if (cur.left < minAllowed) {
                const float overlap = minAllowed - cur.left;
                cur.left += overlap * 0.5f;
                prev.left -= overlap * 0.5f;
            }
        }
        const float shiftRight = kFlyoutMargin - slots[0].left;
        if (shiftRight > 0.0f) {
            for (auto& s : slots) s.left += shiftRight;
        }
        constexpr float rightLimit = kCanvasInnerWidth - kFlyoutMargin;
        const float rightOverflow = slots.back().left + slots.back().width - rightLimit;
        if (rightOverflow > 0.0f) {
            for (auto& s : slots) s.left -= rightOverflow;
        }
        for (size_t i = 1; i < slots.size(); ++i) {
            const float minAllowed = slots[i - 1].left + slots[i - 1].width + kFlyoutGap;
            slots[i].left = std::max(slots[i].left, minAllowed);
        }
        if (slots.back().left + slots.back().width > rightLimit) {
            slots.back().left = rightLimit - slots.back().width;
            for (int i = static_cast<int>(slots.size()) - 2; i >= 0; --i) {
                const float maxAllowedLeft = slots[i + 1].left - kFlyoutGap - slots[i].width;
                slots[i].left = std::min(slots[i].left, maxAllowedLeft);
            }
            slots[0].left = std::max(slots[0].left, kFlyoutMargin);
        }
    }

    for (const auto& s : slots) {
        auto& st = flyouts_[s.key];
        const float rootLeft = kCanvasInnerLeft + s.left;
        if (s.key != directKeyIndex && st.animatePos && std::abs(st.targetLeft - rootLeft) > 0.5f) {
            st.startLeft = st.left;
            st.targetLeft = rootLeft;
            st.posStart = now;
        } else {
            st.left = rootLeft;
            st.startLeft = rootLeft;
            st.targetLeft = rootLeft;
        }
        st.bottom = s.bottom;
        st.targetOpacity = 1.0f;
        if (s.key == directKeyIndex) {
            st.startOpacity = 0.0f;
            st.opacity = 0.0f;
            st.opacityStart = now;
        } else if (st.opacity < 1.0f) {
            st.startOpacity = st.opacity;
            st.opacityStart = now;
        }
        st.animatePos = true;
    }

    RebuildLayout();
}

void LiveBarView::ComputePlanCLayout(std::vector<HitZone>& zones, std::vector<ChipLayout>& chips) {
    const auto& str = GetStrings(state_.locale);
    constexpr float barTop = kCanvasRootHeight - kPlanCBottom - kPlanCHeight;
    planCBarRect_ = D2D1::RectF(kPlanCLeft, barTop, kPlanCLeft + kPlanCWidth, barTop + kPlanCHeight);

    // Top SeekBar (margin: 5 18 0 18, height: 12, thumb: 10)
    mainSeekBar_.rect = D2D1::RectF(
        planCBarRect_.left + 18.0f,
        planCBarRect_.top + 5.0f,
        planCBarRect_.right - 18.0f,
        planCBarRect_.top + 17.0f);
    mainSeekBar_.thumbDiameter = 10.0f;

    const float cL = planCBarRect_.left + 12.0f;
    const float cR = planCBarRect_.right - 12.0f;
    const float cTop = planCBarRect_.top + 21.0f;
    const float cBottom = cTop + 36.0f;
    const float cCenterY = (cTop + cBottom) * 0.5f;

    const D2D1_RECT_F gripRect = D2D1::RectF(
        planCBarRect_.right - 4.0f - 18.0f,
        planCBarRect_.bottom - 4.0f - 18.0f,
        planCBarRect_.right - 4.0f,
        planCBarRect_.bottom - 4.0f);
    zones.push_back({ControlId::SchemeGrip, gripRect, -1, str.switchStyleTooltip, false, false});
    zones.push_back({ControlId::PlanCSeekBar, mainSeekBar_.rect, -1, L"", false, true});

    if (cActiveTool_ == LiveTool::None) {
        float curX = cL;
        // Compact Play (32x32, margin-right 4)
        const D2D1_RECT_F playRect = D2D1::RectF(curX, cCenterY - 16.0f, curX + 32.0f, cCenterY + 16.0f);
        curX += 32.0f + 4.0f;
        const D2D1_RECT_F rewRect = D2D1::RectF(curX, cCenterY - 13.0f, curX + 26.0f, cCenterY + 13.0f);
        curX += 26.0f + 2.0f;
        const D2D1_RECT_F fwdRect = D2D1::RectF(curX, cCenterY - 13.0f, curX + 26.0f, cCenterY + 13.0f);
        curX += 26.0f + 2.0f;

        // Step pill (margin 0 2 0 4, padding 0 7)
        const std::wstring stepLabel = FormatStepValue(state_.seekStep) + L"s";
        const float stepW = 14.0f + D2dUI::MeasureWidth(dwrite_, fmtUI11Semi_.Get(), stepLabel) + 8.0f;
        curX += 4.0f;
        const D2D1_RECT_F stepRect = D2D1::RectF(curX, cCenterY - 14.0f, curX + stepW, cCenterY + 14.0f);
        curX += stepW + 2.0f;

        // Timecode (margin 0 8 0 6)
        const std::wstring tcText = FormatTimecode(DisplayedTime(), false, true) + L" / " + FormatTimecode(state_.duration, false, true);
        const float tcW = D2dUI::MeasureWidth(dwrite_, fmtUI11_5Semi_.Get(), tcText);
        curX += 6.0f + tcW + 8.0f;
        // Divider-16 (margin 0 8 0 2)
        const float leftEnd = curX + 2.0f + 1.0f + 8.0f;

        // Right cluster (right-to-left)
        float rx = cR;
        const D2D1_RECT_F closeRect = D2D1::RectF(rx - 28.0f, cCenterY - 14.0f, rx, cCenterY + 14.0f);
        rx -= 28.0f + 2.0f;
        rx -= 6.0f + 1.0f + 6.0f; // divider-16
        rx -= 2.0f;
        const D2D1_RECT_F photoRect = D2D1::RectF(rx - 32.0f, cCenterY - 14.0f, rx, cCenterY + 14.0f);
        rx -= 32.0f + 4.0f;
        const D2D1_RECT_F vpRect = D2D1::RectF(rx - 32.0f, cCenterY - 14.0f, rx, cCenterY + 14.0f);
        rx -= 32.0f + 4.0f;
        const float ssTextW = D2dUI::MeasureWidth(dwrite_, fmtUI11Semi_.Get(), FormatMultiplier(state_.supersample));
        const float ssBtnW = std::max(32.0f, ssTextW + 14.0f);
        const D2D1_RECT_F ssRect = D2D1::RectF(rx - ssBtnW, cCenterY - 14.0f, rx, cCenterY + 14.0f);
        rx -= ssBtnW + 4.0f;
        const D2D1_RECT_F fxRect = D2D1::RectF(rx - 32.0f, cCenterY - 14.0f, rx, cCenterY + 14.0f);
        const float rightStart = fxRect.left - 2.0f;

        planCNowPlayingRect_ = D2D1::RectF(leftEnd, cCenterY - 12.0f, std::max(leftEnd, rightStart - 12.0f), cCenterY + 12.0f);

        zones.push_back({ControlId::PlanCPlayBtn, playRect, -1, state_.playing ? str.pauseTooltip : str.playTooltip, false, false});
        zones.push_back({ControlId::PlanCRewindBtn, rewRect, -1, str.rewindPrefix + FormatStepValue(state_.seekStep) + str.timeSuffix, false, false});
        zones.push_back({ControlId::PlanCForwardBtn, fwdRect, -1, str.forwardPrefix + FormatStepValue(state_.seekStep) + str.timeSuffix, false, false});
        zones.push_back({ControlId::PlanCStepBtn, stepRect, -1, str.toolStep, false, false});

        zones.push_back({ControlId::PlanCFXBtn, fxRect, -1, str.toolEffectTooltip, false, false});
        zones.push_back({ControlId::PlanCSSBtn, ssRect, -1, str.supersampleTooltip, false, false});
        zones.push_back({ControlId::PlanCViewportBtn, vpRect, -1, str.toolViewportLongTooltip, false, false});
        zones.push_back({ControlId::PlanCPhotoBtn, photoRect, -1, str.toolPhoto, false, false});
        zones.push_back({ControlId::PlanCCloseBtn, closeRect, -1, str.closeTooltip, false, false});
    } else {
        // Inline Tool Subview
        std::wstring title;
        switch (cActiveTool_) {
        case LiveTool::Viewport: title = str.toolViewport; break;
        case LiveTool::Effect: title = str.toolEffect; break;
        case LiveTool::Supersampling: title = str.toolSupersampling; break;
        case LiveTool::Step: title = str.toolStep; break;
        case LiveTool::Photo: title = str.toolPhoto; break;
        default: break;
        }
        float curX = cL + 2.0f + D2dUI::MeasureWidth(dwrite_, fmtYaHei12Semi_.Get(), title) + 10.0f;

        auto addInlineChips = [&](float startX, ChipGroup group, const std::vector<OptionItem>& items, double tol) -> float {
            float totalInner = 0.0f;
            std::vector<float> widths;
            widths.reserve(items.size());
            for (const auto& it : items) {
                const float w = D2dUI::MeasureWidth(dwrite_, fmtYaHei11_5_.Get(), it.Label(state_.locale)) + 14.0f;
                widths.push_back(w);
                totalInner += w + 2.0f;
            }
            const D2D1_RECT_F trough = D2D1::RectF(startX, cCenterY - 15.0f, startX + totalInner + 8.0f, cCenterY + 15.0f);
            chipTroughRects_.push_back(trough);
            float cx = trough.left + 4.0f;
            for (size_t i = 0; i < items.size(); ++i) {
                const D2D1_RECT_F cr = D2D1::RectF(cx + 1.0f, cCenterY - 11.0f, cx + 1.0f + widths[i], cCenterY + 11.0f);
                const int idx = static_cast<int>(chips.size());
                chips.push_back({cr, group, items[i].value, tol, items[i].Label(state_.locale)});
                zones.push_back({ControlId::OptionChip, cr, idx, L"", false, true});
                cx += widths[i] + 2.0f;
            }
            return trough.right;
        };

        if (cActiveTool_ == LiveTool::Step) {
            curX += 1.0f + 10.0f; // tool-divider-12
            curX = addInlineChips(curX, ChipGroup::StepPreset, StepPresetOptions(), 0.001);
            curX += 8.0f + 1.0f + 8.0f; // tool-divider-12
            const float unitW = D2dUI::MeasureWidth(dwrite_, fmtYaHei11_.Get(), str.secondsUnit);
            const float stepperW = 8.0f + 22.0f + 36.0f + unitW + 4.0f + 22.0f;
            const D2D1_RECT_F stepperTrough = D2D1::RectF(curX, cCenterY - 15.0f, curX + stepperW, cCenterY + 15.0f);
            planCStepStepperRect_ = stepperTrough;
            const D2D1_RECT_F minusR = D2D1::RectF(stepperTrough.left + 4.0f, cCenterY - 11.0f, stepperTrough.left + 26.0f, cCenterY + 11.0f);
            const D2D1_RECT_F inputR = D2D1::RectF(minusR.right, cCenterY - 11.0f, minusR.right + 36.0f, cCenterY + 11.0f);
            const D2D1_RECT_F plusR = D2D1::RectF(stepperTrough.right - 26.0f, cCenterY - 11.0f, stepperTrough.right - 4.0f, cCenterY + 11.0f);
            zones.push_back({ControlId::StepMinusBtn, minusR, -1, str.stepMinus, false, false});
            zones.push_back({ControlId::StepPlusBtn, plusR, -1, str.stepPlus, false, false});
            zones.push_back({ControlId::StepInputBox, inputR, -1, L"", false, true});
        }

        const D2D1_RECT_F collapseRect = D2D1::RectF(cR - 28.0f, cCenterY - 14.0f, cR, cCenterY + 14.0f);
        zones.push_back({ControlId::PlanCCollapseBtn, collapseRect, -1, str.collapseTooltip, false, false});
        const float rightGroupEnd = collapseRect.left - 4.0f - 12.0f;

        auto measureInlineChipsW = [&](const std::vector<OptionItem>& items) -> float {
            float total = 8.0f;
            for (const auto& it : items) {
                total += D2dUI::MeasureWidth(dwrite_, fmtYaHei11_5_.Get(), it.Label(state_.locale)) + 16.0f;
            }
            return total;
        };

        if (cActiveTool_ == LiveTool::Viewport) {
            const float w = measureInlineChipsW(ViewportOptions());
            addInlineChips(rightGroupEnd - w, ChipGroup::Viewport, ViewportOptions(), 0.0);
        } else if (cActiveTool_ == LiveTool::Effect) {
            const std::wstring desc = [&] {
                switch (state_.sweatLevel) {
                case LiveSweatRemove::SuppressFace: return str.effectFace;
                case LiveSweatRemove::Full: return str.effectParticles;
                case LiveSweatRemove::Off: return str.effectOriginal;
                }
                return str.effectOriginal;
            }();
            const float descW = D2dUI::MeasureWidth(dwrite_, fmtYaHei11_.Get(), desc);
            const float chipsW = measureInlineChipsW(EffectOptions());
            addInlineChips(rightGroupEnd - descW - 10.0f - chipsW, ChipGroup::Effect, EffectOptions(), 0.0);
        } else if (cActiveTool_ == LiveTool::Supersampling) {
            const std::wstring resText = str.supersampleOutputPrefix + FormatOutputResolution(state_.supersample);
            const float resW = D2dUI::MeasureWidth(dwrite_, fmtUI11_.Get(), resText);
            constexpr float inputTroughW = 10.0f + 34.0f + 2.0f + 12.0f; // padding + input + unit
            const float chipsW = measureInlineChipsW(SupersamplingOptions());
            const float startX = rightGroupEnd - resW - 10.0f - inputTroughW - 6.0f - chipsW;
            const float chipsEnd = addInlineChips(startX, ChipGroup::Supersampling, SupersamplingOptions(), 0.05);
            const D2D1_RECT_F inputTrough = D2D1::RectF(chipsEnd + 6.0f, cCenterY - 13.0f, chipsEnd + 6.0f + inputTroughW, cCenterY + 13.0f);
            planCSSInputRect_ = inputTrough;
            const D2D1_RECT_F ssBox = D2D1::RectF(inputTrough.left + 4.0f, inputTrough.top + 2.0f, inputTrough.left + 38.0f, inputTrough.bottom - 2.0f);
            zones.push_back({ControlId::SSInputBox, ssBox, -1, L"", false, true});
        } else if (cActiveTool_ == LiveTool::Photo) {
            const float l1W = D2dUI::MeasureWidth(dwrite_, fmtYaHei11_.Get(), str.photoAspect) + 4.0f;
            const float c1W = measureInlineChipsW(PhotoAspectOptions());
            const float l2W = D2dUI::MeasureWidth(dwrite_, fmtYaHei11_.Get(), str.photoCrop) + 4.0f;
            const float c2W = measureInlineChipsW(PhotoCropInlineOptions());
            const float l3W = D2dUI::MeasureWidth(dwrite_, fmtYaHei11_.Get(), str.photoQuality) + 4.0f;
            const float c3W = measureInlineChipsW(PhotoResolutionOptions());
            const float totalW = l1W + c1W + 13.0f + l2W + c2W + 13.0f + l3W + c3W;
            float x = rightGroupEnd - totalW;
            x = addInlineChips(x + l1W, ChipGroup::PhotoAspect, PhotoAspectOptions(), 0.0) + 13.0f;
            x = addInlineChips(x + l2W, ChipGroup::PhotoCrop, PhotoCropInlineOptions(), 0.0) + 13.0f;
            addInlineChips(x + l3W, ChipGroup::PhotoResolution, PhotoResolutionOptions(), 0.0);
        }
    }

    zones.push_back({ControlId::PlanCBar, planCBarRect_, -1, L"", false, true});
}

// ==================== Animations ====================

void LiveBarView::UpdateAnimations() {
    const auto now = std::chrono::steady_clock::now();
    if (!tickInitialized_) {
        tickInitialized_ = true;
        lastTickTime_ = now;
    }
    const double dt = std::clamp(std::chrono::duration<double>(now - lastTickTime_).count(), 0.001, 0.05);
    lastTickTime_ = now;

    // Play/Pause morph spring
    playMorphSpring_.Step(dt);

    // SeekBar hover/drag smooth transitions (150ms)
    auto stepSeekAnim = [&](SeekBarAnim& sb) {
        const float targetHover = (sb.hovered || sb.dragging) ? 1.0f : 0.0f;
        const float targetThumb = sb.dragging ? 1.18f : (sb.hovered ? 1.1f : 1.0f);
        const float speed = static_cast<float>(dt) / 0.15f;
        if (sb.hoverT < targetHover) sb.hoverT = std::min(targetHover, sb.hoverT + speed);
        else if (sb.hoverT > targetHover) sb.hoverT = std::max(targetHover, sb.hoverT - speed);
        if (sb.thumbScale < targetThumb) sb.thumbScale = std::min(targetThumb, sb.thumbScale + speed * 0.25f);
        else if (sb.thumbScale > targetThumb) sb.thumbScale = std::max(targetThumb, sb.thumbScale - speed * 0.25f);
    };
    stepSeekAnim(mainSeekBar_);
    stepSeekAnim(ssSeekBar_);

    // Wide play button hover/press scale
    const float targetPlayScale = (pressedId_ == ControlId::PlanAPlayBtn) ? 0.98f : (hoverId_ == ControlId::PlanAPlayBtn ? 1.025f : 1.0f);
    playBtnScale_ += (targetPlayScale - playBtnScale_) * std::min(1.0f, static_cast<float>(dt) * 18.0f);

    // Pin angles
    const float fxTargetAngle = isEffectPinned_ ? 0.0f : 40.0f;
    const float stepTargetAngle = isStepPinned_ ? 0.0f : 40.0f;
    pinFXAngle_ += (fxTargetAngle - pinFXAngle_) * std::min(1.0f, static_cast<float>(dt) * 18.0f);
    pinStepAngle_ += (stepTargetAngle - pinStepAngle_) * std::min(1.0f, static_cast<float>(dt) * 18.0f);

    // Flyout opacity & pos
    bool flyoutMoved = false;
    for (int i = 0; i < 3; ++i) {
        auto& f = flyouts_[i];
        if (!f.open) continue;
        if (f.opacity < f.targetOpacity) {
            const float t = EaseOutExpoish(D2dUI::ElapsedMs(f.opacityStart, now) / 140.0f);
            f.opacity = f.startOpacity + (f.targetOpacity - f.startOpacity) * t;
        }
        if (f.animatePos && std::abs(f.left - f.targetLeft) > 0.1f) {
            const float t = EaseOutExpoish(D2dUI::ElapsedMs(f.posStart, now) / 160.0f);
            f.left = f.startLeft + (f.targetLeft - f.startLeft) * t;
            flyoutMoved = true;
            if (t >= 1.0f) f.left = f.targetLeft;
        }
    }
    if (flyoutMoved) {
        RebuildLayout();
        NotifyLayoutChanged();
    }

    // Plan C auto-dim after 2200ms
    if (state_.style == LiveHudStyle::Compact) {
        if (state_.playing && cActiveTool_ == LiveTool::None && !cHovered_) {
            if (!cDimmed_ && D2dUI::ElapsedMs(cLastWakeTime_, now) >= 2200.0f) {
                cDimmed_ = true;
                cBarOpacityStart_ = cBarOpacity_;
                cBarOpacityTarget_ = 0.22f;
                cOpacityAnimStart_ = now;
            }
        } else if (cDimmed_) {
            WakePlanC();
        }
        if (std::abs(cBarOpacity_ - cBarOpacityTarget_) > 0.002f) {
            const float dur = (cBarOpacityTarget_ < cBarOpacityStart_) ? 350.0f : 180.0f;
            const float t = EaseOutExpoish(D2dUI::ElapsedMs(cOpacityAnimStart_, now) / dur);
            cBarOpacity_ = cBarOpacityStart_ + (cBarOpacityTarget_ - cBarOpacityStart_) * t;
        } else {
            cBarOpacity_ = cBarOpacityTarget_;
        }
    }
}

// ==================== Drawing ====================

bool LiveBarView::Render(ID2D1DeviceContext* dc, D2D1_SIZE_F) {
    EnsureResources();
    if (layoutDirty_) {
        RebuildLayout();
    }
    UpdateAnimations();

    const ThemePalette pal = GetThemePalette(state_.theme);
    if (state_.style == LiveHudStyle::Capsule) {
        DrawPlanA(dc, pal);
    } else {
        DrawPlanC(dc, pal);
    }

    bool tipAnim = false;
    if (auto* tipBrush = Brush(dc, D2dUI::HexColor(0xFFFFFF))) {
        tipAnim = tooltip_.StepAndDraw(
            dc, dwrite_, fmtYaHei12Center_.Get(), tipBrush,
            kCanvasRootWidth, std::chrono::steady_clock::now());
    }

    // Return true if any animation, input caret blink, or Plan C idle timer is active.
    const bool morphing = std::abs(playMorphSpring_.x - playMorphSpring_.target) > 0.001 || std::abs(playMorphSpring_.v) > 0.02;
    const bool seekAnim = (mainSeekBar_.hoverT > 0.001f && mainSeekBar_.hoverT < 0.999f) ||
        (ssSeekBar_.hoverT > 0.001f && ssSeekBar_.hoverT < 0.999f);
    const bool playScaleAnim = std::abs(playBtnScale_ - (pressedId_ == ControlId::PlanAPlayBtn ? 0.98f : (hoverId_ == ControlId::PlanAPlayBtn ? 1.025f : 1.0f))) > 0.002f;
    const bool pinAnim = std::abs(pinFXAngle_ - (isEffectPinned_ ? 0.0f : 40.0f)) > 0.2f ||
        std::abs(pinStepAngle_ - (isStepPinned_ ? 0.0f : 40.0f)) > 0.2f;
    bool flyoutAnim = false;
    for (const auto& f : flyouts_) {
        if (f.open && (f.opacity < 0.995f || std::abs(f.left - f.targetLeft) > 0.1f)) {
            flyoutAnim = true;
        }
    }
    const bool cOpAnim = state_.style == LiveHudStyle::Compact && std::abs(cBarOpacity_ - cBarOpacityTarget_) > 0.002f;
    return morphing || seekAnim || playScaleAnim || pinAnim || flyoutAnim || cOpAnim || tipAnim || IsEditingText();
}

void LiveBarView::DrawSvgIcon(
    ID2D1DeviceContext* dc,
    ID2D1Geometry* geo,
    D2D1_RECT_F targetRect,
    float designSize,
    D2D1_COLOR_F color,
    float strokeWidth)
{
    if (!geo) return;
    const float w = targetRect.right - targetRect.left;
    const float h = targetRect.bottom - targetRect.top;
    const float sx = w / designSize;
    const float sy = h / designSize;

    D2D1_MATRIX_3X2_F prev{};
    dc->GetTransform(&prev);
    dc->SetTransform(D2D1::Matrix3x2F::Scale(sx, sy) * D2D1::Matrix3x2F::Translation(targetRect.left, targetRect.top) * prev);

    if (auto* brush = Brush(dc, color)) {
        dc->FillGeometry(geo, brush);
        if (strokeWidth > 0.0f) {
            dc->DrawGeometry(geo, brush, strokeWidth);
        }
    }
    dc->SetTransform(prev);
}

void LiveBarView::DrawSeekBar(
    ID2D1DeviceContext* dc,
    const SeekBarAnim& sb,
    double position,
    double duration,
    const ThemePalette& pal)
{
    const float ratio = (duration > 0.0) ? static_cast<float>(std::clamp(position / duration, 0.0, 1.0)) : 0.0f;
    const float trackH = 4.0f + 1.5f * sb.hoverT;
    const float cy = (sb.rect.top + sb.rect.bottom) * 0.5f;
    const float trackTop = cy - trackH * 0.5f;
    const float trackBottom = cy + trackH * 0.5f;
    const D2D1_RECT_F trackRect = D2D1::RectF(sb.rect.left, trackTop, sb.rect.right, trackBottom);

    if (auto* bgBrush = Brush(dc, RgbaColor(255, 255, 255, 0.16f))) {
        dc->FillRoundedRectangle(D2D1::RoundedRect(trackRect, trackH * 0.5f, trackH * 0.5f), bgBrush);
    }

    const float fillW = (sb.rect.right - sb.rect.left) * ratio;
    if (fillW > 0.5f) {
        const D2D1_RECT_F fillRect = D2D1::RectF(sb.rect.left, trackTop, sb.rect.left + fillW, trackBottom);
        auto fillBrush = CreateCssGradient(dc, fillRect, 90.0f, {
            {0.0f, pal.seekFill[0]},
            {0.55f, pal.seekFill[1]},
            {1.0f, pal.seekFill[2]},
        });
        if (fillBrush) {
            dc->FillRoundedRectangle(D2D1::RoundedRect(fillRect, trackH * 0.5f, trackH * 0.5f), fillBrush.Get());
        }
    }

    const float thumbX = sb.rect.left + fillW;
    const float thumbR = (sb.thumbDiameter * 0.5f) * sb.thumbScale;
    // Soft thumb shadow (0 1px 2.5px rgba(0,0,0,0.32))
    if (auto* shBrush = Brush(dc, RgbaColor(0, 0, 0, 0.22f))) {
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(thumbX, cy + 1.0f), thumbR + 1.0f, thumbR + 1.0f), shBrush);
    }
    if (auto* thumbBrush = Brush(dc, HexColor(0xFFFFFF))) {
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(thumbX, cy), thumbR, thumbR), thumbBrush);
    }
}

void LiveBarView::DrawSeekStepGlyph(
    ID2D1DeviceContext* dc,
    D2D1_RECT_F btnRect,
    float iconSize,
    bool isForward,
    D2D1_COLOR_F color)
{
    const float left = (btnRect.left + btnRect.right - iconSize) * 0.5f;
    const float top = (btnRect.top + btnRect.bottom - iconSize) * 0.5f;
    const D2D1_RECT_F iconRect = D2D1::RectF(left, top, left + iconSize, top + iconSize);
    DrawSvgIcon(dc, isForward ? geoForward_.Get() : geoBackward_.Get(), iconRect, 24.0f, color);

    const std::wstring text = FormatStepValue(state_.seekStep);
    const size_t len = text.size();
    size_t bucket = 0;
    if (len == 2) bucket = 1;
    else if (len == 3) bucket = 2;
    else if (len >= 4) bucket = 3;

    IDWriteTextFormat* fmt = (iconSize < 21.0f) ? fmtSeekCompact_[bucket].Get() : fmtSeekWide_[bucket].Get();
    if (fmt) {
        const float textCy = top + 17.25f * (iconSize / 24.0f);
        const D2D1_RECT_F textBox = D2D1::RectF(left - 2.0f, textCy - 8.0f, left + iconSize + 2.0f, textCy + 8.0f);
        if (auto* brush = Brush(dc, color)) {
            dc->DrawText(text.c_str(), static_cast<UINT32>(text.size()), fmt, textBox, brush);
        }
    }
}

void LiveBarView::DrawWidePlayButton(ID2D1DeviceContext* dc, D2D1_RECT_F rect, const ThemePalette& pal, float alpha) {
    const float cx = (rect.left + rect.right) * 0.5f;
    const float cy = (rect.top + rect.bottom) * 0.5f;
    const bool hovered = (hoverId_ == ControlId::PlanAPlayBtn);
    const bool pressed = (pressedId_ == ControlId::PlanAPlayBtn);

    D2D1_MATRIX_3X2_F prev{};
    dc->GetTransform(&prev);
    dc->SetTransform(D2D1::Matrix3x2F::Scale(playBtnScale_, playBtnScale_, D2D1::Point2F(cx, cy)) * prev);

    // Subtle drop shadow under ring
    if (auto* sh1 = Brush(dc, RgbaColor(0, 0, 0, 0.14f * alpha))) {
        dc->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy + 3.0f), 22.0f, 22.0f), sh1, 5.0f);
    }

    if (hovered) {
        if (auto* hBrush = Brush(dc, RgbaColor(255, 255, 255, 0.094f * alpha))) {
            dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 23.0f, 23.0f), hBrush);
        }
    }

    // Ring gradient matching TransportButtons.vue
    std::vector<float> offsets;
    float x1 = 0, y1 = 0.15f, x2 = 1.0f, y2 = 0.85f;
    if (pressed) {
        offsets = {0.40f, 0.53f, 0.66f, 0.79f, 0.92f, 1.00f};
        y1 = 0.17f; y2 = 0.83f;
    } else if (hovered) {
        offsets = {0.19f, 0.30f, 0.42f, 0.53f, 0.65f, 0.77f, 0.89f};
        y1 = 0.135f; y2 = 0.865f;
    } else {
        offsets = {0.29f, 0.41f, 0.52f, 0.64f, 0.76f, 0.87f, 1.00f};
    }
    std::vector<D2D1_GRADIENT_STOP> stops;
    stops.reserve(offsets.size());
    for (size_t i = 0; i < offsets.size(); ++i) {
        stops.push_back({offsets[i], MulAlpha(pal.ringGrad[i], alpha)});
    }
    ComPtr<ID2D1GradientStopCollection> col;
    if (SUCCEEDED(dc->CreateGradientStopCollection(stops.data(), static_cast<UINT32>(stops.size()), &col))) {
        ComPtr<ID2D1LinearGradientBrush> ringBrush;
        dc->CreateLinearGradientBrush(
            D2D1::LinearGradientBrushProperties(
                D2D1::Point2F(rect.left + x1 * 50.0f, rect.top + y1 * 50.0f),
                D2D1::Point2F(rect.left + x2 * 50.0f, rect.top + y2 * 50.0f)),
            col.Get(),
            &ringBrush);
        if (ringBrush) {
            dc->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 21.0f, 21.0f), ringBrush.Get(), 4.0f);
        }
    }

    // Play/Pause morph glyph (24x24, opticalOffsetX 1.75 when paused)
    const double t = std::clamp(playMorphSpring_.x, 0.0, 1.0);
    const float optX = static_cast<float>((1.0 - t) * 1.75);
    if (auto glyph = playMorph_.BuildGeometry(d2d_, t, 1.0f, cx - 12.0f + optX, cy - 12.0f)) {
        if (auto* white = Brush(dc, HexColor(0xFFFFFF, alpha))) {
            dc->FillGeometry(glyph.Get(), white);
        }
    }

    dc->SetTransform(prev);
}

void LiveBarView::DrawCompactPlayButton(ID2D1DeviceContext* dc, D2D1_RECT_F rect, float alpha) {
    const float cx = (rect.left + rect.right) * 0.5f;
    const float cy = (rect.top + rect.bottom) * 0.5f;
    const bool hovered = (hoverId_ == ControlId::PlanCPlayBtn);
    const bool pressed = (pressedId_ == ControlId::PlanCPlayBtn);
    const float circleAlpha = (pressed ? 0.28f : (hovered ? 0.23f : 0.16f)) * alpha;
    if (auto* circleBrush = Brush(dc, RgbaColor(255, 255, 255, circleAlpha))) {
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 13.0f, 13.0f), circleBrush);
    }

    const double t = std::clamp(playMorphSpring_.x, 0.0, 1.0);
    const float optX = static_cast<float>((1.0 - t) * 0.7);
    constexpr float scale = 18.0f / 24.0f;
    if (auto glyph = playMorph_.BuildGeometry(d2d_, t, scale, cx - 9.0f + optX, cy - 9.0f)) {
        if (auto* white = Brush(dc, HexColor(0xFFFFFF, alpha))) {
            dc->FillGeometry(glyph.Get(), white);
        }
    }
}

void LiveBarView::DrawNowPlayingWide(ID2D1DeviceContext* dc, D2D1_RECT_F rect) {
    const auto& str = GetStrings(state_.locale);
    const std::wstring title = state_.musicTitle;
    const std::wstring res = (state_.sourceWidth > 0 && state_.sourceHeight > 0)
        ? (std::to_wstring(state_.sourceWidth) + L"×" + std::to_wstring(state_.sourceHeight))
        : L"";
    const std::wstring artistSuffix = state_.musicArtist.empty() ? L"" : (L" · " + state_.musicArtist);
    const std::wstring sub = !artistSuffix.empty() ? artistSuffix : (state_.hasReceivedTitle ? L"" : str.nowPlayingSub);

    const float availW = std::max(10.0f, rect.right - rect.left);
    const float resW = res.empty() ? 0.0f : D2dUI::MeasureWidth(dwrite_, fmtUI11_.Get(), res);
    const float titleMaxW = std::max(10.0f, availW - (res.empty() ? 0.0f : resW + 6.0f));

    if (auto titleLayout = CreateEllipsisLayout(dwrite_, fmtUI17Semi_.Get(), title, titleMaxW, 24.0f)) {
        DWRITE_TEXT_METRICS tm{};
        titleLayout->GetMetrics(&tm);
        const float titleY = sub.empty() ? ((rect.top + rect.bottom) * 0.5f - 11.0f) : rect.top + 2.0f;
        if (auto* titleBrush = Brush(dc, HexColor(0xF5F3F1))) {
            dc->DrawTextLayout(D2D1::Point2F(rect.left, titleY), titleLayout.Get(), titleBrush);
        }
        if (!res.empty()) {
            const float rx = rect.left + std::min(tm.widthIncludingTrailingWhitespace, titleMaxW) + 6.0f;
            if (auto* resBrush = Brush(dc, HexColor(0xF5F3F1, 0.55f))) {
                dc->DrawText(res.c_str(), static_cast<UINT32>(res.size()), fmtUI11_.Get(),
                    D2D1::RectF(rx, titleY + 3.0f, rect.right, titleY + 21.0f), resBrush);
            }
        }
        if (!sub.empty()) {
            if (auto subLayout = CreateEllipsisLayout(dwrite_, fmtUI13_.Get(), sub, availW, 18.0f)) {
                if (auto* subBrush = Brush(dc, HexColor(0xF5F3F1, 0.70f))) {
                    dc->DrawTextLayout(D2D1::Point2F(rect.left, titleY + 24.0f), subLayout.Get(), subBrush);
                }
            }
        }
    }
}

void LiveBarView::DrawNowPlayingCompact(ID2D1DeviceContext* dc, D2D1_RECT_F rect, float alpha) {
    const std::wstring title = state_.musicTitle;
    const std::wstring res = (state_.sourceWidth > 0 && state_.sourceHeight > 0)
        ? (std::to_wstring(state_.sourceWidth) + L"×" + std::to_wstring(state_.sourceHeight))
        : L"";
    const std::wstring sub = state_.musicArtist.empty() ? L"" : (L" · " + state_.musicArtist);

    const float availW = std::max(10.0f, rect.right - rect.left);
    const float titleW = D2dUI::MeasureWidth(dwrite_, fmtUI12Semi_.Get(), title);
    const float resW = res.empty() ? 0.0f : D2dUI::MeasureWidth(dwrite_, fmtUI10_.Get(), res);
    const float resTotal = res.empty() ? 0.0f : (4.0f + resW);
    const float maxTitleW = std::max(10.0f, availW - resTotal);
    const float usedTitleW = std::min(titleW, maxTitleW);

    if (auto titleLayout = CreateEllipsisLayout(dwrite_, fmtUI12Semi_.Get(), title, maxTitleW, 24.0f)) {
        if (auto* tb = Brush(dc, RgbaColor(255, 255, 255, 0.94f * alpha))) {
            dc->DrawTextLayout(D2D1::Point2F(rect.left, rect.top), titleLayout.Get(), tb);
        }
    }
    float curX = rect.left + usedTitleW;
    if (!res.empty() && curX + 4.0f < rect.right) {
        curX += 4.0f;
        if (auto* rb = Brush(dc, RgbaColor(255, 255, 255, 0.55f * alpha))) {
            dc->DrawText(res.c_str(), static_cast<UINT32>(res.size()), fmtUI10_.Get(),
                D2D1::RectF(curX, rect.top + 1.0f, rect.right, rect.bottom), rb);
        }
        curX += resW;
    }
    if (!sub.empty() && curX + 12.0f < rect.right) {
        curX += 4.0f;
        const float subAvail = rect.right - curX;
        if (auto subLayout = CreateEllipsisLayout(dwrite_, fmtUI11_.Get(), sub, subAvail, 24.0f)) {
            if (auto* sb = Brush(dc, RgbaColor(255, 255, 255, 0.44f * alpha))) {
                dc->DrawTextLayout(D2D1::Point2F(curX, rect.top), subLayout.Get(), sb);
            }
        }
    }
}

void LiveBarView::DrawStepStepper(ID2D1DeviceContext* dc, D2D1_RECT_F troughRect, bool compact, const ThemePalette& pal, float alpha) {
    const auto& str = GetStrings(state_.locale);
    if (auto* bg = Brush(dc, RgbaColor(0, 0, 0, 0.169f * alpha))) {
        dc->FillRoundedRectangle(D2D1::RoundedRect(troughRect, 5.0f, 5.0f), bg);
    }
    if (auto* border = Brush(dc, RgbaColor(255, 255, 255, 0.039f * alpha))) {
        dc->DrawRoundedRectangle(D2D1::RoundedRect(troughRect, 5.0f, 5.0f), border, 1.0f);
    }

    const float btnW = compact ? 22.0f : 28.0f;
    const D2D1_RECT_F minusRect = D2D1::RectF(troughRect.left + 4.0f, troughRect.top + 4.0f, troughRect.left + 4.0f + btnW, troughRect.bottom - 4.0f);
    const D2D1_RECT_F plusRect = D2D1::RectF(troughRect.right - 4.0f - btnW, troughRect.top + 4.0f, troughRect.right - 4.0f, troughRect.bottom - 4.0f);

    auto drawBtn = [&](D2D1_RECT_F r, ControlId id, const wchar_t* sym) {
        const bool hov = (hoverId_ == id);
        const bool prs = (pressedId_ == id);
        if (prs || hov) {
            if (auto* hb = Brush(dc, RgbaColor(255, 255, 255, (prs ? 0.118f : 0.078f) * alpha))) {
                dc->FillRoundedRectangle(D2D1::RoundedRect(r, 3.5f, 3.5f), hb);
            }
        }
        if (auto* tb = Brush(dc, RgbaColor(249, 247, 244, 0.90f * alpha))) {
            auto* fmt = compact ? fmtUI12Center_.Get() : fmtUI13Center_.Get();
            if (fmt) dc->DrawText(sym, 1, fmt, r, tb);
        }
    };
    drawBtn(minusRect, ControlId::StepMinusBtn, L"−");
    drawBtn(plusRect, ControlId::StepPlusBtn, L"+");

    const float inputW = compact ? 36.0f : 42.0f;
    const float unitW = D2dUI::MeasureWidth(dwrite_, fmtYaHei11_.Get(), str.secondsUnit);
    const float centerSpaceL = minusRect.right;
    const float centerSpaceR = plusRect.left;
    const float totalContentW = inputW + 2.0f + unitW;
    const float startX = compact ? minusRect.right : ((centerSpaceL + centerSpaceR - totalContentW) * 0.5f);
    const D2D1_RECT_F textBox = D2D1::RectF(startX, troughRect.top + 4.0f, startX + inputW, troughRect.bottom - 4.0f);
    const D2D1_RECT_F unitBox = D2D1::RectF(textBox.right + 2.0f, troughRect.top + 4.0f, textBox.right + 2.0f + unitW + 4.0f, troughRect.bottom - 4.0f);

    if (auto* br = Brush(dc, HexColor(0xFFFFFF, alpha))) {
        auto* centerFmt = compact ? fmtUI11_5Center_.Get() : fmtUI12Center_.Get();
        const std::wstring disp = stepEdit_.focused ? stepEdit_.text : FormatStepValue(state_.seekStep);
        D2dUI::DrawTextEditContents(
            dc, dwrite_, centerFmt, br, stepEdit_, disp, textBox,
            pal.accentBright, alpha, std::chrono::steady_clock::now(), 2.0f);
    }

    if (auto* ub = Brush(dc, RgbaColor(249, 247, 244, 0.90f * alpha))) {
        dc->DrawText(str.secondsUnit.c_str(), static_cast<UINT32>(str.secondsUnit.size()),
            compact ? fmtYaHei11_.Get() : fmtYaHei11_5_.Get(), unitBox, ub);
    }
}

void LiveBarView::DrawSSInput(ID2D1DeviceContext* dc, D2D1_RECT_F boxRect, bool compact, const ThemePalette& pal, float alpha) {
    if (compact) {
        if (auto* bg = Brush(dc, RgbaColor(0, 0, 0, 0.169f * alpha))) {
            dc->FillRoundedRectangle(D2D1::RoundedRect(boxRect, 5.0f, 5.0f), bg);
        }
        if (auto* border = Brush(dc, RgbaColor(255, 255, 255, 0.039f * alpha))) {
            dc->DrawRoundedRectangle(D2D1::RoundedRect(boxRect, 5.0f, 5.0f), border, 1.0f);
        }
    } else {
        if (auto* bg = Brush(dc, RgbaColor(255, 255, 255, 0.071f * alpha))) {
            dc->FillRoundedRectangle(D2D1::RoundedRect(boxRect, 4.0f, 4.0f), bg);
        }
        if (auto* border = Brush(dc, RgbaColor(255, 255, 255, 0.133f * alpha))) {
            dc->DrawRoundedRectangle(D2D1::RoundedRect(boxRect, 4.0f, 4.0f), border, 1.0f);
        }
    }

    constexpr float inputW = 34.0f;
    const D2D1_RECT_F textBox = D2D1::RectF(boxRect.left + 4.0f, boxRect.top + 1.0f, boxRect.left + 4.0f + inputW, boxRect.bottom - 1.0f);
    const D2D1_RECT_F unitBox = D2D1::RectF(textBox.right + 2.0f, boxRect.top + 1.0f, boxRect.right - 2.0f, boxRect.bottom - 1.0f);

    if (auto* br = Brush(dc, HexColor(0xFFFFFF, alpha))) {
        auto* centerFmt = compact ? fmtUI11Center_.Get() : fmtUI11_5Center_.Get();
        const std::wstring disp = ssEdit_.focused ? ssEdit_.text : FormatRatioValue(state_.supersample);
        D2dUI::DrawTextEditContents(
            dc, dwrite_, centerFmt, br, ssEdit_, disp, textBox,
            pal.accentBright, alpha, std::chrono::steady_clock::now(), 2.0f);
    }

    auto* unitFmt = compact ? fmtUI11_.Get() : fmtUI11_5_.Get();
    if (auto* ub = Brush(dc, HexColor(0xFFFFFF, alpha))) {
        dc->DrawText(L"×", 1, unitFmt, unitBox, ub);
    }
}

void LiveBarView::DrawChipTroughAndRows(ID2D1DeviceContext* dc, D2D1_RECT_F troughRect, ChipGroup group, double currentVal, const ThemePalette& pal) {
    if (auto* bg = Brush(dc, RgbaColor(0, 0, 0, 0.169f))) {
        dc->FillRoundedRectangle(D2D1::RoundedRect(troughRect, 5.0f, 5.0f), bg);
    }
    if (auto* border = Brush(dc, RgbaColor(255, 255, 255, 0.039f))) {
        dc->DrawRoundedRectangle(D2D1::RoundedRect(troughRect, 5.0f, 5.0f), border, 1.0f);
    }

    int nativeChipVal = -1;
    if (state_.nativeAspect > 1.0f) {
        const bool nativeIs21_9 = (state_.nativeAspect >= 2.05f);
        if (group == ChipGroup::Viewport) {
            nativeChipVal = static_cast<int>(nativeIs21_9 ? LiveExpandMode::Lock21_9 : LiveExpandMode::Lock16_9);
        } else if (group == ChipGroup::PhotoAspect) {
            nativeChipVal = nativeIs21_9 ? 2 : 1;
        }
    }

    for (size_t i = 0; i < chips_.size(); ++i) {
        const auto& c = chips_[i];
        if (c.group != group) continue;
        const bool sel = ChipMatches(c.value, currentVal, c.tolerance);
        const bool hov = (hoverId_ == ControlId::OptionChip && hoverChipIndex_ == static_cast<int>(i));
        const bool prs = (pressedId_ == ControlId::OptionChip && pressedChipIndex_ == static_cast<int>(i));

        float bgAlpha = 0.0f;
        if (sel) bgAlpha = 0.16f;
        else if (prs) bgAlpha = 0.118f;
        else if (hov) bgAlpha = 0.078f;

        if (bgAlpha > 0.0f) {
            if (auto* cb = Brush(dc, RgbaColor(255, 255, 255, bgAlpha))) {
                dc->FillRoundedRectangle(D2D1::RoundedRect(c.rect, 3.5f, 3.5f), cb);
            }
        }
        const D2D1_COLOR_F txtCol = (sel || hov || prs) ? HexColor(0xFFFFFF) : RgbaColor(255, 255, 255, 0.65f);
        if (auto* tb = Brush(dc, txtCol)) {
            auto* f = sel ? fmtYaHei11_5SemiCenter_.Get() : fmtYaHei11_5Center_.Get();
            if (f) dc->DrawText(c.label.c_str(), static_cast<UINT32>(c.label.size()), f, c.rect, tb);
        }
        if (nativeChipVal >= 0 && static_cast<int>(c.value) == nativeChipVal) {
            if (auto* dot = Brush(dc, pal.accentBright)) {
                dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(c.rect.right - 4.5f, c.rect.top + 4.5f), 1.8f, 1.8f), dot);
            }
        }
    }
}

void LiveBarView::DrawFlyoutPanel(ID2D1DeviceContext* dc, int flyoutIdx, const ThemePalette& pal) {
    const auto& fl = flyouts_[flyoutIdx];
    if (!fl.open || fl.opacity <= 0.01f) return;

    const auto& str = GetStrings(state_.locale);
    float fw = 0.0f, fh = 0.0f, dummyA = 0.0f;
    ComputeFlyoutMetrics(flyoutIdx, fw, fh, dummyA);
    if (fw <= 0.0f || fh <= 0.0f) return;

    const float bottomY = kCanvasRootHeight - fl.bottom;
    const D2D1_RECT_F shell = D2D1::RectF(fl.left, bottomY - fh, fl.left + fw, bottomY);
    const float op = fl.opacity;

    if (auto grad = CreateCssGradient(dc, shell, 130.0f, {
            {0.0f, RgbaColor(46, 36, 35, 0.839f * op)},
            {0.53f, RgbaColor(31, 27, 27, 0.922f * op)},
            {1.0f, RgbaColor(25, 22, 23, 0.941f * op)},
        })) {
        dc->FillRoundedRectangle(D2D1::RoundedRect(shell, 8.0f, 8.0f), grad.Get());
    }
    if (auto* border = Brush(dc, RgbaColor(255, 255, 255, 0.10f * op))) {
        dc->DrawRoundedRectangle(D2D1::RoundedRect(shell, 8.0f, 8.0f), border, 1.0f);
    }

    const D2D1_RECT_F inner = D2D1::RectF(shell.left + 6.0f, shell.top + 6.0f, shell.right - 6.0f, shell.bottom - 6.0f);
    auto drawHeader = [&](const std::wstring& title, const std::wstring& shortcut, bool hasPin, bool pinned, ControlId pinId, float pinAngle) {
        const D2D1_RECT_F titleRect = D2D1::RectF(inner.left + 8.0f, inner.top + 2.0f, inner.right - 64.0f, inner.top + 26.0f);
        if (auto* tb = Brush(dc, HexColor(0xFFFFFF, op))) {
            dc->DrawText(title.c_str(), static_cast<UINT32>(title.size()), fmtYaHei13Semi_.Get(), titleRect, tb);
        }
        float rightCursor = inner.right - 8.0f;
        if (hasPin) {
            const D2D1_RECT_F pinRect = D2D1::RectF(rightCursor - 24.0f, inner.top + 2.0f, rightCursor, inner.top + 26.0f);
            const bool hov = (hoverId_ == pinId);
            const bool prs = (pressedId_ == pinId);
            if (pinned) {
                if (auto* pb = Brush(dc, MulAlpha(hov ? pal.accentToggleHover : pal.accentToggle, op))) {
                    dc->FillRoundedRectangle(D2D1::RoundedRect(pinRect, 4.0f, 4.0f), pb);
                }
            } else if (prs || hov) {
                if (auto* hb = Brush(dc, RgbaColor(255, 255, 255, (prs ? 0.102f : 0.071f) * op))) {
                    dc->FillRoundedRectangle(D2D1::RoundedRect(pinRect, 4.0f, 4.0f), hb);
                }
            }
            const D2D1_COLOR_F iconCol = pinned ? MulAlpha(pal.accentBright, op) : RgbaColor(249, 247, 244, 0.90f * op);
            const D2D1_RECT_F iconR = D2D1::RectF(pinRect.left + 5.5f, pinRect.top + 5.5f, pinRect.left + 18.5f, pinRect.top + 18.5f);
            const float cx = (iconR.left + iconR.right) * 0.5f;
            const float cy = (iconR.top + iconR.bottom) * 0.5f;
            D2D1_MATRIX_3X2_F prev{};
            dc->GetTransform(&prev);
            dc->SetTransform(D2D1::Matrix3x2F::Rotation(pinAngle, D2D1::Point2F(cx, cy)) * prev);
            if (geoPin_) {
                D2D1_MATRIX_3X2_F cur{};
                dc->GetTransform(&cur);
                dc->SetTransform(D2D1::Matrix3x2F::Scale(13.0f / 24.0f, 13.0f / 24.0f) *
                    D2D1::Matrix3x2F::Translation(iconR.left, iconR.top) * cur);
                if (auto* b = Brush(dc, iconCol)) {
                    if (pinned) dc->FillGeometry(geoPin_.Get(), b);
                    dc->DrawGeometry(geoPin_.Get(), b, 1.6f, roundStroke_.Get());
                }
            }
            dc->SetTransform(prev);
            rightCursor -= 28.0f;
        }
        if (!shortcut.empty()) {
            const D2D1_RECT_F scRect = D2D1::RectF(rightCursor - 36.0f, inner.top + 2.0f, rightCursor, inner.top + 26.0f);
            if (fmtUI10Right_) {
                if (auto* sb = Brush(dc, RgbaColor(255, 255, 255, 0.46f * op))) {
                    dc->DrawText(shortcut.c_str(), static_cast<UINT32>(shortcut.size()), fmtUI10Right_.Get(), scRect, sb);
                }
            }
        }
    };

    if (flyoutIdx == 0) {
        drawHeader(str.toolEffect, L"", true, isEffectPinned_, ControlId::FXPinBtn, pinFXAngle_);
        DrawChipTroughAndRows(dc, D2D1::RectF(inner.left + 4.0f, inner.top + 32.0f, inner.right - 4.0f, inner.top + 62.0f),
            ChipGroup::Effect, static_cast<double>(state_.sweatLevel), pal);
    } else if (flyoutIdx == 1) {
        drawHeader(str.toolStep, L"", true, isStepPinned_, ControlId::StepPinBtn, pinStepAngle_);
        DrawChipTroughAndRows(dc, D2D1::RectF(inner.left + 4.0f, inner.top + 32.0f, inner.right - 4.0f, inner.top + 62.0f),
            ChipGroup::StepPreset, state_.seekStep, pal);
        if (auto* lb = Brush(dc, RgbaColor(249, 247, 244, 0.90f * op))) {
            dc->DrawText(str.stepCustom.c_str(), static_cast<UINT32>(str.stepCustom.size()), fmtYaHei11_5_.Get(),
                D2D1::RectF(inner.left + 4.0f, inner.top + 68.0f, inner.left + 46.0f, inner.top + 98.0f), lb);
        }
        DrawStepStepper(dc, planAFlyoutStepStepperRect_, false, pal, op);
    } else if (sharedTool_ == LiveTool::Viewport) {
        drawHeader(str.toolViewportLong, L"F9", false, false, ControlId::None, 0.0f);
        DrawChipTroughAndRows(dc, D2D1::RectF(inner.left + 4.0f, inner.top + 30.0f, inner.right - 4.0f, inner.top + 60.0f),
            ChipGroup::Viewport, static_cast<double>(state_.viewportMode), pal);
    } else if (sharedTool_ == LiveTool::Supersampling) {
        drawHeader(str.supersample, L"", false, false, ControlId::None, 0.0f);
        DrawSSInput(dc, planAFlyoutSSInputRect_, false, pal, op);
        DrawSeekBar(dc, ssSeekBar_, std::clamp(state_.supersample, 1.0f, 8.0f) - 1.0f, 7.0, pal);
        DrawChipTroughAndRows(dc, D2D1::RectF(inner.left + 4.0f, inner.top + 62.0f, inner.right - 4.0f, inner.top + 92.0f),
            ChipGroup::Supersampling, state_.supersample, pal);
    } else if (sharedTool_ == LiveTool::Photo) {
        drawHeader(str.toolPhoto, L"", false, false, ControlId::None, 0.0f);
        const float colL = inner.left + 46.0f;
        const float colR = inner.right - 4.0f;
        auto drawSideLabel = [&](float top, const std::wstring& txt) {
            if (auto* lb = Brush(dc, RgbaColor(249, 247, 244, 0.90f * op))) {
                dc->DrawText(txt.c_str(), static_cast<UINT32>(txt.size()), fmtYaHei11_5_.Get(),
                    D2D1::RectF(inner.left + 4.0f, top, colL, top + 30.0f), lb);
            }
        };
        drawSideLabel(inner.top + 30.0f, str.photoAspect);
        DrawChipTroughAndRows(dc, D2D1::RectF(colL, inner.top + 30.0f, colR, inner.top + 60.0f),
            ChipGroup::PhotoAspect, state_.photoRatio, pal);
        drawSideLabel(inner.top + 66.0f, str.photoCrop);
        DrawChipTroughAndRows(dc, D2D1::RectF(colL, inner.top + 66.0f, colR, inner.top + 96.0f),
            ChipGroup::PhotoCrop, state_.photoFitMode, pal);
        drawSideLabel(inner.top + 102.0f, str.photoQuality);
        DrawChipTroughAndRows(dc, D2D1::RectF(colL, inner.top + 102.0f, colR, inner.top + 132.0f),
            ChipGroup::PhotoResolution, state_.photoMaxRes, pal);
    }
}

void LiveBarView::DrawPlanA(ID2D1DeviceContext* dc, const ThemePalette& pal) {
    // Draw flyouts underneath/behind capsule z-order (or above, non-overlapping)
    DrawFlyoutPanel(dc, 2, pal);
    DrawFlyoutPanel(dc, 0, pal);
    DrawFlyoutPanel(dc, 1, pal);

    // Main Capsule Surface
    if (auto grad = CreateCssGradient(dc, planABarRect_, 130.0f, {
            {0.0f, RgbaColor(35, 28, 28, 0.922f)},
            {0.55f, RgbaColor(24, 20, 20, 0.949f)},
            {1.0f, RgbaColor(20, 17, 18, 0.973f)},
        })) {
        dc->FillRoundedRectangle(D2D1::RoundedRect(planABarRect_, 20.0f, 20.0f), grad.Get());
    }
    if (auto* border = Brush(dc, RgbaColor(255, 255, 255, 0.10f))) {
        dc->DrawRoundedRectangle(D2D1::RoundedRect(planABarRect_, 20.0f, 20.0f), border, 1.0f);
    }

    // Row 1: Timecodes + SeekBar + Theme + Close
    const float row1Left = planABarRect_.left + 18.0f;
    const float row1CenterY = planABarRect_.top + 8.0f + 15.0f;
    const double dispTime = DisplayedTime();
    const double dur = std::max(0.0, state_.duration);
    const std::wstring curStr = FormatTimecode(dispTime, false, true);
    const std::wstring remStr = L"-" + FormatTimecode(std::max(0.0, dur - dispTime), true, true);

    if (auto* b = Brush(dc, RgbaColor(242, 249, 246, 0.953f))) {
        dc->DrawText(curStr.c_str(), static_cast<UINT32>(curStr.size()), fmtUI12_.Get(),
            D2D1::RectF(row1Left, row1CenterY - 9.0f, row1Left + 48.0f, row1CenterY + 9.0f), b);
    }
    if (auto* b = Brush(dc, RgbaColor(184, 249, 246, 0.953f))) {
        if (fmtUI12Right_) {
            dc->DrawText(remStr.c_str(), static_cast<UINT32>(remStr.size()), fmtUI12Right_.Get(),
                D2D1::RectF(mainSeekBar_.rect.right + 16.0f, row1CenterY - 9.0f, mainSeekBar_.rect.right + 64.0f, row1CenterY + 9.0f), b);
        }
    }
    DrawSeekBar(dc, mainSeekBar_, dispTime, dur, pal);

    // Close button
    for (const auto& z : hitZones_) {
        if (z.id == ControlId::PlanACloseBtn) {
            const bool hov = (hoverId_ == ControlId::PlanACloseBtn);
            const bool prs = (pressedId_ == ControlId::PlanACloseBtn);
            if (prs || hov) {
                if (auto* bg = Brush(dc, RgbaColor(255, 77, 79, prs ? 0.302f : 0.169f))) {
                    dc->FillRoundedRectangle(D2D1::RoundedRect(z.rect, 12.0f, 12.0f), bg);
                }
            }
            const D2D1_COLOR_F col = (hov || prs) ? HexColor(0xFFFFFF) : RgbaColor(255, 255, 255, 0.60f);
            if (auto* xb = Brush(dc, col)) {
                const float x0 = z.rect.left + 7.5f + 1.5f;
                const float y0 = z.rect.top + 7.5f + 1.5f;
                const float x1 = z.rect.left + 7.5f + 8.5f;
                const float y1 = z.rect.top + 7.5f + 8.5f;
                dc->DrawLine(D2D1::Point2F(x0 - 0.5f, y0 - 0.5f), D2D1::Point2F(x1 - 0.5f, y1 - 0.5f), xb, 1.3f, roundStroke_.Get());
                dc->DrawLine(D2D1::Point2F(x1 - 0.5f, y0 - 0.5f), D2D1::Point2F(x0 - 0.5f, y1 - 0.5f), xb, 1.3f, roundStroke_.Get());
            }
        }
    }

    // Row 2: NowPlaying + Center + Right
    DrawNowPlayingWide(dc, planANowPlayingRect_);

    auto drawUtilityBg = [&](const HitZone& z, bool isOpen) -> D2D1_COLOR_F {
        const bool hov = (hoverId_ == z.id);
        const bool prs = (pressedId_ == z.id);
        if (prs) {
            if (auto* b = Brush(dc, RgbaColor(255, 255, 255, 0.122f))) {
                dc->FillRoundedRectangle(D2D1::RoundedRect(z.rect, 18.0f, 18.0f), b);
            }
        } else if (hov) {
            if (auto* b = Brush(dc, RgbaColor(255, 255, 255, 0.075f))) {
                dc->FillRoundedRectangle(D2D1::RoundedRect(z.rect, 18.0f, 18.0f), b);
            }
        } else if (isOpen) {
            if (auto* b = Brush(dc, RgbaColor(255, 255, 255, 0.071f))) {
                dc->FillRoundedRectangle(D2D1::RoundedRect(z.rect, 18.0f, 18.0f), b);
            }
        }
        return (hov || prs) ? HexColor(0xFFFFFF) : RgbaColor(249, 247, 244, 0.90f);
    };

    for (const auto& z : hitZones_) {
        switch (z.id) {
        case ControlId::PlanAFXBtn: {
            const auto col = drawUtilityBg(z, isEffectOpen_);
            if (auto* b = Brush(dc, col)) {
                dc->DrawText(L"FX", 2, fmtUI9_5Semi_.Get(), z.rect, b);
            }
            break;
        }
        case ControlId::PlanARewindBtn: {
            const auto col = drawUtilityBg(z, false);
            DrawSeekStepGlyph(dc, z.rect, 24.0f, false, col);
            break;
        }
        case ControlId::PlanAPlayBtn:
            DrawWidePlayButton(dc, z.rect, pal, 1.0f);
            break;
        case ControlId::PlanAForwardBtn: {
            const auto col = drawUtilityBg(z, false);
            DrawSeekStepGlyph(dc, z.rect, 24.0f, true, col);
            break;
        }
        case ControlId::PlanAStepBtn: {
            const auto col = drawUtilityBg(z, isStepOpen_);
            if (auto* b = Brush(dc, col)) {
                dc->DrawText(L"STEP", 4, fmtUI8_5Semi_.Get(), z.rect, b);
            }
            break;
        }
        case ControlId::PlanASSBtn: {
            const auto col = drawUtilityBg(z, sharedTool_ == LiveTool::Supersampling);
            const std::wstring ssText = FormatMultiplier(state_.supersample);
            if (auto* b = Brush(dc, col)) {
                dc->DrawText(ssText.c_str(), static_cast<UINT32>(ssText.size()), fmtUI11Semi_.Get(), z.rect, b);
            }
            if (std::abs(state_.supersample - 1.0f) > 0.05f) {
                const float mx = (z.rect.left + z.rect.right) * 0.5f;
                const D2D1_RECT_F mark = D2D1::RectF(mx - 6.0f, z.rect.bottom - 5.0f, mx + 6.0f, z.rect.bottom - 3.0f);
                if (auto* mb = Brush(dc, pal.accentBright)) {
                    dc->FillRoundedRectangle(D2D1::RoundedRect(mark, 1.0f, 1.0f), mb);
                }
            }
            break;
        }
        case ControlId::PlanAViewportBtn: {
            const auto col = drawUtilityBg(z, sharedTool_ == LiveTool::Viewport);
            const float cx = (z.rect.left + z.rect.right) * 0.5f;
            const float cy = (z.rect.top + z.rect.bottom) * 0.5f;
            DrawSvgIcon(dc, geoViewport_.Get(), D2D1::RectF(cx - 10.0f, cy - 10.0f, cx + 10.0f, cy + 10.0f), 20.0f, col, 0.4f);
            if (state_.viewportMode != LiveExpandMode::Fill) {
                const D2D1_RECT_F mark = D2D1::RectF(cx - 5.0f, z.rect.bottom - 5.0f, cx + 5.0f, z.rect.bottom - 3.0f);
                if (auto* mb = Brush(dc, pal.accentBright)) {
                    dc->FillRoundedRectangle(D2D1::RoundedRect(mark, 1.0f, 1.0f), mb);
                }
            }
            break;
        }
        case ControlId::PlanAPhotoBtn: {
            const auto col = drawUtilityBg(z, sharedTool_ == LiveTool::Photo);
            const float cx = (z.rect.left + z.rect.right) * 0.5f;
            const float cy = (z.rect.top + z.rect.bottom) * 0.5f;
            DrawSvgIcon(dc, geoPhoto_.Get(), D2D1::RectF(cx - 10.0f, cy - 10.0f, cx + 10.0f, cy + 10.0f), 20.0f, col, 0.4f);
            break;
        }
        case ControlId::SchemeGrip:
            DrawSchemeGrip(dc, z.rect, pal);
            break;
        default:
            break;
        }
    }
}

void LiveBarView::DrawSchemeGrip(ID2D1DeviceContext* dc, const D2D1_RECT_F& rect, const ThemePalette& pal) {
    const bool hov = (hoverId_ == ControlId::SchemeGrip);
    const bool prs = (pressedId_ == ControlId::SchemeGrip);
    const D2D1_COLOR_F col = prs ? pal.accent : (hov ? pal.accentBright : RgbaColor(255, 255, 255, 0.349f));
    if (auto* gb = Brush(dc, col)) {
        const float gx = rect.left + 3.5f;
        const float gy = rect.top + 3.5f;
        constexpr float s = 11.0f / 12.0f;
        dc->DrawLine(D2D1::Point2F(gx + 11.0f * s, gy + 1.0f * s), D2D1::Point2F(gx + 1.0f * s, gy + 11.0f * s), gb, 1.2f, roundStroke_.Get());
        dc->DrawLine(D2D1::Point2F(gx + 11.0f * s, gy + 5.5f * s), D2D1::Point2F(gx + 5.5f * s, gy + 11.0f * s), gb, 1.2f, roundStroke_.Get());
        dc->DrawLine(D2D1::Point2F(gx + 11.0f * s, gy + 9.6f * s), D2D1::Point2F(gx + 9.6f * s, gy + 11.0f * s), gb, 1.2f, roundStroke_.Get());
    }
}

void LiveBarView::DrawPlanC(ID2D1DeviceContext* dc, const ThemePalette& pal) {
    const float alpha = cBarOpacity_;
    const auto& str = GetStrings(state_.locale);

    // Note: if alpha < 1.0, wrap Plan C in a cached D2D Layer so overlapping components dim uniformly like CSS opacity.
    bool layerPushed = false;
    if (alpha < 0.998f) {
        if (!planCLayer_ || planCLayerDc_ != dc) {
            planCLayer_.Reset();
            planCLayerDc_ = dc;
            if (FAILED(dc->CreateLayer(&planCLayer_))) {
                planCLayerDc_ = nullptr;
            }
        }
        if (planCLayer_) {
            dc->PushLayer(D2D1::LayerParameters(planCBarRect_, nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                D2D1::Matrix3x2F::Identity(), alpha), planCLayer_.Get());
            layerPushed = true;
        }
    }

    if (auto grad = CreateCssGradient(dc, planCBarRect_, 130.0f, {
            {0.0f, RgbaColor(35, 28, 28, 0.922f)},
            {0.55f, RgbaColor(24, 20, 20, 0.949f)},
            {1.0f, RgbaColor(20, 17, 18, 0.973f)},
        })) {
        dc->FillRoundedRectangle(D2D1::RoundedRect(planCBarRect_, 16.0f, 16.0f), grad.Get());
    }
    if (auto* border = Brush(dc, RgbaColor(255, 255, 255, 0.10f))) {
        dc->DrawRoundedRectangle(D2D1::RoundedRect(planCBarRect_, 16.0f, 16.0f), border, 1.0f);
    }

    DrawSeekBar(dc, mainSeekBar_, DisplayedTime(), std::max(0.0, state_.duration), pal);

    const float cTop = planCBarRect_.top + 21.0f;
    const float cCenterY = cTop + 18.0f;

    auto drawToolBtnBg = [&](const HitZone& z) -> D2D1_COLOR_F {
        const bool hov = (hoverId_ == z.id);
        const bool prs = (pressedId_ == z.id);
        if (prs || hov) {
            if (auto* b = Brush(dc, RgbaColor(255, 255, 255, prs ? 0.118f : 0.078f))) {
                dc->FillRoundedRectangle(D2D1::RoundedRect(z.rect, 6.0f, 6.0f), b);
            }
        }
        return (hov || prs) ? HexColor(0xFFFFFF) : RgbaColor(249, 247, 244, 0.90f);
    };

    if (cActiveTool_ == LiveTool::None) {
        for (const auto& z : hitZones_) {
            switch (z.id) {
            case ControlId::PlanCPlayBtn:
                DrawCompactPlayButton(dc, z.rect, 1.0f);
                break;
            case ControlId::PlanCRewindBtn: {
                const auto col = drawToolBtnBg(z);
                DrawSeekStepGlyph(dc, z.rect, 18.0f, false, col);
                break;
            }
            case ControlId::PlanCForwardBtn: {
                const auto col = drawToolBtnBg(z);
                DrawSeekStepGlyph(dc, z.rect, 18.0f, true, col);
                break;
            }
            case ControlId::PlanCStepBtn: {
                const auto col = drawToolBtnBg(z);
                const std::wstring lbl = FormatStepValue(state_.seekStep) + L"s";
                const float lblW = D2dUI::MeasureWidth(dwrite_, fmtUI11Semi_.Get(), lbl);
                const D2D1_RECT_F r1 = D2D1::RectF(z.rect.left + 7.0f, z.rect.top, z.rect.left + 7.0f + lblW, z.rect.bottom);
                const D2D1_RECT_F r2 = D2D1::RectF(r1.right + 2.0f, z.rect.top, z.rect.right - 5.0f, z.rect.bottom);
                if (auto* b = Brush(dc, col)) {
                    dc->DrawText(lbl.c_str(), static_cast<UINT32>(lbl.size()), fmtUI11Semi_.Get(), r1, b);
                }
                if (auto* cb = Brush(dc, RgbaColor(255, 255, 255, 0.533f))) {
                    if (fmtUI9_) dc->DrawText(L"▾", 1, fmtUI9_.Get(), r2, cb);
                }
                // Timecode + Divider-16 immediately right of stepBtn
                float tcX = z.rect.right + 2.0f + 6.0f;
                const std::wstring curStr = FormatTimecode(DisplayedTime(), false, true);
                const std::wstring sepStr = L" / ";
                const std::wstring durStr = FormatTimecode(state_.duration, false, true);
                const float curW = D2dUI::MeasureWidth(dwrite_, fmtUI11_5Semi_.Get(), curStr);
                const float sepW = D2dUI::MeasureWidth(dwrite_, fmtUI11_5_.Get(), sepStr);
                const float durW = D2dUI::MeasureWidth(dwrite_, fmtUI11_5_.Get(), durStr);
                if (auto* b = Brush(dc, HexColor(0xFFFFFF))) {
                    dc->DrawText(curStr.c_str(), static_cast<UINT32>(curStr.size()), fmtUI11_5Semi_.Get(),
                        D2D1::RectF(tcX, cCenterY - 9.0f, tcX + curW + 2.0f, cCenterY + 9.0f), b);
                }
                tcX += curW;
                if (auto* b = Brush(dc, RgbaColor(255, 255, 255, 0.40f))) {
                    dc->DrawText(sepStr.c_str(), static_cast<UINT32>(sepStr.size()), fmtUI11_5_.Get(),
                        D2D1::RectF(tcX, cCenterY - 9.0f, tcX + sepW + 2.0f, cCenterY + 9.0f), b);
                }
                tcX += sepW;
                if (auto* b = Brush(dc, RgbaColor(255, 255, 255, 0.60f))) {
                    dc->DrawText(durStr.c_str(), static_cast<UINT32>(durStr.size()), fmtUI11_5_.Get(),
                        D2D1::RectF(tcX, cCenterY - 9.0f, tcX + durW + 2.0f, cCenterY + 9.0f), b);
                }
                tcX += durW + 8.0f + 2.0f;
                if (auto* div = Brush(dc, RgbaColor(255, 255, 255, 0.125f))) {
                    dc->FillRectangle(D2D1::RectF(tcX, cCenterY - 8.0f, tcX + 1.0f, cCenterY + 8.0f), div);
                }
                break;
            }
            case ControlId::PlanCFXBtn: {
                const auto col = drawToolBtnBg(z);
                if (auto* b = Brush(dc, col)) {
                    if (fmtUI11BoldCenter_) dc->DrawText(L"FX", 2, fmtUI11BoldCenter_.Get(), z.rect, b);
                }
                if (state_.sweatLevel != LiveSweatRemove::Off) {
                    if (auto* dot = Brush(dc, pal.accentBright)) {
                        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(z.rect.right - 6.0f, z.rect.top + 6.0f), 2.0f, 2.0f), dot);
                    }
                }
                break;
            }
            case ControlId::PlanCSSBtn: {
                const auto col = drawToolBtnBg(z);
                const std::wstring ssText = FormatMultiplier(state_.supersample);
                if (auto* b = Brush(dc, col)) {
                    dc->DrawText(ssText.c_str(), static_cast<UINT32>(ssText.size()), fmtUI11Semi_.Get(), z.rect, b);
                }
                break;
            }
            case ControlId::PlanCViewportBtn: {
                const auto col = drawToolBtnBg(z);
                const float cx = (z.rect.left + z.rect.right) * 0.5f;
                const float cy = (z.rect.top + z.rect.bottom) * 0.5f;
                DrawSvgIcon(dc, geoViewport_.Get(), D2D1::RectF(cx - 8.0f, cy - 8.0f, cx + 8.0f, cy + 8.0f), 20.0f, col, 0.4f);
                if (state_.viewportMode != LiveExpandMode::Fill) {
                    if (auto* mb = Brush(dc, pal.accentBright)) {
                        dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - 3.0f, z.rect.bottom - 5.0f, cx + 3.0f, z.rect.bottom - 3.0f), 1.0f, 1.0f), mb);
                    }
                }
                break;
            }
            case ControlId::PlanCPhotoBtn: {
                const auto col = drawToolBtnBg(z);
                const float cx = (z.rect.left + z.rect.right) * 0.5f;
                const float cy = (z.rect.top + z.rect.bottom) * 0.5f;
                DrawSvgIcon(dc, geoPhoto_.Get(), D2D1::RectF(cx - 8.0f, cy - 8.0f, cx + 8.0f, cy + 8.0f), 20.0f, col, 0.4f);
                // Divider-16 before close button
                const float dx = z.rect.right + 2.0f + 6.0f;
                if (auto* div = Brush(dc, RgbaColor(255, 255, 255, 0.125f))) {
                    dc->FillRectangle(D2D1::RectF(dx, cCenterY - 8.0f, dx + 1.0f, cCenterY + 8.0f), div);
                }
                break;
            }
            case ControlId::PlanCCloseBtn: {
                const auto col = drawToolBtnBg(z);
                const float cx = (z.rect.left + z.rect.right) * 0.5f;
                const float cy = (z.rect.top + z.rect.bottom) * 0.5f;
                DrawSvgIcon(dc, geoCloseC_.Get(), D2D1::RectF(cx - 8.0f, cy - 8.0f, cx + 8.0f, cy + 8.0f), 20.0f, col, 0.4f);
                break;
            }
            default:
                break;
            }
        }
        DrawNowPlayingCompact(dc, planCNowPlayingRect_, 1.0f);
    } else {
        // Inline tool subview
        std::wstring title;
        switch (cActiveTool_) {
        case LiveTool::Viewport: title = str.toolViewport; break;
        case LiveTool::Effect: title = str.toolEffect; break;
        case LiveTool::Supersampling: title = str.toolSupersampling; break;
        case LiveTool::Step: title = str.toolStep; break;
        case LiveTool::Photo: title = str.toolPhoto; break;
        default: break;
        }
        const float titleLeft = planCBarRect_.left + 14.0f;
        const float titleW = D2dUI::MeasureWidth(dwrite_, fmtYaHei12Semi_.Get(), title);
        if (auto* tb = Brush(dc, RgbaColor(255, 255, 255, 0.90f))) {
            dc->DrawText(title.c_str(), static_cast<UINT32>(title.size()), fmtYaHei12Semi_.Get(),
                D2D1::RectF(titleLeft, cCenterY - 10.0f, titleLeft + titleW + 4.0f, cCenterY + 10.0f), tb);
        }

        if (cActiveTool_ == LiveTool::Step) {
            const float d1x = titleLeft + titleW + 10.0f;
            if (auto* div = Brush(dc, RgbaColor(255, 255, 255, 0.078f))) {
                dc->FillRectangle(D2D1::RectF(d1x, cCenterY - 6.0f, d1x + 1.0f, cCenterY + 6.0f), div);
            }
            if (!chipTroughRects_.empty()) {
                DrawChipTroughAndRows(dc, chipTroughRects_[0], ChipGroup::StepPreset, state_.seekStep, pal);
                const float d2x = chipTroughRects_[0].right + 8.0f;
                if (auto* div = Brush(dc, RgbaColor(255, 255, 255, 0.078f))) {
                    dc->FillRectangle(D2D1::RectF(d2x, cCenterY - 6.0f, d2x + 1.0f, cCenterY + 6.0f), div);
                }
            }
            DrawStepStepper(dc, planCStepStepperRect_, true, pal, 1.0f);
        } else if (cActiveTool_ == LiveTool::Viewport && !chipTroughRects_.empty()) {
            DrawChipTroughAndRows(dc, chipTroughRects_[0], ChipGroup::Viewport, static_cast<double>(state_.viewportMode), pal);
        } else if (cActiveTool_ == LiveTool::Effect && !chipTroughRects_.empty()) {
            DrawChipTroughAndRows(dc, chipTroughRects_[0], ChipGroup::Effect, static_cast<double>(state_.sweatLevel), pal);
            const std::wstring desc = [&] {
                switch (state_.sweatLevel) {
                case LiveSweatRemove::SuppressFace: return str.effectFace;
                case LiveSweatRemove::Full: return str.effectParticles;
                case LiveSweatRemove::Off: return str.effectOriginal;
                }
                return str.effectOriginal;
            }();
            if (auto* db = Brush(dc, RgbaColor(255, 255, 255, 0.533f))) {
                dc->DrawText(desc.c_str(), static_cast<UINT32>(desc.size()), fmtYaHei11_.Get(),
                    D2D1::RectF(chipTroughRects_[0].right + 10.0f, cCenterY - 10.0f, planCBarRect_.right - 40.0f, cCenterY + 10.0f), db);
            }
        } else if (cActiveTool_ == LiveTool::Supersampling && !chipTroughRects_.empty()) {
            DrawChipTroughAndRows(dc, chipTroughRects_[0], ChipGroup::Supersampling, state_.supersample, pal);
            DrawSSInput(dc, planCSSInputRect_, true, pal, 1.0f);
            const std::wstring resText = str.supersampleOutputPrefix + FormatOutputResolution(state_.supersample);
            if (auto* rb = Brush(dc, RgbaColor(255, 255, 255, 0.533f))) {
                dc->DrawText(resText.c_str(), static_cast<UINT32>(resText.size()), fmtUI11_.Get(),
                    D2D1::RectF(planCSSInputRect_.right + 10.0f, cCenterY - 10.0f, planCBarRect_.right - 40.0f, cCenterY + 10.0f), rb);
            }
        } else if (cActiveTool_ == LiveTool::Photo && chipTroughRects_.size() >= 3) {
            auto drawPhotoSeg = [&](size_t idx, const std::wstring& lbl, ChipGroup grp, double val, bool drawDivBefore) {
                const auto& tr = chipTroughRects_[idx];
                const float lw = D2dUI::MeasureWidth(dwrite_, fmtYaHei11_.Get(), lbl);
                if (drawDivBefore) {
                    const float dx = tr.left - lw - 4.0f - 7.0f;
                    if (auto* div = Brush(dc, RgbaColor(255, 255, 255, 0.078f))) {
                        dc->FillRectangle(D2D1::RectF(dx, cCenterY - 6.0f, dx + 1.0f, cCenterY + 6.0f), div);
                    }
                }
                if (auto* lb = Brush(dc, RgbaColor(255, 255, 255, 0.533f))) {
                    dc->DrawText(lbl.c_str(), static_cast<UINT32>(lbl.size()), fmtYaHei11_.Get(),
                        D2D1::RectF(tr.left - lw - 4.0f, cCenterY - 10.0f, tr.left, cCenterY + 10.0f), lb);
                }
                DrawChipTroughAndRows(dc, tr, grp, val, pal);
            };
            drawPhotoSeg(0, str.photoAspect, ChipGroup::PhotoAspect, state_.photoRatio, false);
            drawPhotoSeg(1, str.photoCrop, ChipGroup::PhotoCrop, state_.photoFitMode, true);
            drawPhotoSeg(2, str.photoQuality, ChipGroup::PhotoResolution, state_.photoMaxRes, true);
        }

        for (const auto& z : hitZones_) {
            if (z.id == ControlId::PlanCCollapseBtn) {
                const auto col = drawToolBtnBg(z);
                const float cx = (z.rect.left + z.rect.right) * 0.5f;
                const float cy = (z.rect.top + z.rect.bottom) * 0.5f;
                DrawSvgIcon(dc, geoChevronRight_.Get(), D2D1::RectF(cx - 8.0f, cy - 8.0f, cx + 8.0f, cy + 8.0f), 20.0f, col, 0.4f);
            }
        }
    }

    // Corner scheme grip
    for (const auto& z : hitZones_) {
        if (z.id == ControlId::SchemeGrip) {
            DrawSchemeGrip(dc, z.rect, pal);
        }
    }

    if (layerPushed) {
        dc->PopLayer();
    }
}

// ==================== Hit-Testing & Input ====================

const LiveBarView::HitZone* LiveBarView::HitTest(D2D1_POINT_2F pt) const {
    for (const auto& z : hitZones_) {
        if (D2dUI::ContainsPt(z.rect, pt)) {
            return &z;
        }
    }
    return nullptr;
}

void LiveBarView::ShowTooltipForZone(const HitZone* zone) {
    if (!zone || zone->suppressTooltip || zone->tooltip.empty()) {
        tooltip_.Hide();
        return;
    }
    tooltip_.Show(zone->tooltip, zone->rect, kCanvasRootWidth, zone->tooltipBottom);
}

void LiveBarView::HideTooltip() {
    tooltip_.Hide();
}

void LiveBarView::UpdateHover(D2D1_POINT_2F pt) {
    const HitZone* zone = HitTest(pt);
    const ControlId nextId = zone ? zone->id : ControlId::None;
    const int nextChip = zone ? zone->chipIndex : -1;

    const bool nextMainSeekHov = (nextId == ControlId::PlanASeekBar || nextId == ControlId::PlanCSeekBar);
    const bool nextSSSeekHov = (nextId == ControlId::SSSlider);
    const bool nextCHov = (state_.style == LiveHudStyle::Compact && D2dUI::ContainsPt(planCBarRect_, pt));

    bool changed = false;
    if (hoverId_ != nextId || hoverChipIndex_ != nextChip) {
        hoverId_ = nextId;
        hoverChipIndex_ = nextChip;
        changed = true;
    }
    if (mainSeekBar_.hovered != nextMainSeekHov) {
        mainSeekBar_.hovered = nextMainSeekHov;
        changed = true;
    }
    if (ssSeekBar_.hovered != nextSSSeekHov) {
        ssSeekBar_.hovered = nextSSSeekHov;
        changed = true;
    }
    if (cHovered_ != nextCHov) {
        cHovered_ = nextCHov;
        if (cHovered_) WakePlanC();
        changed = true;
    }
    if (cHovered_ && state_.style == LiveHudStyle::Compact) {
        WakePlanC();
    }

    ShowTooltipForZone(zone);
    if (changed) RequestRender();
}

double LiveBarView::SeekBarValueFromX(const SeekBarAnim& sb, float xDip, double maxVal) const {
    const float w = std::max(1.0f, sb.rect.right - sb.rect.left);
    const float r = std::clamp((xDip - sb.rect.left) / w, 0.0f, 1.0f);
    return static_cast<double>(r) * std::max(0.0, maxVal);
}

void LiveBarView::SyncInputTextsFromState() {
    if (!stepEdit_.focused) {
        stepEdit_.text = FormatStepValue(state_.seekStep);
    }
    if (!ssEdit_.focused) {
        ssEdit_.text = FormatRatioValue(state_.supersample);
    }
}

void LiveBarView::FocusInput(bool isStepInput) {
    const bool wasEditing = IsEditingText();
    BlurInputs(true, false);
    auto& edit = isStepInput ? stepEdit_ : ssEdit_;
    const std::wstring initial = isStepInput
        ? FormatStepValue(state_.seekStep)
        : FormatRatioValue(state_.supersample);
    edit.BeginFocus(initial);
    if (!wasEditing && callbacks_.onInputFocus) callbacks_.onInputFocus(true);
    RequestRender();
}

void LiveBarView::BlurInputs(bool commit, bool notifyFocusLoss) {
    const bool wasFocused = stepEdit_.focused || ssEdit_.focused;
    if (!wasFocused) return;

    if (stepEdit_.focused) {
        if (commit) {
            CommitStepInputText(true);
        }
        stepEdit_.Blur(FormatStepValue(state_.seekStep));
    }
    if (ssEdit_.focused) {
        if (commit) {
            CommitSSInput(false);
        }
        ssEdit_.Blur(FormatRatioValue(state_.supersample));
    }
    if (notifyFocusLoss && callbacks_.onInputFocus) callbacks_.onInputFocus(false);
    RequestRender();
}

void LiveBarView::CommitStepInputText(bool clamp) {
    if (stepEdit_.text.empty()) return;
    wchar_t* endPtr = nullptr;
    const double num = std::wcstod(stepEdit_.text.c_str(), &endPtr);
    if (endPtr != stepEdit_.text.c_str() && *endPtr == L'\0' && std::isfinite(num)) {
        if (!clamp && (num < 0.01 || num > 99.0)) return;
        const float clamped = std::clamp(static_cast<float>(num), 0.01f, 99.0f);
        const float rounded = std::round(clamped * 100.0f) / 100.0f;
        state_.seekStep = rounded;
        layoutDirty_ = true;
        if (callbacks_.onSetSeekStep) callbacks_.onSetSeekStep(rounded);
    }
}

void LiveBarView::CommitSSInput(bool keepText) {
    if (!ssEdit_.text.empty()) {
        wchar_t* endPtr = nullptr;
        const double num = std::wcstod(ssEdit_.text.c_str(), &endPtr);
        if (endPtr != ssEdit_.text.c_str() && *endPtr == L'\0' && std::isfinite(num)) {
            const float clamped = std::round(std::clamp(static_cast<float>(num), 1.0f, 16.0f) * 100.0f) / 100.0f;
            state_.supersample = clamped;
            layoutDirty_ = true;
            if (callbacks_.onSetSupersample) callbacks_.onSetSupersample(clamped);
        }
    }
    if (!keepText) {
        ssEdit_.text = FormatRatioValue(state_.supersample);
    }
}

bool LiveBarView::HandleInputKeyDown(WPARAM vk) {
    auto* inp = stepEdit_.focused ? &stepEdit_ : (ssEdit_.focused ? &ssEdit_ : nullptr);
    if (!inp) return false;

    if (vk == VK_RETURN) {
        BlurInputs(true);
        return true;
    }
    if (vk == VK_ESCAPE) {
        BlurInputs(false);
        return true;
    }

    const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    bool textChanged = false;
    if (inp->HandleNavigationKey(vk, ctrl, textChanged)) {
        if (textChanged && stepEdit_.focused) {
            CommitStepInputText(false);
        }
        RequestRender();
        return true;
    }
    return true;
}

bool LiveBarView::HandleInputChar(wchar_t ch) {
    auto* inp = stepEdit_.focused ? &stepEdit_ : (ssEdit_.focused ? &ssEdit_ : nullptr);
    if (!inp) return false;

    const bool isDigit = (ch >= L'0' && ch <= L'9');
    const bool isDot = (ch == L'.');
    if (!isDigit && !isDot) {
        return ch >= 0x20;
    }

    inp->DeleteSelection();
    if (isDot && inp->text.find(L'.') != std::wstring::npos) {
        return true;
    }
    if (inp->text.size() < 5) {
        inp->text.insert(inp->caret, 1, ch);
        ++inp->caret;
        inp->blinkOrigin = std::chrono::steady_clock::now();
        if (stepEdit_.focused) CommitStepInputText(false);
        RequestRender();
    }
    return true;
}

bool LiveBarView::HandleInput(HWND, UINT msg, WPARAM wParam, LPARAM, D2D1_POINT_2F ptDip) {
    if (msg == WM_MOUSEMOVE) {
        if (mainSeekBar_.dragging) {
            const double nextTime = SeekBarValueFromX(mainSeekBar_, ptDip.x, state_.duration);
            if (std::abs(nextTime - seekPreviewTime_) > 0.001) {
                seekPreviewTime_ = nextTime;
                RequestRender();
            }
            return true;
        }
        if (ssDragging_) {
            const float pos = static_cast<float>(SeekBarValueFromX(ssSeekBar_, ptDip.x, 7.0));
            const float nextSS = 1.0f + std::round(pos / 0.25f) * 0.25f;
            if (std::abs(nextSS - state_.supersample) > 0.001f) {
                state_.supersample = nextSS;
                if (!ssEdit_.focused) ssEdit_.text = FormatRatioValue(state_.supersample);
                RequestRender();
            }
            return true;
        }
        if (pendingBarDrag_) {
            const float dist = std::hypot(ptDip.x - dragDownPt_.x, ptDip.y - dragDownPt_.y);
            if (dist >= 3.0f) {
                pendingBarDrag_ = false;
                if (callbacks_.onDragStart) callbacks_.onDragStart();
            }
            return true;
        }
        UpdateHover(ptDip);
        return true;
    }

    if (msg == WM_MOUSELEAVE) {
        hoverId_ = ControlId::None;
        hoverChipIndex_ = -1;
        mainSeekBar_.hovered = false;
        ssSeekBar_.hovered = false;
        if (cHovered_) {
            cHovered_ = false;
            cLastWakeTime_ = std::chrono::steady_clock::now();
        }
        HideTooltip();
        RequestRender();
        return true;
    }

    if (msg == WM_CAPTURECHANGED) {
        pendingBarDrag_ = false;
        if (mainSeekBar_.dragging) {
            mainSeekBar_.dragging = false;
            isSeeking_ = false;
        }
        if (ssDragging_) {
            ssDragging_ = false;
            ssSeekBar_.dragging = false;
        }
        pressedId_ = ControlId::None;
        pressedChipIndex_ = -1;
        RequestRender();
        return true;
    }

    if (msg == WM_LBUTTONDOWN) {
        const HitZone* zone = HitTest(ptDip);

        // Plan A flyout outside click dismissal
        if (state_.style == LiveHudStyle::Capsule) {
            const bool insideTool = zone && (
                zone->id == ControlId::PlanAFXBtn || zone->id == ControlId::PlanAStepBtn ||
                zone->id == ControlId::PlanAViewportBtn || zone->id == ControlId::PlanASSBtn ||
                zone->id == ControlId::PlanAPhotoBtn || zone->id == ControlId::FXFlyout ||
                zone->id == ControlId::FXPinBtn || zone->id == ControlId::StepFlyout ||
                zone->id == ControlId::StepPinBtn || zone->id == ControlId::SharedFlyout ||
                zone->id == ControlId::SSSlider || zone->id == ControlId::SSInputBox ||
                zone->id == ControlId::StepMinusBtn || zone->id == ControlId::StepPlusBtn ||
                zone->id == ControlId::StepInputBox || zone->id == ControlId::OptionChip);
            if (!insideTool) {
                HideLiveTools();
            }
        }

        if (!zone || (zone->id != ControlId::StepInputBox && zone->id != ControlId::SSInputBox)) {
            BlurInputs(true);
        }

        if (!zone) return false;

        if (zone->id == ControlId::PlanASeekBar || zone->id == ControlId::PlanCSeekBar) {
            isSeeking_ = true;
            mainSeekBar_.dragging = true;
            seekPreviewTime_ = SeekBarValueFromX(mainSeekBar_, ptDip.x, state_.duration);
            if (state_.style == LiveHudStyle::Capsule) HideLiveTools();
            else WakePlanC();
            RequestRender();
            return true;
        }

        if (zone->id == ControlId::SSSlider) {
            ssDragging_ = true;
            ssSeekBar_.dragging = true;
            const float pos = static_cast<float>(SeekBarValueFromX(ssSeekBar_, ptDip.x, 7.0));
            const float snapped = std::round(pos / 0.25f) * 0.25f;
            state_.supersample = 1.0f + snapped;
            if (!ssEdit_.focused) ssEdit_.text = FormatRatioValue(state_.supersample);
            RequestRender();
            return true;
        }

        if (zone->id == ControlId::StepInputBox) {
            FocusInput(true);
            return true;
        }
        if (zone->id == ControlId::SSInputBox) {
            FocusInput(false);
            return true;
        }

        if (zone->id == ControlId::PlanABar || zone->id == ControlId::PlanCBar ||
            zone->id == ControlId::FXFlyout || zone->id == ControlId::StepFlyout ||
            zone->id == ControlId::SharedFlyout) {
            if (zone->id == ControlId::PlanABar || zone->id == ControlId::PlanCBar) {
                const auto now = std::chrono::steady_clock::now();
                const float dt = D2dUI::ElapsedMs(lastBlankTapTime_, now);
                const float dist = std::hypot(ptDip.x - lastBlankTapPt_.x, ptDip.y - lastBlankTapPt_.y);
                if (dt > 0.0f && dt < 340.0f && dist < 6.0f) {
                    lastBlankTapTime_ = {};
                    if (callbacks_.onReanchor) callbacks_.onReanchor();
                    return true;
                }
                lastBlankTapTime_ = now;
                lastBlankTapPt_ = ptDip;
                pendingBarDrag_ = true;
                dragDownPt_ = ptDip;
            }
            return true;
        }

        pressedId_ = zone->id;
        pressedChipIndex_ = zone->chipIndex;
        RequestRender();
        return true;
    }

    if (msg == WM_LBUTTONUP) {
        pendingBarDrag_ = false;
        if (mainSeekBar_.dragging) {
            const double finalVal = SeekBarValueFromX(mainSeekBar_, ptDip.x, state_.duration);
            mainSeekBar_.dragging = false;
            isSeeking_ = false;
            state_.currentTime = finalVal;
            if (callbacks_.onSeek) callbacks_.onSeek(finalVal);
            RequestRender();
            return true;
        }
        if (ssDragging_) {
            const float pos = static_cast<float>(SeekBarValueFromX(ssSeekBar_, ptDip.x, 7.0));
            const float snapped = std::round(pos / 0.25f) * 0.25f;
            ssDragging_ = false;
            ssSeekBar_.dragging = false;
            state_.supersample = 1.0f + snapped;
            if (!ssEdit_.focused) ssEdit_.text = FormatRatioValue(state_.supersample);
            if (callbacks_.onSetSupersample) callbacks_.onSetSupersample(state_.supersample);
            RequestRender();
            return true;
        }

        const ControlId clickedId = pressedId_;
        const int clickedChip = pressedChipIndex_;
        pressedId_ = ControlId::None;
        pressedChipIndex_ = -1;

        const HitZone* zone = HitTest(ptDip);
        if (zone && zone->id == clickedId && zone->chipIndex == clickedChip) {
            switch (clickedId) {
            case ControlId::PlanAPlayBtn:
            case ControlId::PlanCPlayBtn:
                state_.playing = !state_.playing;
                playMorphSpring_.AnimateTo(state_.playing ? 1.0 : 0.0);
                if (callbacks_.onPlayPause) callbacks_.onPlayPause(state_.playing);
                break;
            case ControlId::PlanARewindBtn:
            case ControlId::PlanCRewindBtn:
                if (callbacks_.onSkipBy) callbacks_.onSkipBy(-state_.seekStep);
                break;
            case ControlId::PlanAForwardBtn:
            case ControlId::PlanCForwardBtn:
                if (callbacks_.onSkipBy) callbacks_.onSkipBy(state_.seekStep);
                break;
            case ControlId::PlanAFXBtn:
            case ControlId::PlanCFXBtn:
                ToggleLiveTool(LiveTool::Effect);
                break;
            case ControlId::PlanAStepBtn:
            case ControlId::PlanCStepBtn:
                ToggleLiveTool(LiveTool::Step);
                break;
            case ControlId::PlanASSBtn:
            case ControlId::PlanCSSBtn:
                ToggleLiveTool(LiveTool::Supersampling);
                break;
            case ControlId::PlanAViewportBtn:
            case ControlId::PlanCViewportBtn:
                ToggleLiveTool(LiveTool::Viewport);
                break;
            case ControlId::PlanAPhotoBtn:
            case ControlId::PlanCPhotoBtn:
                ToggleLiveTool(LiveTool::Photo);
                break;
            case ControlId::PlanACloseBtn:
            case ControlId::PlanCCloseBtn:
                HideTooltip();
                if (callbacks_.onClose) callbacks_.onClose();
                break;
            case ControlId::PlanCCollapseBtn:
                ClosePlanCTool();
                break;
            case ControlId::SchemeGrip: {
                ViewState next = state_;
                next.style = (state_.style == LiveHudStyle::Capsule) ? LiveHudStyle::Compact : LiveHudStyle::Capsule;
                SetState(next);
                if (callbacks_.onSetStyle) callbacks_.onSetStyle(state_.style);
                break;
            }
            case ControlId::FXPinBtn:
                isEffectPinned_ = !isEffectPinned_;
                UpdateHover(ptDip);
                break;
            case ControlId::StepPinBtn:
                isStepPinned_ = !isStepPinned_;
                UpdateHover(ptDip);
                break;
            case ControlId::StepMinusBtn:
            case ControlId::StepPlusBtn: {
                const bool inc = (clickedId == ControlId::StepPlusBtn);
                const float next = std::clamp(GetNextStepValue(state_.seekStep, inc), 0.01f, 99.0f);
                state_.seekStep = next;
                if (!stepEdit_.focused) stepEdit_.text = FormatStepValue(next);
                layoutDirty_ = true;
                if (callbacks_.onSetSeekStep) callbacks_.onSetSeekStep(next);
                break;
            }
            case ControlId::OptionChip:
                if (clickedChip >= 0 && clickedChip < static_cast<int>(chips_.size())) {
                    const auto& c = chips_[clickedChip];
                    switch (c.group) {
                    case ChipGroup::Viewport:
                        state_.viewportMode = static_cast<LiveExpandMode>(static_cast<int>(c.value));
                        if (callbacks_.onSetViewportMode) callbacks_.onSetViewportMode(state_.viewportMode);
                        break;
                    case ChipGroup::Effect:
                        state_.sweatLevel = static_cast<LiveSweatRemove>(static_cast<int>(c.value));
                        if (callbacks_.onSetSweatLevel) callbacks_.onSetSweatLevel(state_.sweatLevel);
                        break;
                    case ChipGroup::Supersampling:
                        state_.supersample = static_cast<float>(c.value);
                        if (!ssEdit_.focused) ssEdit_.text = FormatRatioValue(state_.supersample);
                        layoutDirty_ = true;
                        if (callbacks_.onSetSupersample) callbacks_.onSetSupersample(state_.supersample);
                        break;
                    case ChipGroup::StepPreset:
                        state_.seekStep = static_cast<float>(c.value);
                        if (!stepEdit_.focused) stepEdit_.text = FormatStepValue(state_.seekStep);
                        layoutDirty_ = true;
                        if (callbacks_.onSetSeekStep) callbacks_.onSetSeekStep(state_.seekStep);
                        break;
                    case ChipGroup::PhotoAspect:
                        state_.photoRatio = static_cast<int>(c.value);
                        if (callbacks_.onSetPhotoConfig) callbacks_.onSetPhotoConfig(state_.photoRatio, state_.photoFitMode, state_.photoMaxRes);
                        break;
                    case ChipGroup::PhotoCrop:
                        state_.photoFitMode = static_cast<int>(c.value);
                        if (callbacks_.onSetPhotoConfig) callbacks_.onSetPhotoConfig(state_.photoRatio, state_.photoFitMode, state_.photoMaxRes);
                        break;
                    case ChipGroup::PhotoResolution:
                        state_.photoMaxRes = static_cast<int>(c.value);
                        if (callbacks_.onSetPhotoConfig) callbacks_.onSetPhotoConfig(state_.photoRatio, state_.photoFitMode, state_.photoMaxRes);
                        break;
                    default:
                        break;
                    }
                }
                break;
            default:
                break;
            }
        }
        RequestRender();
        return true;
    }

    if (msg == WM_KEYDOWN) {
        if (IsEditingText()) {
            return HandleInputKeyDown(wParam);
        }
        if (wParam == VK_SPACE) {
            state_.playing = !state_.playing;
            playMorphSpring_.AnimateTo(state_.playing ? 1.0 : 0.0);
            if (callbacks_.onPlayPause) callbacks_.onPlayPause(state_.playing);
            RequestRender();
            return true;
        }
        if (wParam == VK_ESCAPE) {
            if (state_.style == LiveHudStyle::Compact) {
                if (cActiveTool_ != LiveTool::None) {
                    ClosePlanCTool();
                    return true;
                }
            } else if (isEffectOpen_ || isStepOpen_ || sharedTool_ != LiveTool::None) {
                HideLiveTools();
                return true;
            }
        }
        return false;
    }

    if (msg == WM_CHAR) {
        if (IsEditingText()) {
            return HandleInputChar(static_cast<wchar_t>(wParam));
        }
        return false;
    }

    return false;
}

void LiveBarView::CollectHitRects(std::vector<D2D1_RECT_F>& outHitRects) const {
    outHitRects.clear();

    if (state_.style == LiveHudStyle::Compact) {
        outHitRects.push_back(planCBarRect_);
    } else {
        outHitRects.push_back(planABarRect_);
        for (int i = 0; i < 3; ++i) {
            if (!flyouts_[i].open) continue;
            float fw = 0.0f, fh = 0.0f, dummyA = 0.0f;
            ComputeFlyoutMetrics(i, fw, fh, dummyA);
            if (fw > 0.0f && fh > 0.0f) {
                const float bottomY = kCanvasRootHeight - flyouts_[i].bottom;
                outHitRects.push_back(D2D1::RectF(flyouts_[i].left, bottomY - fh, flyouts_[i].left + fw, bottomY));
            }
        }
    }
}

} // namespace LiveBarUI
