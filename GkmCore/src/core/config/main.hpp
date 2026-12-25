#pragma once

#include "core/config/base.hpp"
#include "core/config/enums.hpp"

namespace Config {

inline ConfigGroup& main = MainGroup();

inline ConfigBool  enabled{true, L"enabled"};
inline ConfigBool  logEnabled{true, L"log_enabled"};
inline ConfigBool  checkUpdateOnStartup{true, L"check_update_on_startup"};

inline ConfigBool  LoadingAnimEnabled{true, L"loading_anim_enabled"};
inline ConfigFloat LoadingAnimDuration{2.0f, L"loading_anim_duration"};

inline ConfigBool  AdvExpand{true, L"adv_expand"};
inline ConfigBool  Adv2DExpand{true, L"adv_2d_expand"};

inline ConfigEnum LiveExpandMode{Enums::LiveExpandMode::Native, L"live_expand_mode"};
inline ConfigEnum LiveSweatRemove{Enums::LiveSweatRemove::Off, L"live_sweat_remove"};
inline ConfigFloat LiveFocalStrength{1.0f, L"live_focal_strength"};
inline ConfigBool HdrPhotoOnShutter{false, L"hdr_photo_on_shutter"};
inline ConfigEnum HdrPhotoFormat{Enums::HdrPhotoFormat::UltraHdrJpeg, L"hdr_photo_format"};

inline ConfigEnum UIAccentTheme{Enums::UIAccentTheme::Cyan, L"ui_accent_theme"};
inline ConfigEnum LiveHudStyle{Enums::LiveHudStyle::Compact, L"live_hud_style"};
inline ConfigBool LivePlaybackAutoOpen{false, L"live_playback_auto_open"};
inline ConfigBool LiveLyricsRemember{false, L"live_lyrics_remember"};
inline ConfigBool LiveLyricsEnabled{false, L"live_lyrics_enabled"};
inline ConfigBool LivePanoramaEnabled{false, L"live_panorama_enabled"};
inline ConfigBool PanoramaFocusFollowActor{false, L"panorama_focus_follow_actor"};
inline ConfigBool LiveDroneFreecam{false, L"live_drone_freecam"};
inline ConfigBool LiveDroneAutoOpen{false, L"live_drone_auto_open"};
inline ConfigBool PhotographyCameraAutoOpen{true, L"photography_camera_auto_open"};

inline ConfigFloat renderSupersampleRatio{4.0f, L"render_supersample_ratio"};
inline ConfigFloat liveSupersampleRatio{4.0f, L"live_supersample_ratio"};

// PC Graphics & Performance Overrides (0 / GameDefault / false = preserve native behavior)
inline ConfigInt   targetFps{0, L"target_fps"};
inline ConfigEnum  vsyncMode{Enums::VSyncMode::GameDefault, L"vsync_mode"};
inline ConfigEnum  ssrQualityOverride{Enums::SsrQualityOverride::GameDefault, L"ssr_quality_override"};
inline ConfigEnum  shadowResolutionOverride{Enums::ShadowResolutionOverride::GameDefault, L"shadow_resolution_override"};
inline ConfigFloat lodBiasOverride{0.0f, L"lod_bias_override"};
inline ConfigEnum  crowdQualityOverride{Enums::CrowdQualityOverride::GameDefault, L"crowd_quality_override"};

inline ConfigBool HtmlDumpUrl{false, L"html_dump_url"};
inline ConfigBool HtmlDumpContent{false, L"html_dump_content"};
inline ConfigEnum HtmlCopy{Enums::HtmlCopy::Disabled, L"html_copy"};

inline ConfigEnum PlatformSpoof{Enums::PlatformSpoof::Disabled, L"platform_spoof"};

// Experimental toggles / overrides
inline ConfigBool D3d12ComputeCompat{false, L"d3d12_compute_compat"};
inline ConfigInt  textureMemoryBudgetMb{0, L"texture_memory_budget_mb"};
inline ConfigBool disableAutoDynamicRes{false, L"disable_auto_dynamic_res"};
inline ConfigBool boostLoadingPriority{false, L"boost_loading_priority"};
inline ConfigBool SwingPhysicsFix{true, L"swing_physics_fix"};
inline ConfigEnum DmmShortcutMode{Enums::DmmShortcutMode::Disabled, L"dmm_shortcut_mode"};

// Config mutation - called on game thread.
int LoadConfig();
void SaveConfig();
void ResetConfigToDefaults();

} // namespace Config

