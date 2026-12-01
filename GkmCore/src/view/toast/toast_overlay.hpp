#pragma once

#include <cstdint>
#include <string_view>

namespace GlobalToast {

enum class Tone : uint8_t {
    Neutral = 0, // Active AccentTheme color (Cyan / Orange)
    Success,     // Emerald indicator (#52C41A)
    Warning,     // Amber indicator (#F7B500)
};

void Show(std::wstring_view message, Tone tone = Tone::Neutral, uint32_t durationMs = 1600);
void ShowWithTag(std::wstring_view tag, std::wstring_view message, Tone tone = Tone::Neutral, uint32_t durationMs = 1600);
void Hide();

} // namespace GlobalToast
