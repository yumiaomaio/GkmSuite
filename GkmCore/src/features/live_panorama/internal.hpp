#pragma once

#include "il2cpp/registry.hpp"
#include "il2cpp/types.hpp"
#include "il2cpp/unity/classes.hpp"
#include "il2cpp/unity/types.hpp"

#include <cstdint>

namespace Live::Panorama {

constexpr bool kLog = true;
constexpr int32_t kPanoramaCameraTypeDrone = 2;

struct CinemachineLensSettings {
    float fieldOfView;       // +0x00
    float orthographicSize;  // +0x04
    float nearClipPlane;     // +0x08
    float farClipPlane;      // +0x0C
    float dutch;             // +0x10
    float focalLength;       // +0x14
    uint8_t orthographic;    // +0x18
    uint8_t pad0[3];
    unity::Vector2 sensorSize; // +0x1C
    uint8_t isPhysicalCam;   // +0x24
    uint8_t pad1[3];
    unity::Vector2 lensShift;  // +0x28
};
static_assert(sizeof(CinemachineLensSettings) == 0x30);

using VoidSelf_t = void (*)(void* self, const MethodInfo* method);
using PtrSelf_t = void* (*)(void* self, const MethodInfo* method);
using BoolSelf_t = bool (*)(void* self, const MethodInfo* method);
using FloatSelf_t = float (*)(void* self, const MethodInfo* method);
using VoidSelfPtr_t = void (*)(void* self, void* arg, const MethodInfo* method);
using PtrSelfPtr_t = void* (*)(void* self, void* arg, const MethodInfo* method);
using VoidSelfBool_t = void (*)(void* self, bool value, const MethodInfo* method);
using VoidSelfFloat_t = void (*)(void* self, float value, const MethodInfo* method);
using PtrStatic_t = void* (*)(const MethodInfo* method);
using TransformGetVec3_t = unity::Vector3* (*)(unity::Vector3* ret, void* self, const MethodInfo* method);
using TransformSetVec3_t = void (*)(void* self, unity::Vector3* value, const MethodInfo* method);
using DroneSetTransform_t = void (*)(void* self, unity::Vector3* position, unity::Vector3* angle, const MethodInfo* method);

inline il2cpp::AutoClass _clsPanoramaManager{"LivePanoramaCameraManager", "Campus.Live", "campus-submodule.Runtime"};
inline il2cpp::AutoClass _clsSwitchPanoramaCam{"SwitchPanoramaCamera", "Campus.Common.Panorama", "campus-submodule.Runtime"};
inline il2cpp::AutoClass _clsDroneCam{"PanoramaDroneActivityController", "Campus.Common.Panorama", "campus-submodule.Runtime"};
inline il2cpp::AutoClass _clsVcam{"CinemachineVirtualCamera", "Cinemachine", "Cinemachine"};
inline il2cpp::AutoClass _clsCollider{"Collider", "UnityEngine", "UnityEngine.PhysicsModule"};

inline il2cpp::AutoField _offMgrDroneCamera{&_clsPanoramaManager, "<DroneCamera>k__BackingField"};
inline il2cpp::AutoField _offMgrCurrentSelectCamera{&_clsPanoramaManager, "<CurrentSelectCamera>k__BackingField"};
inline il2cpp::AutoField _offSwitchVirtualCamera{&_clsSwitchPanoramaCam, "_virtualCamera"};
inline il2cpp::AutoField _offSwitchIsActive{&_clsSwitchPanoramaCam, "_isActiveCamera"};
inline il2cpp::AutoField _offSwitchInitFocusLen{&_clsSwitchPanoramaCam, "<InitialFocusLength>k__BackingField"};
inline il2cpp::AutoField _offSwitchZoomMin{&_clsSwitchPanoramaCam, "_zoomFocalLengthMin"};
inline il2cpp::AutoField _offSwitchZoomMax{&_clsSwitchPanoramaCam, "_zoomFocalLengthMax"};
inline il2cpp::AutoField _offDroneCollider{&_clsDroneCam, "_collider"};
inline il2cpp::AutoField _offDroneMinY{&_clsDroneCam, "_minY"};
inline il2cpp::AutoField _offDroneMaxY{&_clsDroneCam, "_maxY"};
inline il2cpp::AutoField _offDroneSpeed{&_clsDroneCam, "_cameraSpeed"};
inline il2cpp::AutoField _offVcamLens{&_clsVcam, "m_Lens"};

inline il2cpp::AutoMethod<PtrStatic_t> _fnGetMainCamera{&unity::classes::Camera, "get_main", 0};
inline il2cpp::AutoMethod<FloatSelf_t> _fnGetCameraFov{&unity::classes::Camera, "get_fieldOfView", 0};
inline il2cpp::AutoMethod<FloatSelf_t> _fnGetCameraFocalLength{&unity::classes::Camera, "get_focalLength", 0};
inline il2cpp::AutoMethod<TransformGetVec3_t> _fnTransformGetPos{&unity::classes::Transform, "get_position", 0};
inline il2cpp::AutoMethod<TransformGetVec3_t> _fnTransformGetEuler{&unity::classes::Transform, "get_eulerAngles", 0};
inline il2cpp::AutoMethod<TransformSetVec3_t> _fnTransformSetEuler{&unity::classes::Transform, "set_eulerAngles", 1};
inline il2cpp::AutoMethod<VoidSelfFloat_t> _fnSwitchSetZoomFocalLen{&_clsSwitchPanoramaCam, "SetZoomFocalLength", 1};
inline il2cpp::AutoMethod<DroneSetTransform_t> _fnDroneSetTransform{&_clsDroneCam, "SetTransform", 2};
inline il2cpp::AutoMethod<VoidSelfBool_t> _fnColliderSetEnabled{&_clsCollider, "set_enabled", {"System.Boolean"}};

bool TryReanchorDroneToIdol(unity::Vector3& outPos, unity::Vector3& outEuler);

void InitDroneController();
void SetLiveDroneSessionActive(bool active, void* drone = nullptr);
void ResetDroneFlightSession();
void CaptureDroneInitialPose(void* drone, bool force);
void UpdateLiveDroneFlight(void* mgr, float dt);

} // namespace Live::Panorama
