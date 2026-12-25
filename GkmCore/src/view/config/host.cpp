/**
 * @file host.cpp
 * @brief Direct2D host for the main runtime configuration panel (Ctrl+F12).
 *
 * Key Mechanisms:
 * - Shared D2D Runtime: Runs ConfigView inside a centered DCompHudWindow on
 *   D2dUI::OverlayRuntime's high-priority UI thread (zero WebView2 dependency).
 * - Automatic Field Sync: Reads and writes every ConfigField in `Config::main` dynamically
 *   by key using `toValueString` / `fromValueString`, triggers `SaveConfig()` and
 *   `HookEngine::NotifyConfigChanged()`, and offers the restart confirmation when `enabled` flips.
 */

#include "view/config/host.hpp"
#include "view/config/types.hpp"
#include "view/config/view.hpp"
#include "view/common/overlay_runtime.hpp"
#include "view/common/overlay_window.hpp"
#include "view/dialog/notify_dialog.hpp"

#include "core/config/main.hpp"
#include "core/hook_engine.hpp"
#include "core/hook_registry.hpp"
#include "core/util/lang.hpp"
#include "core/util/log.hpp"
#include "core/util/platform.hpp"

#include <windows.h>

#include <cstdio>
#include <memory>
#include <string>
#include <vector>

namespace {

constexpr bool kLog = true;

std::unique_ptr<D2dUI::DCompHudWindow> configWindow;
std::unique_ptr<ConfigUI::ConfigView> configView;
bool lifecycleHooksRegistered = false;

bool DetectSystemLightTheme() {
    DWORD val = 0;
    DWORD size = sizeof(val);
    if (RegGetValueW(
            HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
            L"AppsUseLightTheme",
            RRF_RT_REG_DWORD,
            nullptr,
            &val,
            &size) == ERROR_SUCCESS) {
        return val != 0;
    }
    return false;
}

Config::ConfigField* FindMainField(const std::string& id) {
    const std::wstring key(id.begin(), id.end());
    for (auto* f : Config::main.fields) {
        if (f && f->key == key) return f;
    }
    return nullptr;
}

std::vector<ConfigUI::SettingDefinition> ReadSchemaFromMainConfig() {
    auto items = ConfigUI::BuildDefaultSchema();
    for (auto& item : items) {
        Config::ConfigField* f = FindMainField(item.id);
        if (!f) continue;
        const std::string valStr = f->toValueString();
        if (valStr.empty()) continue;

        if (item.type == ConfigUI::SettingType::Boolean) {
            item.boolVal = (valStr == "true");
        } else if (item.type == ConfigUI::SettingType::Select || item.type == ConfigUI::SettingType::Integer) {
            try {
                item.intVal = std::stoi(valStr);
            } catch (...) {
            }
        } else if (item.type == ConfigUI::SettingType::Decimal) {
            try {
                item.floatVal = std::stof(valStr);
            } catch (...) {
            }
        }
    }
    return items;
}

std::string SerializeItemValue(const ConfigUI::SettingDefinition& item) {
    if (item.type == ConfigUI::SettingType::Boolean) {
        return item.boolVal ? "true" : "false";
    }
    if (item.type == ConfigUI::SettingType::Select || item.type == ConfigUI::SettingType::Integer) {
        return std::to_string(item.intVal);
    }
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "%.2f", item.floatVal);
    return buf;
}

void ApplyAndSaveItems(const std::vector<ConfigUI::SettingDefinition>& items) {
    bool dirty = false;
    bool enabledChanged = false;
    bool logChanged = false;
    const bool wasEnabled = Config::enabled;
    const bool wasLogEnabled = Config::logEnabled;

    for (const auto& item : items) {
        Config::ConfigField* f = FindMainField(item.id);
        if (!f) continue;
        const std::string nextStr = SerializeItemValue(item);
        const std::string oldStr = f->toValueString();
        if (nextStr != oldStr && f->fromValueString(nextStr)) {
            dirty = true;
        }
    }

    if (Config::enabled != wasEnabled) {
        enabledChanged = true;
    }
    if (Config::logEnabled != wasLogEnabled) {
        logChanged = true;
    }

    if (dirty) {
        Config::SaveConfig();
        HookEngine::NotifyConfigChanged();
        log_write<kLog>(L"[config_d2d] Settings saved and applied\n");
    }

    if (enabledChanged) {
        NotifyDialog::ShowConfirm(
            Lang::Text::NoticeTitleChanged,
            Lang::Text::NoticeSettingsWillApply,
            {}, RestartGame,
            Lang::Text::RestartNow, Lang::Text::Ok);
    } else if (logChanged) {
        NotifyDialog::ShowConfirm(
            Lang::Text::NoticeTitleChanged,
            Lang::Text::NoticeLogChangedWillApply,
            {}, RestartGame,
            Lang::Text::RestartNow, Lang::Text::Ok);
    }
}

void SyncHitRectsOnUIThread() {
    if (!configWindow || !configView) return;
    std::vector<D2D1_RECT_F> rects;
    configView->CollectHitRects(rects);
    configWindow->SetHitRectsDip(rects);
}

ConfigUI::ConfigCallbacks MakeCallbacks() {
    ConfigUI::ConfigCallbacks cb{};
    cb.onSave = [](const std::vector<ConfigUI::SettingDefinition>& items) {
        D2dUI::OverlayRuntime::PostMainThreadTask([items]() {
            ApplyAndSaveItems(items);
        });
    };
    cb.onRefresh = []() {
        D2dUI::OverlayRuntime::PostMainThreadTask([]() {
            Config::LoadConfig();
            HookEngine::NotifyConfigChanged();
            auto items = ReadSchemaFromMainConfig();
            D2dUI::OverlayRuntime::PostTask([items = std::move(items)]() mutable {
                if (!configView) return;
                const auto loc = Lang::IsChinese() ? ConfigUI::Locale::Zh : ConfigUI::Locale::En;
                configView->SetLocale(loc);
                configView->SetItems(items);
                configView->TriggerToast(ConfigUI::GetConfigStrings(loc).refreshedToast);
            });
        });
    };
    cb.onReset = []() {
        D2dUI::OverlayRuntime::PostMainThreadTask([]() {
            Config::ResetConfigToDefaults();
            HookEngine::NotifyConfigChanged();
            auto items = ReadSchemaFromMainConfig();
            D2dUI::OverlayRuntime::PostTask([items = std::move(items)]() mutable {
                if (!configView) return;
                const auto loc = Lang::IsChinese() ? ConfigUI::Locale::Zh : ConfigUI::Locale::En;
                configView->SetLocale(loc);
                configView->SetItems(items);
                configView->TriggerToast(ConfigUI::GetConfigStrings(loc).resetToast);
            });
        });
    };
    cb.onClose = []() {
        if (configWindow) configWindow->Hide();
    };
    cb.onDragStart = []() {
        if (configWindow) configWindow->StartDrag();
    };
    cb.onInputFocus = [](bool active) {
        if (configWindow) configWindow->SetTemporaryActivatable(active);
    };
    return cb;
}

void EnsureWindowCreatedOnUIThread(const std::vector<ConfigUI::SettingDefinition>& initialItems) {
    if (!lifecycleHooksRegistered) {
        lifecycleHooksRegistered = true;
        D2dUI::OverlayRuntime::AddUIShutdownHook([] {
            if (configWindow) {
                D2dUI::OverlayRuntime::UntrackWindow(configWindow.get());
                configView.reset();
                configWindow->Destroy();
                configWindow.reset();
            } else {
                configView.reset();
            }
        });
        D2dUI::OverlayRuntime::AddProcessTerminateHook([] {
            configView.release();
            configWindow.release();
        });
    }

    if (configWindow && configView) return;

    HWND gameHwnd = GetHWnd();
    if (!gameHwnd || !IsWindow(gameHwnd)) {
        log_write<kLog>(L"[config_d2d] Game HWND unavailable\n");
        return;
    }

    configWindow = std::make_unique<D2dUI::DCompHudWindow>();
    if (!configWindow->Create(
            gameHwnd,
            L"GkmD2dConfigOverlay",
            L"GkmHook Config Panel",
            static_cast<int>(ConfigUI::ConfigView::kCanvasWidth),
            static_cast<int>(ConfigUI::ConfigView::kCanvasHeight),
            0,
            true)) {
        log_write<kLog>(L"[config_d2d] Failed to create Config D2D window\n");
        configWindow.reset();
        return;
    }

    configWindow->SetAnchor(D2dUI::AnchorMode::Center, 0, 0);
    D2dUI::OverlayRuntime::TrackWindow(configWindow.get());

    configView = std::make_unique<ConfigUI::ConfigView>(configWindow->Factory(), configWindow->DWrite());
    configView->SetLocale(Lang::IsChinese() ? ConfigUI::Locale::Zh : ConfigUI::Locale::En);
    configView->SetLightMode(DetectSystemLightTheme());
    configView->SetItems(initialItems);
    configView->SetCallbacks(MakeCallbacks());
    configView->SetRequestRenderCallback([]() {
        if (configWindow) configWindow->RequestRender();
    });
    configView->SetLayoutChangedCallback([]() {
        SyncHitRectsOnUIThread();
    });

    configWindow->SetRenderCallback([](ID2D1DeviceContext* dc, D2D1_SIZE_F sizeDip) {
        return configView ? configView->Render(dc, sizeDip) : false;
    });
    configWindow->SetInputCallback([](HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, D2D1_POINT_2F ptDip) {
        return configView ? configView->HandleInput(hwnd, msg, wParam, lParam, ptDip) : false;
    });
    configWindow->SetCursorCallback([](D2D1_POINT_2F ptDip) {
        return configView ? configView->QueryCursor(ptDip) : nullptr;
    });
    configWindow->SetDeactivatedCallback([]() {
        if (configView) configView->OnWindowDeactivated();
    });

    SyncHitRectsOnUIThread();
}

AutoInit _subConfigKeyD2d{[] {
    HookEngine::KeyDown.subscribe([](const KeyEvent& e) {
        if (e.key == VK_F12 && e.ctrl && !e.isRepeat) {
            ConfigWindow_Open();
        }
    });
}};

} // namespace

void ConfigWindow_Open() {
    if (!D2dUI::OverlayRuntime::EnsureStarted()) return;
    auto items = ReadSchemaFromMainConfig();
    D2dUI::OverlayRuntime::PostTask([items = std::move(items)]() mutable {
        EnsureWindowCreatedOnUIThread(items);
        if (!configWindow || !configView) return;
        if (configWindow->IsVisible()) {
            configWindow->Hide();
            return;
        }
        configView->SetItems(items);
        configView->TriggerSectionHint();
        SyncHitRectsOnUIThread();
        configWindow->Show();
    });
}
