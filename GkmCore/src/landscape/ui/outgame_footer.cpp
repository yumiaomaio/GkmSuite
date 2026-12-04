/**
 * @file outgame_footer.cpp
 * @brief OutGame footer button repositioning and scaling in landscape orientation.
 *
 * Key Mechanisms:
 * - Inward Pull & Rescaling: Gathers the split left/right footer button groups toward the screen
 *   center and applies user-configured scale in landscape to avoid oversized wide-screen spread,
 *   including ultrawide `UIContentArea` width compensation beyond 16:9.
 * - Pixel-to-Canvas Unit Conversion: Converts configured pixel offsets using the active Canvas
 *   `scaleFactor` (falling back to the 1440p baseline `0.75f` before layout is ready).
 * - Reactive Application: Updates positions on SetMode, OrientChanged, and ConfigChanged,
 *   resolving `MenuButtonRoot` by name instead of child index and pruning stale views.
 */

#include "il2cpp/api.hpp"
#include "il2cpp/unity/object.hpp"
#include "il2cpp/unity/transform.hpp"
#include "core/hook_registry.hpp"
#include "core/util/log.hpp"
#include "core/config/footer.hpp"
#include "core/hook_engine.hpp"
#include "state/state_core.hpp"

#include <algorithm>
#include <string_view>
#include <unordered_set>
#include <windows.h>

using unity::Rect;
using unity::Vector2;
using unity::Vector3;

namespace {

// ==================== Constants & Types ====================
constexpr bool kLog = true;
constexpr float kDefaultCanvasScaleFactor = 0.75f;
constexpr float kReferenceLandscapeAspect = 16.0f / 9.0f;
constexpr float kFooterBaselineX = 40.0f;
constexpr float kMenuBaselineX = -100.0f;
constexpr float kBaselineY = 100.0f;
constexpr float kGatherLeftUnits = 480.0f;
constexpr float kGatherRightUnits = 420.0f;

// ==================== IL2CPP Metadata Reflection ====================
il2cpp::AutoClass _clsOGFooterPresenter{"OutGameFooterPresenter", "Campus.OutGame", "Assembly-CSharp"};
il2cpp::AutoClass _clsOGFooterView{"OutGameFooterView", "Campus.OutGame", "Assembly-CSharp"};
il2cpp::AutoClass _clsCanvas{"Canvas", "UnityEngine", "UnityEngine.UIModule"};

using Vec2Set_t = void (*)(void* self, Vector2 value, const MethodInfo* method);
using RectGetInjected_t = void (*)(void* nativeRectTransform, Rect* outRect, const MethodInfo* method);
using GetComponent_t = void* (*)(void* self, void* systemType, const MethodInfo* method);
using CanvasGetFloat_t = float (*)(void* self, const MethodInfo* method);

il2cpp::AutoMethod<Vec2Set_t> _fnSetAnchoredPos{
    &unity::classes::RectTransform, "set_anchoredPosition", {"UnityEngine.Vector2"}
};
il2cpp::AutoMethod<RectGetInjected_t> _fnGetRectInjected{
    &unity::classes::RectTransform, "get_rect_Injected", {"System.IntPtr", "UnityEngine.Rect&"}
};
il2cpp::AutoMethod<GetComponent_t> _fnGetComponent{&unity::classes::GameObject, "GetComponent", {"System.Type"}};
il2cpp::AutoMethod<CanvasGetFloat_t> _fnCanvasGetScaleFactor{&_clsCanvas, "get_scaleFactor", 0};

il2cpp::AutoField _offView{&_clsOGFooterPresenter, "_view"};
il2cpp::AutoField _offFooterRoot{&_clsOGFooterView, "_footerRoot"};
il2cpp::AutoField _offGlobalMenuButton{&_clsOGFooterView, "_globalMenuButton"};

// ==================== Hook Declarations & Orig ====================
void OutGameFooterPresenter_SetMode_Hook(void* self, int mode, const MethodInfo* method);
decltype(&OutGameFooterPresenter_SetMode_Hook) OutGameFooterPresenter_SetMode_Orig = nullptr;

// ==================== Auto Registration ====================
AutoHookMethod _regSetMode{
    &_clsOGFooterPresenter, "SetMode", 1,
    OutGameFooterPresenter_SetMode_Hook, &OutGameFooterPresenter_SetMode_Orig
};

// ==================== Implementation & Slices ====================

// -------------------- Footer Layout & Anchoring --------------------

bool IsLandscape() {
    return State::GetOrient() == State::O_LANDSCAPE;
}

// Views modified for landscape; portrait only restores views we touched.
std::unordered_set<void*> landscapeAppliedViews;

void* FindChild(void* parentTransform, std::wstring_view name) {
    if (!unity::GetNativePtr(parentTransform)) return nullptr;
    const int count = unity::GetChildCount(parentTransform);
    for (int i = 0; i < count; ++i) {
        void* child = unity::GetChild(parentTransform, i);
        if (child && unity::GetName(child) == name) return child;
    }
    return nullptr;
}

void* ResolveMenuButtonRoot(void* view, void* contentArea) {
    if (void* menuRoot = FindChild(contentArea, L"MenuButtonRoot"); unity::GetNativePtr(menuRoot)) {
        return menuRoot;
    }
    if (void* globalMenuBtn = _offGlobalMenuButton.Ref(view)) {
        void* btnTransform = unity::GetComponentTransform(globalMenuBtn);
        void* parent = unity::GetParent(btnTransform);
        if (unity::GetNativePtr(parent)) return parent;
    }
    return nullptr;
}

float ReadContentAreaScaleFactor(void* contentArea) {
    void* canvasTransform = unity::GetParent(contentArea);
    void* canvasGo = unity::GetNativePtr(canvasTransform) ? unity::GetGameObject(canvasTransform) : nullptr;
    if (!unity::GetNativePtr(canvasGo) || !_clsCanvas.klass) return kDefaultCanvasScaleFactor;

    void* canvasType = il2cpp::GetTypeObject(_clsCanvas.klass);
    void* canvas = canvasType ? _fnGetComponent(canvasGo, canvasType, nullptr) : nullptr;
    if (!unity::GetNativePtr(canvas)) return kDefaultCanvasScaleFactor;

    const float sf = _fnCanvasGetScaleFactor(canvas, nullptr);
    return sf > 0.1f ? sf : kDefaultCanvasScaleFactor;
}

float ComputeUltrawideExtraHalfWidth(void* contentArea) {
    void* nativeArea = unity::GetNativePtr(contentArea);
    if (!nativeArea) return 0.0f;

    Rect rect{};
    _fnGetRectInjected(nativeArea, &rect, nullptr);
    if (rect.height <= 0.0f) return 0.0f;

    const float baseline16x9Width = rect.height * kReferenceLandscapeAspect;
    return std::max(0.0f, (rect.width - baseline16x9Width) * 0.5f);
}

void ApplyGroupLayout(
    void* rootTransform, const wchar_t* tag, bool landscape, const Vector2& landscapePos, const Vector2& portraitPos,
    float scale
) {
    void* native = unity::GetNativePtr(rootTransform);
    if (!native) return;

    if (landscape) {
        _fnSetAnchoredPos(rootTransform, landscapePos, nullptr);
        Vector3 newScale{scale, scale, 1.0f};
        unity::SetLocalScale(native, &newScale);
        log_write<kLog && kVerboseLog>(
            L"[footer] {} landscape: pos->({:.1f},{:.1f}) scale->({:.2f},{:.2f})\n", tag, landscapePos.x,
            landscapePos.y, newScale.x, newScale.y
        );
        return;
    }

    _fnSetAnchoredPos(rootTransform, portraitPos, nullptr);
    Vector3 neutralScale{1.0f, 1.0f, 1.0f};
    unity::SetLocalScale(native, &neutralScale);
    log_write<kLog && kVerboseLog>(
        L"[footer] {} portrait: restored baseline ({:.1f},{:.1f})\n", tag, portraitPos.x, portraitPos.y
    );
}

void ApplyFooterLayout(void* view) {
    void* nativeView = unity::GetNativePtr(view);
    if (!nativeView) return;

    using Config::footer;
    const bool applyLandscape = IsLandscape() && footer.enabled;
    if (!applyLandscape && !landscapeAppliedViews.contains(nativeView)) return;

    void* footerRoot = _offFooterRoot.Ref(view);
    void* footerRootTransform = unity::GetGameObjectTransform(footerRoot);
    if (!unity::GetNativePtr(footerRootTransform)) return;

    void* contentArea = unity::GetParent(footerRootTransform);
    const float toLogical = 1.0f / ReadContentAreaScaleFactor(contentArea);
    const float ultrawidePad =
        ComputeUltrawideExtraHalfWidth(contentArea) * std::clamp(footer.gather.value, 0.0f, 1.0f);
    const float gapLogical = footer.gap * toLogical;
    const float baseY = kBaselineY + footer.y * toLogical;

    ApplyGroupLayout(
        footerRootTransform, L"footerRoot", applyLandscape,
        {kFooterBaselineX + kGatherLeftUnits * footer.gather + ultrawidePad - gapLogical + footer.leftX * toLogical,
         baseY + footer.leftY * toLogical},
        {kFooterBaselineX, kBaselineY}, footer.scale * footer.leftScale
    );

    ApplyGroupLayout(
        ResolveMenuButtonRoot(view, contentArea), L"menuBtnRoot", applyLandscape,
        {kMenuBaselineX - kGatherRightUnits * footer.gather - ultrawidePad + gapLogical + footer.rightX * toLogical,
         baseY + footer.rightY * toLogical},
        {kMenuBaselineX, kBaselineY}, footer.scale * footer.rightScale
    );

    if (applyLandscape) {
        landscapeAppliedViews.insert(nativeView);
    } else {
        landscapeAppliedViews.erase(nativeView);
    }
}

// -------------------- Footer Hook & Subscriptions --------------------

// Campus.OutGame.OutGameFooterPresenter.SetMode
void OutGameFooterPresenter_SetMode_Hook(void* self, int mode, const MethodInfo* method) {
    OutGameFooterPresenter_SetMode_Orig(self, mode, method);
    if (void* view = _offView.Ref(self)) ApplyFooterLayout(view);
}

void ReapplyAllFooters() {
    std::unordered_set<void*> liveViews;
    for (auto* presenter : unity::FindAllObjects(&_clsOGFooterPresenter)) {
        if (!unity::GetNativePtr(presenter)) continue;
        if (void* view = _offView.Ref(presenter)) {
            if (void* nativeView = unity::GetNativePtr(view)) {
                liveViews.insert(nativeView);
            }
            ApplyFooterLayout(view);
        }
    }
    std::erase_if(landscapeAppliedViews, [&](void* tracked) { return !liveViews.contains(tracked); });
}

AutoInit _subOrient{[] { State::OrientChanged.subscribe([](State::Orient, State::Orient) { ReapplyAllFooters(); }); }};

AutoInit _initFooterButton{[] {
    Config::footer.Load();
    HookEngine::ConfigChanged.subscribe(ReapplyAllFooters);
}};

} // namespace
