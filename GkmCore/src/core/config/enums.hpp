#pragma once

#include <concepts>
#include <cstdint>
#include <type_traits>
#include <utility>

namespace Config {

template <typename E>
inline constexpr int EnumMin = 0;

template <typename E>
inline constexpr int EnumMax = -1; // Must be specialized >= EnumMin<E> for every ConfigEnum<E>.

template <typename E>
concept ConfigEnumType =
    std::is_enum_v<E> &&
    !std::is_same_v<std::underlying_type_t<E>, bool> &&
    (EnumMax<E> >= EnumMin<E>);

template <typename E>
constexpr bool IsValidEnumUnderlying(std::underlying_type_t<E> raw) {
    static_assert(ConfigEnumType<E>, "ConfigEnum<E> requires a non-bool enum with EnumMax<E> >= EnumMin<E>");
    return std::cmp_greater_equal(raw, EnumMin<E>) && std::cmp_less_equal(raw, EnumMax<E>);
}

template <typename E>
constexpr bool TryConvertToEnum(int raw, E& out) {
    using U = std::underlying_type_t<E>;
    if (!std::in_range<U>(raw)) return false;
    const U typed = static_cast<U>(raw);
    if (!IsValidEnumUnderlying<E>(typed)) return false;
    out = static_cast<E>(typed);
    return true;
}

namespace Enums {

enum class LiveExpandMode : int {
    Native   = 0,
    Fill     = 1,
    Lock16_9 = 2,
    Lock21_9 = 3,
};

enum class LiveSweatRemove : int {
    Off          = 0,
    SuppressFace = 1,
    Full         = 2,
};

enum class HdrPhotoFormat : int {
    HdrPqPng     = 0,
    LinearExr    = 1,
    Both         = 2,
    UltraHdrJpeg = 3,
    All          = 4,
};

enum class UIAccentTheme : int {
    Cyan   = 0,
    Orange = 1,
};

enum class LiveHudStyle : int {
    Compact = 0, // Plan C: Zero-Occlusion
    Capsule = 1, // Plan A: HUD Capsule + Flyouts
};

enum class HtmlCopy : int {
    Disabled            = 0,
    CopyOnly            = 1,
    CopyAndSilentToast  = 2,
    CopyAndAudibleToast = 3,
};

enum class PlatformSpoof : int {
    Disabled = 0, // Windows/DMM
    Ios      = 1,
    Android  = 2,
};

enum class DmmShortcutMode : int {
    Disabled = 0,
    GameDir  = 1,
    Desktop  = 2,
};

enum class VSyncMode : int {
    GameDefault = 0,
    Off         = 1, // vSyncCount = 0
    EveryVBlank = 2, // vSyncCount = 1
    HalfVBlank  = 3, // vSyncCount = 2
};

enum class CrowdQualityOverride : int {
    GameDefault   = 0,
    BillboardLow  = 1, // drawDetailCount=256,  RES_32
    BillboardHigh = 2, // drawDetailCount=1024, RES_64
    Full3D4096    = 3, // drawDetailCount=4096, None (no billboard downgrade)
    Full3DMax     = 4, // drawDetailCount=32768, None
};

enum class SsrQualityOverride : int {
    GameDefault = 0,
    Off         = 1, // VLSSRQualitySetting::None (0)
    Low         = 2, // VLSSRQualitySetting::Low (1)      -> 32 steps
    Medium      = 3, // VLSSRQualitySetting::Middle (2)   -> 48 steps
    High        = 4, // VLSSRQualitySetting::High (3)     -> 96 steps
    Ultra       = 5, // VLSSRQualitySetting::High (3) + CB patch -> 256 steps
};

enum class ShadowResolutionOverride : int {
    GameDefault = 0,
    Res2048     = 1, // High/VeryHigh stock (2048px main + ActorShadow)
    Res4096     = 2, // Hidden Ultimate asset tier (4096px)
    Res8192     = 3, // Extreme PC tier (8192px)
};

} // namespace Enums

template <> inline constexpr int EnumMax<Enums::LiveExpandMode>           = static_cast<int>(Enums::LiveExpandMode::Lock21_9);
template <> inline constexpr int EnumMax<Enums::LiveSweatRemove>          = static_cast<int>(Enums::LiveSweatRemove::Full);
template <> inline constexpr int EnumMax<Enums::HdrPhotoFormat>           = static_cast<int>(Enums::HdrPhotoFormat::All);
template <> inline constexpr int EnumMax<Enums::UIAccentTheme>            = static_cast<int>(Enums::UIAccentTheme::Orange);
template <> inline constexpr int EnumMax<Enums::LiveHudStyle>             = static_cast<int>(Enums::LiveHudStyle::Capsule);
template <> inline constexpr int EnumMax<Enums::HtmlCopy>                 = static_cast<int>(Enums::HtmlCopy::CopyAndAudibleToast);
template <> inline constexpr int EnumMax<Enums::PlatformSpoof>            = static_cast<int>(Enums::PlatformSpoof::Android);
template <> inline constexpr int EnumMax<Enums::DmmShortcutMode>          = static_cast<int>(Enums::DmmShortcutMode::Desktop);
template <> inline constexpr int EnumMax<Enums::VSyncMode>                = static_cast<int>(Enums::VSyncMode::HalfVBlank);
template <> inline constexpr int EnumMax<Enums::CrowdQualityOverride>     = static_cast<int>(Enums::CrowdQualityOverride::Full3DMax);
template <> inline constexpr int EnumMax<Enums::SsrQualityOverride>       = static_cast<int>(Enums::SsrQualityOverride::Ultra);
template <> inline constexpr int EnumMax<Enums::ShadowResolutionOverride> = static_cast<int>(Enums::ShadowResolutionOverride::Res8192);

} // namespace Config
