/**
 * @file adv_horizontal.cpp
 * @brief Horizontal ADV aspect fitter override to fill non-16:9/21:9 widescreen displays.
 *
 * Key Mechanisms:
 * - ADVAspectFitter Bypass: Intercepts ADVAspectFitter.UpdateRect for horizontal engines (type 0)
 *   when screen aspect falls outside vanilla [16:9, 2.35] bounds, expanding RectTransform to full
 *   canvas while honoring SafeArea and firing OnUpdateAspect delegates.
 * - Hot-Switch Refresh: Re-runs UpdateRect on active horizontal fitters whenever Render::AdvLayoutSync
 *   notifies an expand toggle.
 */

#include "render/coordinator.hpp"
#include "state/lifecycle_state.hpp"
#include "core/config/main.hpp"
#include "core/hook_registry.hpp"
#include "core/util/log.hpp"
#include "il2cpp/unity/object.hpp"
#include "il2cpp/unity/rect_transform.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

using unity::Vector2;

namespace {

// ==================== Constants & Types ====================
constexpr bool kLog = true;
constexpr int32_t kHorizontalEngineType = 0;

using UpdateRectNoArgFn_t = void (*)(void* self, const MethodInfo* method);
using GetSafeAreaEnabledFn_t = bool (*)(void* self, const MethodInfo* method);
using ScreenIntFn_t = int (*)(const MethodInfo* method);
using ScreenSafeAreaFn_t = void (*)(unity::Rect* outRect, const MethodInfo* method);

// ==================== IL2CPP Metadata Reflection ====================
il2cpp::AutoClass _clsAdvAspectFitter{"ADVAspectFitter", "Campus.ADV", "ADV.Runtime"};
il2cpp::AutoClass _clsRectModifierBase{"RectTransformModifierBase", "Qua.UI", "quaunity-ui.Runtime"};
il2cpp::AutoClass _clsScreen{"Screen", "UnityEngine", "UnityEngine.CoreModule"};

il2cpp::AutoMethod<UpdateRectNoArgFn_t> _fnFitterUpdateRect{&_clsRectModifierBase, "UpdateRect", 0};
il2cpp::AutoMethod<GetSafeAreaEnabledFn_t> _fnFitterGetSafeAreaEnabled{&_clsAdvAspectFitter, "get_SafeAreaEnabled", 0};
il2cpp::AutoMethod<ScreenIntFn_t> _fnScreenWidth{&_clsScreen, "get_width", 0};
il2cpp::AutoMethod<ScreenIntFn_t> _fnScreenHeight{&_clsScreen, "get_height", 0};
il2cpp::AutoMethod<ScreenSafeAreaFn_t> _fnScreenSafeArea{&_clsScreen, "get_safeArea", 0};

il2cpp::AutoField _offFitterEngineType{&_clsAdvAspectFitter, "_engineType"};
il2cpp::AutoField _offFitterPosOffset{&_clsAdvAspectFitter, "_positionOffset"};
il2cpp::AutoField _offFitterOnUpdateAspect{&_clsAdvAspectFitter, "OnUpdateAspect"};

// ==================== Hook Declarations & Orig ====================
void ADVAspectFitter_UpdateRect_Hook(
    void* self, void* rectTransform, void* rootCanvasTransform, const MethodInfo* method
);
decltype(&ADVAspectFitter_UpdateRect_Hook) ADVAspectFitter_UpdateRect_Orig = nullptr;

// ==================== Auto Registration ====================
AutoHookMethod _regAdvAspectFitterUpdateRect{
    &_clsAdvAspectFitter,
    "UpdateRect",
    {"UnityEngine.RectTransform", "UnityEngine.RectTransform"},
    ADVAspectFitter_UpdateRect_Hook,
    &ADVAspectFitter_UpdateRect_Orig
};

// ==================== Implementation & Slices ====================

// -------------------- Horizontal ADV Fitter Override --------------------

// Raw IL2CPP MulticastDelegate/Delegate field offsets (x64): invoke_impl +0x18, method +0x28, m_target +0x40.
void InvokeOnUpdateAspect(void* fitter, Vector2 screenSize, Vector2 aspectRatio, bool isHorizontal) {
    void* del = _offFitterOnUpdateAspect.Ref(fitter);
    if (!del) return;
    auto* bytes = static_cast<std::byte*>(del);
    using InvokeFn = void (*)(void*, Vector2, Vector2, bool, const MethodInfo*);
    auto invokeImpl = *reinterpret_cast<InvokeFn*>(bytes + 0x18);
    auto* methodInfo = *reinterpret_cast<const MethodInfo**>(bytes + 0x28);
    void* target = *reinterpret_cast<void**>(bytes + 0x40);
    if (!invokeImpl) return;
    invokeImpl(target, screenSize, aspectRatio, isHorizontal, methodInfo);
}

void RefreshHorizontalAspectFitters() {
    for (void* fitter : unity::FindAllObjects(&_clsAdvAspectFitter, false)) {
        if (!unity::GetNativePtr(fitter)) continue;
        if (_offFitterEngineType.Read<int32_t>(fitter) != kHorizontalEngineType) continue;
        _fnFitterUpdateRect(fitter, nullptr);
    }
}

// Campus.ADV.ADVAspectFitter.UpdateRect
void ADVAspectFitter_UpdateRect_Hook(
    void* self, void* rectTransform, void* rootCanvasTransform, const MethodInfo* method
) {
    ADVAspectFitter_UpdateRect_Orig(self, rectTransform, rootCanvasTransform, method);

    if (!LifecycleState::IsHorizontalAdvActive() || LifecycleState::IsHorizontalVideoActive() ||
        LifecycleState::IsLiveActive()) {
        return;
    }
    if (!Config::AdvExpand) return;
    if (!self || !unity::GetNativePtr(rectTransform) || !unity::GetNativePtr(rootCanvasTransform)) return;
    if (_offFitterEngineType.Read<int32_t>(self) != kHorizontalEngineType) return;

    const int screenW = _fnScreenWidth(nullptr);
    const int screenH = _fnScreenHeight(nullptr);
    if (screenW <= 0 || screenH <= 0 || screenW < screenH) return;

    const float screenAspect = static_cast<float>(screenW) / static_cast<float>(screenH);
    if (screenAspect >= Render::kAspect16_9 - 0.001f && screenAspect <= Render::kAspect21_9 + 0.001f) return;

    const unity::Rect parentRect = unity::GetRect(rootCanvasTransform);
    if (parentRect.width <= 0.0f || parentRect.height <= 0.0f) return;

    float w = 0.0f;
    float h = 0.0f;
    if (screenAspect < parentRect.width / parentRect.height) {
        h = parentRect.height;
        w = h * screenAspect;
    } else {
        w = parentRect.width;
        h = w / screenAspect;
    }
    float x = -0.5f * w;
    const float y = -0.5f * h;

    if (_fnFitterGetSafeAreaEnabled(self, nullptr)) {
        unity::Rect safe{};
        _fnScreenSafeArea(&safe, nullptr);
        const float sx = parentRect.width / static_cast<float>(screenW);
        const float safeX = (safe.x - 0.5f * static_cast<float>(screenW)) * sx;
        const float safeW = safe.width * sx;
        const float x0 = std::max(x, safeX);
        const float x1 = std::min(x + w, safeX + safeW);
        x = x0;
        w = std::max(0.0f, x1 - x0);
    }

    const Vector2 offset = _offFitterPosOffset.Read<Vector2>(self);
    const Vector2 newPos{offset.x + x + 0.5f * w, offset.y + y + 0.5f * h};
    const Vector2 newSize{w, h};
    const Vector2 oldSize = unity::GetSizeDelta(rectTransform);
    if (std::abs(oldSize.x - newSize.x) < 0.5f && std::abs(oldSize.y - newSize.y) < 0.5f) return;

    unity::SetAnchoredPosition(rectTransform, newPos);
    unity::SetSizeDelta(rectTransform, newSize);
    InvokeOnUpdateAspect(self, {static_cast<float>(screenW), static_cast<float>(screenH)}, {-1.0f, -1.0f}, true);
    log_write<kLog>(
        L"[adv] HorizontalAdv fitter '{}' ({:.1f}x{:.1f})->({:.1f}x{:.1f}) aspect={:.4f}\n",
        unity::GetName(rectTransform), oldSize.x, oldSize.y, newSize.x, newSize.y, screenAspect
    );
}

AutoInit _subHorzAdvLayout{[] {
    Render::AdvLayoutSync.subscribe([](Render::AdvSyncAction) {
        if (LifecycleState::IsHorizontalAdvActive()) {
            RefreshHorizontalAspectFitters();
        }
    });
}};

} // namespace
