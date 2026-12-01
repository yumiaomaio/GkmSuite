#pragma once

#include "il2cpp/registry.hpp"

// Inline variables preserve one ClassReg across all TUs.
namespace unity::classes {

inline il2cpp::AutoClass Object{"Object", "UnityEngine", "UnityEngine.CoreModule"};
inline il2cpp::AutoClass Component{"Component", "UnityEngine", "UnityEngine.CoreModule"};
inline il2cpp::AutoClass GameObject{"GameObject", "UnityEngine", "UnityEngine.CoreModule"};
inline il2cpp::AutoClass Transform{"Transform", "UnityEngine", "UnityEngine.CoreModule"};
inline il2cpp::AutoClass RectTransform{"RectTransform", "UnityEngine", "UnityEngine.CoreModule"};
inline il2cpp::AutoClass Behaviour{"Behaviour", "UnityEngine", "UnityEngine.CoreModule"};
inline il2cpp::AutoClass Camera{"Camera", "UnityEngine", "UnityEngine.CoreModule"};

}
