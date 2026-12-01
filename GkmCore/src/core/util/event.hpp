#pragma once

#include "core/util/log.hpp"

#include <algorithm>
#include <atomic>
#include <vector>

inline std::atomic eventsFrozen{false};

inline void FreezeEvents() { eventsFrozen.store(true, std::memory_order_release); }
inline bool EventsFrozen() { return eventsFrozen.load(std::memory_order_acquire); }

template <typename Fn>
class Event;

template <typename... Args>
class Event<void(Args...)> {
public:
    using Callback = void (*)(Args...);

    // priority: higher runs first (default 0)
    void subscribe(Callback fn, int priority = 0) {
        if (!fn) return;
        if (EventsFrozen()) {
            log_write<true>(L"[events] subscribe after freeze — ignored\n");
            return;
        }
        auto it = std::lower_bound(
            handlers_.begin(), handlers_.end(), priority,
            [](const Handler& h, int p) { return h.priority > p; }
        );
        handlers_.insert(it, Handler{.fn = fn, .priority = priority});
    }

    void publish(Args... args) const {
        if (!EventsFrozen()) return;
        for (const auto& h : handlers_) {
            h.fn(args...);
        }
    }

private:
    struct Handler {
        Callback fn;
        int priority;
    };

    std::vector<Handler> handlers_;
};
