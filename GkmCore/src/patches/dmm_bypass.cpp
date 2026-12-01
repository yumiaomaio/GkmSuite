/**
 * @file dmm_bypass.cpp
 * @brief DMM client-side auth bypass and store spoofing for launcher-free startup.
 *
 * Key Mechanisms:
 * - Platform-Gated Bypass: DMM auth/IAP bypass and MoveTitle suppression only activate when
 *   PlatformSpoof is set to iOS/Android; Disabled (Windows/DMM) passes all calls through natively.
 * - Auth bypass: IsValidCommandLineArgs returns true and an empty _apiToken is filled.
 * - Store spoofing: IAP success getters are forced and StoreController.Connect is blocked.
 * - Navigation guard: MoveTitle is suppressed on store/account failures.
 * - Platform spoofing: iOS/Android identity via PlatformInformation and GetPlatformString.
 */

#include "core/config/main.hpp"
#include "core/hook_registry.hpp"
#include "core/util/log.hpp"
#include "il2cpp/api.hpp"
#include "il2cpp/types.hpp"
#include <string_view>

namespace {

// ==================== Constants & Types ====================

constexpr bool kLog = true;

// ==================== IL2CPP Metadata Reflection ====================

il2cpp::DynamicField _offApiToken{"_apiToken"};
il2cpp::DynamicField _offPlatform{"_platform"};

using GetCompletedTaskFn_t = void* (*)(const MethodInfo*);

il2cpp::AutoClass _clsTask{"Task", "System.Threading.Tasks", "mscorlib"};
il2cpp::AutoMethod<GetCompletedTaskFn_t> _fnGetCompletedTask{&_clsTask, "get_CompletedTask"};

il2cpp::AutoClass _clsDmmPurchaseMgr{"DmmPurchaseManager", "Campus.Common.DMM", "Assembly-CSharp"};
il2cpp::AutoClass _clsIapPurchaseMgr{"InAppPurchaseManager", "Campus.Common.Purchase", "Assembly-CSharp"};
il2cpp::AutoClass _clsPurchaseInitResult{
    "PurchaseInitResult", "Qua.InAppPurchasing", "quaunity-inapp-purchase-manager"
};
il2cpp::AutoClass _clsIapInitResult{
    "InAppPurchaseInitializeResult", "Qua.InAppPurchasing", "quaunity-inapp-purchase-manager"
};
il2cpp::AutoClass _clsCampusInit{"CampusInitializer", "Campus.Common", "Assembly-CSharp"};
il2cpp::AutoClass _clsAccountMgr{"AccountManager", "Campus.Common.Account", "Assembly-CSharp"};
il2cpp::AutoClass _clsStoreCtrl{"StoreController", "UnityEngine.Purchasing", "Unity.Purchasing"};
il2cpp::AutoClass _clsPlatformInfo{"PlatformInformation", "Firebase.Platform", "Firebase.Platform"};
il2cpp::AutoClass _clsApi{"Api", "Campus.Common.Network", "Assembly-CSharp"};

// ==================== Internal State ====================

void* completedTask = nullptr;

// ==================== Hook Declarations & Orig ====================

bool DmmPurchaseMgr_IsValidCmdLineArgs_Hook(void* self, const MethodInfo* method);
decltype(&DmmPurchaseMgr_IsValidCmdLineArgs_Hook) DmmPurchaseMgr_IsValidCmdLineArgs_Orig = nullptr;

bool IapPurchaseMgr_GetInitSucceeded_Hook(void* self, const MethodInfo* method);
decltype(&IapPurchaseMgr_GetInitSucceeded_Hook) IapPurchaseMgr_GetInitSucceeded_Orig = nullptr;

bool PurchaseInitResult_get_IsSuccess_Hook(void* self, const MethodInfo* method);
decltype(&PurchaseInitResult_get_IsSuccess_Hook) PurchaseInitResult_get_IsSuccess_Orig = nullptr;

bool IapInitResult_GetIsSuccess_Hook(void* self, const MethodInfo* method);
decltype(&IapInitResult_GetIsSuccess_Hook) IapInitResult_GetIsSuccess_Orig = nullptr;

bool IapInitResult_GetIsError_Hook(void* self, const MethodInfo* method);
decltype(&IapInitResult_GetIsError_Hook) IapInitResult_GetIsError_Orig = nullptr;

void* StoreController_Connect_Hook(void* self, const MethodInfo* method);
decltype(&StoreController_Connect_Hook) StoreController_Connect_Orig = nullptr;

void DmmPurchaseManager_MoveTitle_Hook(void* self, const MethodInfo* method);
decltype(&DmmPurchaseManager_MoveTitle_Hook) DmmPurchaseManager_MoveTitle_Orig = nullptr;

void CampusInitializer_MoveTitle_Hook(const MethodInfo* method);
decltype(&CampusInitializer_MoveTitle_Hook) CampusInitializer_MoveTitle_Orig = nullptr;

void AccountManager_MoveTitle_Hook(void* self, const MethodInfo* method);
decltype(&AccountManager_MoveTitle_Hook) AccountManager_MoveTitle_Orig = nullptr;

bool PlatformInformation_get_IsIOS_Hook(const MethodInfo* method);
decltype(&PlatformInformation_get_IsIOS_Hook) PlatformInformation_get_IsIOS_Orig = nullptr;

bool PlatformInformation_get_IsAndroid_Hook(const MethodInfo* method);
decltype(&PlatformInformation_get_IsAndroid_Hook) PlatformInformation_get_IsAndroid_Orig = nullptr;

void* Api_GetPlatformString_Hook(void* self, const MethodInfo* method);
decltype(&Api_GetPlatformString_Hook) Api_GetPlatformString_Orig = nullptr;

// ==================== Auto Registration ====================

AutoHookMethod _regIsValidArgs{
    &_clsDmmPurchaseMgr, "IsValidCommandLineArgs", 0, DmmPurchaseMgr_IsValidCmdLineArgs_Hook,
    &DmmPurchaseMgr_IsValidCmdLineArgs_Orig
};

AutoHookMethod _regIapInitSucceeded{
    &_clsIapPurchaseMgr, "get__IsInitializeSucceeded", 0, IapPurchaseMgr_GetInitSucceeded_Hook,
    &IapPurchaseMgr_GetInitSucceeded_Orig
};

AutoHookMethod _regPurchaseInitSuccess{
    &_clsPurchaseInitResult, "get_IsSuccess", 0, PurchaseInitResult_get_IsSuccess_Hook,
    &PurchaseInitResult_get_IsSuccess_Orig
};

AutoHookMethod _regInAppPurchaseInitSuccess{
    &_clsIapInitResult, "get_IsSuccess", 0, IapInitResult_GetIsSuccess_Hook, &IapInitResult_GetIsSuccess_Orig
};

AutoHookMethod _regInAppPurchaseInitError{
    &_clsIapInitResult, "get_IsError", 0, IapInitResult_GetIsError_Hook, &IapInitResult_GetIsError_Orig
};

AutoHookMethod _regDmmMoveTitle{
    &_clsDmmPurchaseMgr, "MoveTitle", 0, DmmPurchaseManager_MoveTitle_Hook, &DmmPurchaseManager_MoveTitle_Orig
};

AutoHookMethod _regCampusInitMoveTitle{
    &_clsCampusInit, "MoveTitle", 0, CampusInitializer_MoveTitle_Hook, &CampusInitializer_MoveTitle_Orig
};

AutoHookMethod _regAccountMoveTitle{
    &_clsAccountMgr, "MoveTitle", 0, AccountManager_MoveTitle_Hook, &AccountManager_MoveTitle_Orig
};

AutoHookMethod _regStoreConnect{
    &_clsStoreCtrl, "Connect", 0, StoreController_Connect_Hook, &StoreController_Connect_Orig
};

AutoHookMethod _regPlatformIsIOS{
    &_clsPlatformInfo, "get_IsIOS", 0, PlatformInformation_get_IsIOS_Hook, &PlatformInformation_get_IsIOS_Orig
};

AutoHookMethod _regPlatformIsAndroid{
    &_clsPlatformInfo, "get_IsAndroid", 0, PlatformInformation_get_IsAndroid_Hook,
    &PlatformInformation_get_IsAndroid_Orig
};

AutoHookMethod _regApiGetPlatformString{
    &_clsApi, "GetPlatformString", 0, Api_GetPlatformString_Hook, &Api_GetPlatformString_Orig
};

// ==================== Implementation & Slices ====================

// -------------------- Login Gates & Store Results --------------------

bool IsBypassEnabled() {
    return Config::enabled && Config::PlatformSpoof != Config::Enums::PlatformSpoof::Disabled;
}

// Campus.Common.DMM.DmmPurchaseManager.IsValidCommandLineArgs
bool DmmPurchaseMgr_IsValidCmdLineArgs_Hook(void* self, const MethodInfo* method) {
    if (!IsBypassEnabled()) {
        return DmmPurchaseMgr_IsValidCmdLineArgs_Orig(self, method);
    }
    const bool orig = DmmPurchaseMgr_IsValidCmdLineArgs_Orig(self, method);
    if (auto* apiTokenRef = _offApiToken.Ptr<void*>(self)) {
        const std::wstring_view tokenSv = il2cpp::ManagedStringView(*apiTokenRef);
        // The native flow treats null and empty tokens alike; fill either.
        if (tokenSv.empty()) {
            *apiTokenRef = il2cpp::NewString("dmm_bypass_token");
            log_write<kLog>(
                L"[dmm_bypass] Injected dummy _apiToken to suppress 'DMM GAME PLAYERから起動してください' modal\n"
            );
        } else {
            log_write<kLog>(L"[dmm_bypass] IsValidCommandLineArgs: orig={} apiToken={}\n", orig, tokenSv);
        }
    }
    return true;
}

// Campus.Common.Purchase.InAppPurchaseManager.get__IsInitializeSucceeded
bool IapPurchaseMgr_GetInitSucceeded_Hook(void* self, const MethodInfo* method) {
    if (!IsBypassEnabled()) {
        return IapPurchaseMgr_GetInitSucceeded_Orig(self, method);
    }
    return true;
}

// Qua.InAppPurchasing.PurchaseInitResult.get_IsSuccess
bool PurchaseInitResult_get_IsSuccess_Hook(void* self, const MethodInfo* method) {
    if (!IsBypassEnabled()) {
        return PurchaseInitResult_get_IsSuccess_Orig(self, method);
    }
    il2cpp::Class* klass = il2cpp::ObjectClass(self);
    // ICF folds this `Error == null` getter with unrelated bool getters; direct calls
    // pass a null MethodInfo, so the runtime class is the only reliable discriminator.
    if (klass && klass == _clsPurchaseInitResult.klass) return true;
    return PurchaseInitResult_get_IsSuccess_Orig(self, method);
}

// Qua.InAppPurchasing.InAppPurchaseInitializeResult.get_IsSuccess
bool IapInitResult_GetIsSuccess_Hook(void* self, const MethodInfo* method) {
    if (!IsBypassEnabled()) {
        return IapInitResult_GetIsSuccess_Orig(self, method);
    }
    return true;
}

// Qua.InAppPurchasing.InAppPurchaseInitializeResult.get_IsError
bool IapInitResult_GetIsError_Hook(void* self, const MethodInfo* method) {
    if (!IsBypassEnabled()) {
        return IapInitResult_GetIsError_Orig(self, method);
    }
    return false;
}

// -------------------- Store Connection --------------------

AutoInit _initResolveCompletedTask{[]() -> InitResult {
    completedTask = _fnGetCompletedTask(nullptr);
    if (!completedTask) {
        return std::unexpected("Task.CompletedTask unresolved; store connection left untouched");
    }
    return {};
}};

// UnityEngine.Purchasing.StoreController.Connect
void* StoreController_Connect_Hook(void* self, const MethodInfo* method) {
    if (IsBypassEnabled() && completedTask) {
        log_write<kLog>(L"[dmm_bypass] StoreController.Connect short-circuited (store connection prevented)\n");
        return completedTask;
    }
    return StoreController_Connect_Orig(self, method);
}

// -------------------- Navigation Suppression --------------------

// Campus.Common.DMM.DmmPurchaseManager.MoveTitle
void DmmPurchaseManager_MoveTitle_Hook(void* self, const MethodInfo* method) {
    if (!IsBypassEnabled()) {
        DmmPurchaseManager_MoveTitle_Orig(self, method);
        return;
    }
    log_write<kLog>(L"[dmm_bypass] DmmPurchaseManager.MoveTitle intercepted -> suppressing return-to-title\n");
}

// Campus.Common.CampusInitializer.MoveTitle
void CampusInitializer_MoveTitle_Hook(const MethodInfo* method) {
    if (!IsBypassEnabled()) {
        CampusInitializer_MoveTitle_Orig(method);
        return;
    }
    log_write<kLog>(L"[dmm_bypass] CampusInitializer.MoveTitle intercepted -> suppressing return-to-title\n");
}

// Campus.Common.Account.AccountManager.MoveTitle
void AccountManager_MoveTitle_Hook(void* self, const MethodInfo* method) {
    if (!IsBypassEnabled()) {
        AccountManager_MoveTitle_Orig(self, method);
        return;
    }
    log_write<kLog>(L"[dmm_bypass] AccountManager.MoveTitle intercepted -> suppressing return-to-title\n");
}

// -------------------- Platform Identity --------------------

// Firebase.Platform.PlatformInformation.get_IsIOS
bool PlatformInformation_get_IsIOS_Hook(const MethodInfo* method) {
    if (Config::PlatformSpoof == Config::Enums::PlatformSpoof::Ios) {
        return true;
    }
    return PlatformInformation_get_IsIOS_Orig(method);
}

// Firebase.Platform.PlatformInformation.get_IsAndroid
bool PlatformInformation_get_IsAndroid_Hook(const MethodInfo* method) {
    if (Config::PlatformSpoof == Config::Enums::PlatformSpoof::Android) {
        return true;
    }
    return PlatformInformation_get_IsAndroid_Orig(method);
}

// Campus.Common.Network.Api.GetPlatformString
void* Api_GetPlatformString_Hook(void* self, const MethodInfo* method) {
    using enum Config::Enums::PlatformSpoof;

    static void* iosStr = nullptr;
    static void* androidStr = nullptr;
    if (!iosStr) iosStr = il2cpp::NewString("iOS");
    if (!androidStr) androidStr = il2cpp::NewString("Android");

    void* targetStr = nullptr;
    switch (Config::PlatformSpoof) {
    case Disabled:
        return Api_GetPlatformString_Orig(self, method);
    case Ios:
        targetStr = iosStr;
        break;
    case Android:
        targetStr = androidStr;
        break;
    }
    if (!targetStr) {
        return Api_GetPlatformString_Orig(self, method);
    }

    _offPlatform.Write(self, targetStr);
    return targetStr;
}

} // namespace
