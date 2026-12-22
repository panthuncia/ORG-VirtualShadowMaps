#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

#include <ORGModuleServices/Modules/SettingsService.h>

// Every setting the VSM reads, declared by it: the shadow map's own (its resolution, page budgets, caching and level of detail
// biases) and the receiver's, SMRT (soft shadows from rays traced through the shadow map) and the adaptive receiver trace (a
// screen trace that finds where a ray leaves the receiver). Names are in ORGVirtualShadowMaps/VsmSettingNames.h. The setup reads the receiver's
// each frame into org::vsm::res::Frame, where receivers read them.
//
// These declarations are the only place the defaults are given: a host without a settings service, or one that refuses a
// setting, gets them (Services::GetBool ...), and a module that offers the same settings in its own table takes them from
// FindSettingDesc.
namespace org::vsm {

struct Services;

// Every setting the VSM declares, with its default, range, category and description. A host that keeps its own typed settings
// registers these under the same names before the VSM is built (an Int is a uint32_t count, except
// VsmSkinnedShadowDynamicClipmapCountOverrideSettingName, whose minimum is -1: an int32_t).
std::vector<org::modules::SettingDesc> MakeSettingDescs();

// The declaration of one of them, valid until exit; null when the VSM declares no such setting.
const org::modules::SettingDesc* FindSettingDesc(std::string_view id);

// Registers MakeSettingDescs through the host's settings service, if it has one: a setting the host already holds keeps its
// value. Returns how many the service refused, each logged by name; those read as their declared defaults.
size_t RegisterSettings(const Services& services);

// The receiver's settings for a frame, clamped as receivers use them. A missing setting reads as its default.
struct ReceiverSettings {
    uint32_t smrtRayCount = 0u;       // rays per pixel; 0 is off (at most 0xFFFF)
    uint32_t smrtSamplesPerRay = 0u;  // at most 0xFFFF
    float smrtMaxRayAngleFromLightDegrees = 0.0f;
    float smrtMaxLateralTexels = 0.0f;
    float smrtMaxTraceDistanceWorld = 0.0f;
    float smrtRayLengthScale = 0.0f;
    bool receiverTraceEnabled = false;
    uint32_t receiverTraceSampleCount = 1u;  // 1 to 32
    float receiverTraceMaxDistanceWorld = 0.0f;  // the rest at least 0
    float receiverTraceUncertaintyScale = 0.0f;
    float receiverTraceDepthSafetyScale = 0.0f;
};
ReceiverSettings ReadReceiverSettings(const Services& services);

} // namespace org::vsm
