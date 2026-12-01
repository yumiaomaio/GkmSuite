/**
 * @file metadata.cpp
 * @brief Live track and vocalist metadata extraction for HUD presentation.
 *
 * Key Mechanisms:
 * - Music Proto Interception: Hooks LiveSceneContentView.SetMusicData to capture title,
 *   composer, lyrics, and music ID strings from master proto data.
 * - Multi-Tier Vocalist Resolution: Resolves vocalist name from LiveFixedData.GetCharacter(),
 *   falling back to CharacterId and music ID idol-code lookup table.
 * - Lifecycle Cleanup: Clears cached metadata when exiting a Live scene.
 */

#include "features/live/metadata.hpp"

#include "core/hook_registry.hpp"
#include "core/util/log.hpp"
#include "il2cpp/types.hpp"
#include "state/lifecycle_state.hpp"

#include <string>
#include <string_view>

namespace Live::Metadata {
namespace {

// ==================== Constants & Types ====================
struct CharacterEntry {
    std::wstring_view code;
    std::wstring_view name;
};

// clang-format off
constexpr CharacterEntry kCharacterMap[] = {
    {L"hski", L"花海 咲季"},
    {L"ttmr", L"月村 手毬"},
    {L"tmar", L"月村 手毬"},
    {L"fktn", L"藤田 ことね"},
    {L"ktne", L"藤田 ことね"},
    {L"amao", L"有村 麻央"},
    {L"asma", L"有村 麻央"},
    {L"kllj", L"葛城 リーリヤ"},
    {L"kllk", L"葛城 リーリヤ"},
    {L"kcna", L"倉本 千奈"},
    {L"cns",  L"倉本 千奈"},
    {L"ssmk", L"紫雲 清夏"},
    {L"rina", L"紫雲 清夏"},
    {L"shro", L"篠澤 広"},
    {L"snhr", L"篠澤 広"},
    {L"hume", L"花海 佑芽"},
    {L"ume",  L"花海 佑芽"},
    {L"jsna", L"十王 星南"},
    {L"sena", L"十王 星南"},
    {L"hmsz", L"秦谷 美鈴"},
    {L"misz", L"秦谷 美鈴"},
    {L"hrnm", L"姫崎 莉波"},
    {L"atbm", L"雨夜 燕"},
    {L"hkne", L"氷渡 香名江"},
    {L"nasr", L"根緒 亜紗里"},
    {L"krnh", L"賀陽 燐羽"},
};
// clang-format on

// ==================== IL2CPP Metadata Reflection ====================
using GetCharacter_t = void* (*)(void* self, const MethodInfo* method);

il2cpp::AutoClass _clsSceneContentView{"LiveSceneContentView", "Campus.Live", "Assembly-CSharp"};
il2cpp::AutoClass _clsScenePresenter{"LiveScenePresenter", "Campus.Live", "Assembly-CSharp"};
il2cpp::AutoClass _clsLivePresenter{"LivePresenter", "Campus.Live", "Assembly-CSharp"};
il2cpp::AutoClass _clsLiveModel{"LiveModel", "Campus.Live", "Assembly-CSharp"};
il2cpp::AutoClass _clsLiveFixedData{"LiveFixedData", "Campus.Live.Data", "Assembly-CSharp"};
il2cpp::AutoClass _clsMusicProto{"Music", "Campus.Common.Proto.Client.Master", "Assembly-CSharp"};
il2cpp::AutoClass _clsCharacterProto{"Character", "Campus.Common.Proto.Client.Master", "Assembly-CSharp"};

il2cpp::AutoField _offSceneLiveModel{&_clsScenePresenter, "_liveModel"};
il2cpp::AutoField _offLiveModel{&_clsLivePresenter, "_model"};
il2cpp::AutoField _offLiveFixedData{&_clsLiveModel, "<FixedData>k__BackingField"};
il2cpp::AutoField _offFixedCharacterId{&_clsLiveFixedData, "<CharacterId>k__BackingField"};

il2cpp::AutoField _offCharLastName{&_clsCharacterProto, "lastName_"};
il2cpp::AutoField _offCharFirstName{&_clsCharacterProto, "firstName_"};
il2cpp::AutoField _offCharJpName{&_clsCharacterProto, "_jpName"};

il2cpp::AutoField _offMusicId{&_clsMusicProto, "id_"};
il2cpp::AutoField _offMusicTitle{&_clsMusicProto, "title_"};
il2cpp::AutoField _offMusicDisplayTitle{&_clsMusicProto, "displayTitle_"};
il2cpp::AutoField _offMusicComposer{&_clsMusicProto, "composer_"};
il2cpp::AutoField _offMusicLyrics{&_clsMusicProto, "lyrics_"};

il2cpp::AutoMethod<GetCharacter_t> _fnGetCharacter{&_clsLiveFixedData, "GetCharacter", 0};

// ==================== Internal State ====================
std::wstring currentMusicTitle;
std::wstring currentMusicArtist;
std::wstring currentMusicVocalist;
std::wstring currentMusicComposer;
std::wstring currentMusicLyrics;

// ==================== Hook Declarations & Orig ====================
void LiveSceneContentView_SetMusicData_Hook(void* self, void* music, const MethodInfo* method);
decltype(&LiveSceneContentView_SetMusicData_Hook) LiveSceneContentView_SetMusicData_Orig = nullptr;

// ==================== Auto Registration ====================
AutoHookMethod _regSetMusicData{
    &_clsSceneContentView,
    "SetMusicData",
    {"Campus.Common.Proto.Client.Master.Music"},
    LiveSceneContentView_SetMusicData_Hook,
    &LiveSceneContentView_SetMusicData_Orig
};

// ==================== Implementation & Slices ====================

// -------------------- Vocalist & Subtitle Formatting --------------------

std::wstring_view MapCharacterId(std::wstring_view id) {
    for (const auto& [code, name] : kCharacterMap) {
        if (id.contains(code)) {
            return name;
        }
    }
    return {};
}

std::wstring ResolveLiveVocalist(void* livePresenter, std::wstring_view musicIdFallback = {}) {
    void* model = _offLiveModel.Ref<void>(livePresenter);
    if (!model) {
        void* scene = LifecycleState::GetLiveScenePresenter();
        model = _offSceneLiveModel.Ref<void>(scene);
    }

    if (void* fixedData = _offLiveFixedData.Ref<void>(model)) {
        if (void* character = _fnGetCharacter(fixedData, nullptr)) {
            const std::wstring_view jpName = il2cpp::ManagedStringView(_offCharJpName.Ref<void>(character));
            if (!jpName.empty()) return std::wstring(jpName);

            const std::wstring_view lastName = il2cpp::ManagedStringView(_offCharLastName.Ref<void>(character));
            const std::wstring_view firstName = il2cpp::ManagedStringView(_offCharFirstName.Ref<void>(character));
            if (!lastName.empty() && !firstName.empty()) {
                return std::wstring(lastName) + L" " + std::wstring(firstName);
            }
            if (!lastName.empty()) return std::wstring(lastName);
            if (!firstName.empty()) return std::wstring(firstName);
        }

        const std::wstring_view charId = il2cpp::ManagedStringView(_offFixedCharacterId.Ref<void>(fixedData));
        if (!charId.empty()) {
            auto mapped = MapCharacterId(charId);
            if (!mapped.empty()) return std::wstring(mapped);
            return std::wstring(charId);
        }
    }

    if (!musicIdFallback.empty()) {
        auto mapped = MapCharacterId(musicIdFallback);
        if (!mapped.empty()) return std::wstring(mapped);
    }

    return {};
}

void UpdateArtistSubtitle(void* livePresenter) {
    if (currentMusicVocalist.empty()) {
        currentMusicVocalist = ResolveLiveVocalist(livePresenter);
    }

    std::wstring musicCredit;
    if (!currentMusicComposer.empty() && !currentMusicLyrics.empty() && currentMusicComposer != currentMusicLyrics) {
        musicCredit = currentMusicComposer + L" / " + currentMusicLyrics;
    } else if (!currentMusicComposer.empty()) {
        musicCredit = currentMusicComposer;
    } else if (!currentMusicLyrics.empty()) {
        musicCredit = currentMusicLyrics;
    }

    if (!currentMusicVocalist.empty() && !musicCredit.empty()) {
        currentMusicArtist = L"Vo. " + currentMusicVocalist + L" · " + musicCredit;
    } else if (!currentMusicVocalist.empty()) {
        currentMusicArtist = L"Vo. " + currentMusicVocalist;
    } else {
        currentMusicArtist = musicCredit;
    }
}

void ClearMetadata() {
    currentMusicTitle.clear();
    currentMusicArtist.clear();
    currentMusicVocalist.clear();
    currentMusicComposer.clear();
    currentMusicLyrics.clear();
}

// -------------------- Music Data Hook & Lifecycle --------------------

// Campus.Live.LiveSceneContentView.SetMusicData
void LiveSceneContentView_SetMusicData_Hook(void* self, void* music, const MethodInfo* method) {
    LiveSceneContentView_SetMusicData_Orig(self, music, method);
    if (!music) return;

    const std::wstring_view title = il2cpp::ManagedStringView(_offMusicTitle.Ref<void>(music));
    const std::wstring_view displayTitle = il2cpp::ManagedStringView(_offMusicDisplayTitle.Ref<void>(music));
    const std::wstring_view composer = il2cpp::ManagedStringView(_offMusicComposer.Ref<void>(music));
    const std::wstring_view lyrics = il2cpp::ManagedStringView(_offMusicLyrics.Ref<void>(music));
    const std::wstring_view id = il2cpp::ManagedStringView(_offMusicId.Ref<void>(music));

    currentMusicTitle = !title.empty() ? std::wstring(title) : std::wstring(displayTitle);
    currentMusicComposer = std::wstring(composer);
    currentMusicLyrics = std::wstring(lyrics);
    currentMusicVocalist = ResolveLiveVocalist(nullptr, id);

    UpdateArtistSubtitle(nullptr);

    log_write<true>(
        L"[playback] Live Music Detected: id='{}', title='{}', displayTitle='{}', vocalist='{}', composer='{}', "
        L"lyrics='{}'\n",
        id, title, displayTitle, currentMusicVocalist, composer, lyrics
    );
    Changed.publish();
}

AutoInit _subMetadataScene{[] {
    static bool lastIsLive = false;
    LifecycleState::SceneChanged.subscribe([](bool isLive, bool) {
        if (isLive == lastIsLive) return;
        lastIsLive = isLive;
        if (!isLive) ClearMetadata();
    });
}};

} // namespace

// ==================== Public API ====================

TrackInfo GetCurrent(void* livePresenter) {
    if (currentMusicVocalist.empty() && LifecycleState::IsLiveActive()) {
        auto vocalist = ResolveLiveVocalist(livePresenter);
        if (!vocalist.empty()) {
            currentMusicVocalist = std::move(vocalist);
            UpdateArtistSubtitle(livePresenter);
        }
    }
    return {currentMusicTitle, currentMusicArtist};
}

std::wstring_view ResolveCharacterName(std::wstring_view idOrAsset) {
    return MapCharacterId(idOrAsset);
}

} // namespace Live::Metadata
