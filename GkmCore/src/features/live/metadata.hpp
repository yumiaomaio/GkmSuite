#pragma once

#include "core/util/event.hpp"

#include <string>
#include <string_view>

namespace Live::Metadata {

struct TrackInfo {
    std::wstring title;
    std::wstring artist;
};

inline Event<void()> Changed;

TrackInfo GetCurrent(void* livePresenter = nullptr);
std::wstring_view ResolveCharacterName(std::wstring_view idOrAsset);

} // namespace Live::Metadata
