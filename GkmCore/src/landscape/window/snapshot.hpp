#pragma once

#include <windows.h>
#include "core/util/platform.hpp"

namespace Window {

class Snapshot {
public:
    bool has() const { return has_; }
    void capture();

    enum class Validate { Ok, Recaptured, Blocked };
    Validate revalidate();
    RectSize restore(bool liveSwap);

private:
    static bool IsPortraitAspect(const RECT& rect);

    LONG_PTR style_ = 0;
    LONG_PTR exStyle_ = 0;
    RECT rect_{};
    RECT clientRect_{};
    bool has_ = false;
};

} // namespace Window
