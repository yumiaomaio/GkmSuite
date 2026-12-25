#pragma once

#include <cstdint>
#include <string_view>

#include "core/util/event.hpp"

namespace State {

enum Orient : std::uint8_t { O_UNKNOWN, O_PORTRAIT, O_LANDSCAPE };

inline Event<void(Orient, Orient)> OrientChanged;
inline Event<void(std::wstring_view)> SceneLoaded;

bool HasScene(std::wstring_view name);
float GetPhysAspect();
Orient GetOrient();
bool IsGameReady();
int GetGraphicsDeviceType();
bool IsD3D11();
const wchar_t* GetGraphicsDeviceName();

void OnClientResized(int width, int height);

void TryMarkGameReady(std::wstring_view sceneName);
void AddLoadedScene(std::wstring_view name);
void RemoveLoadedScene(std::wstring_view name);

} // namespace State
