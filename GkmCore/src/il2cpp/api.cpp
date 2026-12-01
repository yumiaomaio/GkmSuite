/**
 * @file api.cpp
 * @brief Dynamic binder for GameAssembly il2cpp_* exports and thread attachment.
 *
 * Key Mechanisms:
 * - Single-Source Export Binding: Expands IL2CPP_EXPORTS once to bind every typed function
 *   pointer via GetProcAddress, reporting missing required and optional exports.
 * - Non-Fatal Init Contract: Returns false on missing required exports or null domain so
 *   the caller can notify the user instead of terminating the host process.
 */

#include "il2cpp/api.hpp"

#include "core/util/log.hpp"

#include <windows.h>

namespace il2cpp {
namespace {

struct BindReport {
    int missingRequired = 0;
    int missingOptional = 0;
};

BindReport BindExports(HMODULE gameAssembly) {
    BindReport report;

    const auto bind = [&](auto& slot, const char* symbol, bool required) {
        using Fn = std::remove_reference_t<decltype(slot)>;
        slot = reinterpret_cast<Fn>(GetProcAddress(gameAssembly, symbol));
        if (slot) return;

        if (required) {
            ++report.missingRequired;
            log_write<true>("[il2cpp] required export not found: {}\n", symbol);
        } else {
            ++report.missingOptional;
            log_write<true>("[il2cpp] optional export not found: {}\n", symbol);
        }
    };

#define IL2CPP_BIND_EXPORT(ret, name, symbol, params, required) bind(name, symbol, required);
    IL2CPP_EXPORTS(IL2CPP_BIND_EXPORT)
#undef IL2CPP_BIND_EXPORT

    return report;
}

} // namespace

bool Init(void* gameAssembly) {
    if (!gameAssembly) {
        log_write<true>("[il2cpp] Init failed: null GameAssembly handle\n");
        return false;
    }

    const BindReport report = BindExports(static_cast<HMODULE>(gameAssembly));
    if (report.missingRequired > 0 || report.missingOptional > 0) {
        log_write<true>(
            "[il2cpp] BindExports: {} required, {} optional export(s) missing\n", report.missingRequired,
            report.missingOptional
        );
    }
    if (report.missingRequired > 0) {
        return false;
    }

    Domain* domain = domain_get();
    if (!domain) {
        log_write<true>("[il2cpp] Init failed: il2cpp_domain_get returned null\n");
        return false;
    }

    thread_attach(domain);
    return true;
}

} // namespace il2cpp
