#ifndef GKM_PLUGIN_ABI_H
#define GKM_PLUGIN_ABI_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define GKM_PLUGIN_ABI_VERSION 1u

#if defined(_WIN32)
#if defined(GKM_PLUGIN_EXPORTS)
#define GKM_PLUGIN_EXPORT __declspec(dllexport)
#else
#define GKM_PLUGIN_EXPORT __declspec(dllimport)
#endif
#else
#define GKM_PLUGIN_EXPORT
#endif

/*
 * Universal C ABI v1 between GkmCore and out-of-tree plugin DLLs.
 *
 * Conventions:
 * - All strings across this ABI are null-terminated UTF-8.
 * - Structs carrying a structSize field MUST be initialized with sizeof(Struct)
 *   by the provider (or zeroed / sized by the caller on output parameters) to
 *   support forward-compatible ABI inspection.
 * - Host callbacks MUST receive the opaque host->context pointer passed into init().
 */

typedef enum GkmPluginStatus {
    GKM_PLUGIN_OK = 0,
    GKM_PLUGIN_INVALID_ARGUMENT = 1,
    GKM_PLUGIN_NOT_INITIALIZED = 2,
    GKM_PLUGIN_NOT_FOUND = 3,
    GKM_PLUGIN_UNSUPPORTED = 4,
    GKM_PLUGIN_DUPLICATE = 5,
    GKM_PLUGIN_FAILED = 6
} GkmPluginStatus;

typedef enum GkmPluginLogLevel {
    GKM_PLUGIN_LOG_DEBUG = 0,
    GKM_PLUGIN_LOG_INFO = 1,
    GKM_PLUGIN_LOG_WARN = 2,
    GKM_PLUGIN_LOG_ERROR = 3
} GkmPluginLogLevel;

/* Matches GkmCore GlobalToast::Tone values. */
typedef enum GkmPluginTone {
    GKM_PLUGIN_TONE_NEUTRAL = 0,
    GKM_PLUGIN_TONE_SUCCESS = 1,
    GKM_PLUGIN_TONE_WARNING = 2
} GkmPluginTone;

/* Matches GkmCore ConfigUI::SettingType values. */
typedef enum GkmPluginSettingType {
    GKM_PLUGIN_SETTING_BOOLEAN = 0,
    GKM_PLUGIN_SETTING_INTEGER = 1,
    GKM_PLUGIN_SETTING_DECIMAL = 2,
    GKM_PLUGIN_SETTING_SELECT = 3,
    GKM_PLUGIN_SETTING_STRING = 4
} GkmPluginSettingType;

typedef enum GkmPluginSettingFlags {
    GKM_PLUGIN_SETTING_FLAG_NONE = 0u,
    GKM_PLUGIN_SETTING_FLAG_REQUIRES_RESTART = 1u << 0
} GkmPluginSettingFlags;

typedef enum GkmPluginTabFlags {
    GKM_PLUGIN_TAB_FLAG_NONE = 0u,
    /* Host appends its built-in plugin self-update status row to this tab. */
    GKM_PLUGIN_TAB_FLAG_SHOW_HOST_UPDATE = 1u << 0
} GkmPluginTabFlags;

typedef enum GkmPluginState {
    GKM_PLUGIN_STATE_UNINITIALIZED = 0,
    GKM_PLUGIN_STATE_DISABLED = 1,
    GKM_PLUGIN_STATE_LOADING = 2,
    GKM_PLUGIN_STATE_READY = 3,
    GKM_PLUGIN_STATE_ERROR = 4
} GkmPluginState;

typedef struct GkmPluginTabDef {
    uint32_t structSize;
    const char* id;
    const char* labelZh;
    const char* labelEn;
    uint32_t flags; /* Bitmask of GkmPluginTabFlags */
} GkmPluginTabDef;

typedef struct GkmPluginValue {
    int32_t type; /* GkmPluginSettingType */
    int32_t boolValue; /* 0 = false, non-zero = true */
    int32_t intValue;
    float floatValue;
} GkmPluginValue;

typedef struct GkmPluginSelectOption {
    int32_t value;
    const char* labelZh;
    const char* labelEn;
} GkmPluginSelectOption;

typedef struct GkmPluginSettingDef {
    uint32_t structSize;
    const char* id;
    int32_t type; /* GkmPluginSettingType */
    uint32_t flags; /* Bitmask of GkmPluginSettingFlags */
    GkmPluginValue defaultValue;
    float minValue;
    float maxValue;
    float step;
    const char* titleZh;
    const char* titleEn;
    const char* descZh;
    const char* descEn;
    const GkmPluginSelectOption* options;
    uint32_t optionCount;
    uint32_t tabIndex;
    const char* dependsOn; /* Optional boolean setting id required to enable this control */
    const char* defaultString; /* For GKM_PLUGIN_SETTING_STRING */
    const char* placeholderZh; /* For GKM_PLUGIN_SETTING_STRING */
    const char* placeholderEn; /* For GKM_PLUGIN_SETTING_STRING */
} GkmPluginSettingDef;

/*
 * Declarative status / action row rendered inside a plugin tab.
 * All dynamic strings are value-copied into fixed buffers to keep cross-DLL lifetimes safe.
 */
typedef struct GkmPluginStatusRow {
    uint32_t structSize;
    uint32_t tabIndex;
    char id[64];
    char labelZh[64];
    char labelEn[64];
    char valueZh[128];
    char valueEn[128];
    char badgeZh[48];
    char badgeEn[48];
    char actionLabelZh[48];
    char actionLabelEn[48];
    int32_t actionBusy;     /* Non-zero = action button disabled (in progress) */
    int32_t showProgress;   /* Non-zero = render inline progress strip under this row */
    char progressTextZh[96];
    char progressTextEn[96];
    float progress;         /* 0.0f..1.0f, or < 0.0f when indeterminate */
} GkmPluginStatusRow;

typedef void (*GkmPluginCallback)(void* userData);
typedef void (*GkmPluginEventCallback)(const char* eventName, void* payload, void* userData);

/* Standard host lifecycle event names for host->subscribeEvent(). */
#define GKM_PLUGIN_EVENT_ADV_PLAY "adv.play"
#define GKM_PLUGIN_EVENT_ADV_STOP "adv.stop"

typedef struct GkmPluginHost {
    uint32_t abiVersion;
    uint32_t structSize;
    void* context; /* Opaque per-plugin host context; MUST be passed to all host callbacks. */

    void (*log)(void* context, int32_t level, const char* message);

    /*
     * Installs a detour on a resolved target address with duplicate-target tracking.
     * Permitted only while api->init executes; late calls return GKM_PLUGIN_UNSUPPORTED.
     */
    int32_t (*registerHook)(
        void* context,
        const char* name,
        void* target,
        void* detour,
        void** originalOut
    );

    /*
     * Subscribes to a named host lifecycle event (e.g. GKM_PLUGIN_EVENT_ADV_PLAY).
     * Permitted while api->init executes; returns GKM_PLUGIN_OK on success.
     */
    int32_t (*subscribeEvent)(
        void* context,
        const char* eventName,
        GkmPluginEventCallback callback,
        void* userData
    );

    /* okText and warning may be NULL to use host defaults. */
    void (*notify)(
        void* context,
        const char* title,
        const char* message,
        const char* okText,
        const char* warning
    );

    /* tag may be NULL/empty for untagged toast; durationMs == 0 uses host default. */
    void (*toast)(
        void* context,
        const char* tag,
        const char* message,
        int32_t tone,
        uint32_t durationMs
    );

    /*
     * Shows a confirmation dialog backed by NotifyDialog::ShowConfirm.
     * Lifetime contract: the host MUST invoke exactly one of onConfirm(userData)
     * (when confirmed) or onDismiss(userData) (when cancelled, closed, superseded,
     * or torn down) so caller-allocated userData never leaks. Either callback may
     * be NULL, and callbacks may execute on the host dialog thread.
     */
    void (*confirm)(
        void* context,
        const char* title,
        const char* message,
        const char* warning,
        const char* okText,
        const char* cancelText,
        GkmPluginCallback onConfirm,
        GkmPluginCallback onDismiss,
        void* userData
    );
} GkmPluginHost;

typedef struct GkmPluginApi {
    uint32_t structSize;
    uint32_t abiVersion;

    int32_t (*init)(const GkmPluginHost* host, const char* rootDir);
    void (*shutdown)(void);
    int32_t (*reload)(void);

    /* Optional runtime state query; returns GkmPluginState. */
    int32_t (*getState)(void);

    /* Optional declarative tabs; when NULL or count == 0, settings render in a single view. */
    uint32_t (*getTabCount)(void);
    int32_t (*getTabDef)(uint32_t index, GkmPluginTabDef* outDef);

    /* Declarative settings (BOOLEAN / INTEGER / DECIMAL / SELECT / STRING). */
    uint32_t (*getSettingCount)(void);
    int32_t (*getSettingDef)(uint32_t index, GkmPluginSettingDef* outDef);
    int32_t (*getSettingValue)(const char* id, GkmPluginValue* outValue);
    int32_t (*setSettingValue)(const char* id, const GkmPluginValue* value);
    int32_t (*getStringSettingValue)(const char* id, char* buffer, uint32_t capacity);
    int32_t (*setStringSettingValue)(const char* id, const char* utf8Value);
    int32_t (*saveSettings)(void);

    /* Optional declarative status / action rows rendered per-tab. */
    uint32_t (*getStatusRowCount)(void);
    int32_t (*getStatusRow)(uint32_t index, GkmPluginStatusRow* outRow);
    int32_t (*invokeAction)(const char* actionId);
} GkmPluginApi;

typedef const GkmPluginApi* (*GkmPluginGetApiFn)(uint32_t hostAbiVersion);

/* Single exported DLL entry point. Returns NULL if hostAbiVersion is unsupported. */
GKM_PLUGIN_EXPORT const GkmPluginApi* GkmPluginGetApi(uint32_t hostAbiVersion);

#ifdef __cplusplus
}
#endif

#endif /* GKM_PLUGIN_ABI_H */
