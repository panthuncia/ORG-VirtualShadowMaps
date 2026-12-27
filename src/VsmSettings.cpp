#include <ORGVirtualShadowMaps/VsmSettings.h>

#include <algorithm>

#include <spdlog/spdlog.h>

#include <ORGVirtualShadowMaps/VsmLayout.h>
#include <ORGVirtualShadowMaps/VsmLightDirection.h>
#include <ORGVirtualShadowMaps/VsmServices.h>
#include <ORGVirtualShadowMaps/VsmSettingNames.h>

namespace org::vsm {

namespace {

constexpr const char* kShadows = "Shadows";

org::modules::SettingDesc Desc(const char* id, org::modules::SettingType type, org::modules::SettingValue value, const char* description)
{
    org::modules::SettingDesc desc;
    desc.id = id;
    desc.type = type;
    desc.defaultValue = std::move(value);
    if (type == org::modules::SettingType::Int) desc.minimum = 0.0;
    desc.category = kShadows;
    desc.description = description;
    return desc;
}

org::modules::SettingDesc Count(const char* id, uint32_t value, const char* description)
{
    return Desc(id, org::modules::SettingType::Int, org::modules::SettingValue{ static_cast<int64_t>(value) }, description);
}

org::modules::SettingDesc Real(const char* id, float value, const char* description)
{
    return Desc(id, org::modules::SettingType::Float, org::modules::SettingValue{ static_cast<double>(value) }, description);
}

org::modules::SettingDesc Flag(const char* id, bool value, const char* description)
{
    return Desc(id, org::modules::SettingType::Bool, org::modules::SettingValue{ value }, description);
}

org::modules::SettingDesc LightStep()
{
    auto desc = Real(VsmDirectionalLightStepDegreesSettingName, VsmDefaultDirectionalLightStepDegrees,
        "How far the sun turns before its shadows are rendered again, degrees; 0 follows it exactly.");
    desc.minimum = 0.0;
    desc.maximum = kMaxLightStepDegrees;
    return desc;
}

org::modules::SettingDesc SkinnedClipmapOverride()
{
    auto desc = Desc(VsmSkinnedShadowDynamicClipmapCountOverrideSettingName, org::modules::SettingType::Int,
        org::modules::SettingValue{ int64_t{ -1 } }, "Clipmaps the dynamic skinned shadow casters render into; -1 keeps the computed count.");
    desc.minimum = -1.0;
    return desc;
}

} // namespace

std::vector<org::modules::SettingDesc> MakeSettingDescs()
{
    return {
        Flag(VsmDisableVirtualShadowPageCachingSettingName, false, "Re-renders every virtual shadow page each frame."),
        Count(VsmDirectionalMaxBackingResolutionSettingName, VsmDefaultBackingResolution, "Directional VSM backing resolution."),
        Count(VsmDirectionalMaxPhysicalPagesSettingName, 4096u, "Directional VSM physical pages."),
        Real(VsmDirectionalLodBiasSettingName, VsmDefaultDirectionalLodBias, "Directional VSM texel density bias, in mips. With the automatic bias it adds up to at least 0."),
        Flag(VsmDirectionalAutoLodBiasSettingName, true, "Automatic directional VSM LOD bias from the page budget."),
        Real(VsmDirectionalAutoLodBiasScaleSettingName, 1.0f, "Scale of the automatic bias."),
        Count(VsmDirectionalPageRenderBudgetSettingName, 500u, "New and invalidated pages rendered per frame; 0 is unlimited."),
        Count(VsmDirectionalUpgradePageRenderBudgetSettingName, 500u, "Pages re-rendered per frame for upgrades; 0 is unlimited."),
        Count(VsmUpgradeCooldownFramesSettingName, 8u, "Frames a page waits before an upgrade renders it again; 0 disables."),
        Count(VsmDirectionalReceiverSubpageModeSettingName, VsmReceiverSubpageModeOff, "Receiver subpage mode."),
        Flag(VsmDirectionalDynamicContentFilterSettingName, false, "Filters dynamic content from the directional VSM."),
        LightStep(),
        Real(VsmLocalLodBiasSettingName, VsmDefaultLocalLodBias, "Local VSM LOD bias, mips."),
        Real(VsmLocalMovingLodBiasSettingName, VsmDefaultLocalMovingLodBias, "Local VSM coarsening for moving lights, mips."),
        Flag(VsmLocalForceInvalidateSettingName, false, "Invalidates every local VSM face each frame."),
        SkinnedClipmapOverride(),
        Count(VsmDirectionalSmrtRayCountDirectionalSettingName, VsmDefaultSmrtRayCountDirectional, "SMRT rays per pixel."),
        Count(VsmDirectionalSmrtSamplesPerRayDirectionalSettingName, VsmDefaultSmrtSamplesPerRayDirectional, "SMRT samples per ray."),
        Real(VsmDirectionalSmrtMaxRayAngleFromLightDegreesSettingName, VsmDefaultSmrtMaxRayAngleFromLightDegrees,
            "SMRT maximum ray angle from the light, degrees."),
        Real(VsmDirectionalSmrtRayLengthScaleDirectionalSettingName, VsmDefaultSmrtRayLengthScaleDirectional, "SMRT ray length scale."),
        Real(VsmDirectionalSmrtMaxTraceDistanceWorldSettingName, VsmDefaultSmrtMaxTraceDistanceWorld,
            "SMRT maximum trace distance, world units."),
        Real(VsmDirectionalSmrtMaxLateralTexelsSettingName, VsmDefaultSmrtMaxLateralTexels, "SMRT maximum lateral distance, texels."),
        Flag(VsmDirectionalReceiverTraceEnabledSettingName, VsmDefaultReceiverTraceEnabled, "Adaptive receiver screen trace."),
        Count(VsmDirectionalReceiverTraceSampleCountSettingName, VsmDefaultReceiverTraceSampleCount, "Receiver trace samples."),
        Real(VsmDirectionalReceiverTraceMaxDistanceWorldSettingName, VsmDefaultReceiverTraceMaxDistanceWorld,
            "Receiver trace distance cap, world units."),
        Real(VsmDirectionalReceiverTraceUncertaintyScaleSettingName, VsmDefaultReceiverTraceUncertaintyScale,
            "Receiver trace uncertainty scale."),
        Real(VsmDirectionalReceiverTraceDepthSafetyScaleSettingName, VsmDefaultReceiverTraceDepthSafetyScale,
            "Receiver trace depth safety scale."),
    };
}

const org::modules::SettingDesc* FindSettingDesc(std::string_view id)
{
    static const std::vector<org::modules::SettingDesc> descs = MakeSettingDescs();
    const auto found = std::find_if(descs.begin(), descs.end(), [&](const auto& desc) { return desc.id == id; });
    return found == descs.end() ? nullptr : &*found;
}

size_t RegisterSettings(const Services& services)
{
    if (!services.settings) return 0u;
    size_t refused = 0u;
    for (const auto& desc : MakeSettingDescs()) {
        if (services.settings->RegisterSetting(desc)) continue;
        ++refused;
        spdlog::warn("VSM setting '{}' was refused by the module host", desc.id);
    }
    return refused;
}

ReceiverSettings ReadReceiverSettings(const Services& services)
{
    const auto count = [&](const char* id) { return static_cast<uint32_t>(std::clamp<int64_t>(services.GetInt(id), 0, 0xFFFFFFFFll)); };
    const auto real = [&](const char* id) { return static_cast<float>(services.GetFloat(id)); };
    ReceiverSettings result;
    result.smrtRayCount = (std::min)(count(VsmDirectionalSmrtRayCountDirectionalSettingName), 0xFFFFu);
    result.smrtSamplesPerRay = (std::min)(count(VsmDirectionalSmrtSamplesPerRayDirectionalSettingName), 0xFFFFu);
    result.smrtMaxRayAngleFromLightDegrees = real(VsmDirectionalSmrtMaxRayAngleFromLightDegreesSettingName);
    result.smrtMaxLateralTexels = real(VsmDirectionalSmrtMaxLateralTexelsSettingName);
    result.smrtMaxTraceDistanceWorld = real(VsmDirectionalSmrtMaxTraceDistanceWorldSettingName);
    result.smrtRayLengthScale = real(VsmDirectionalSmrtRayLengthScaleDirectionalSettingName);
    result.receiverTraceEnabled = services.GetBool(VsmDirectionalReceiverTraceEnabledSettingName);
    result.receiverTraceSampleCount = std::clamp(count(VsmDirectionalReceiverTraceSampleCountSettingName), 1u, 32u);
    result.receiverTraceMaxDistanceWorld = (std::max)(real(VsmDirectionalReceiverTraceMaxDistanceWorldSettingName), 0.0f);
    result.receiverTraceUncertaintyScale = (std::max)(real(VsmDirectionalReceiverTraceUncertaintyScaleSettingName), 0.0f);
    result.receiverTraceDepthSafetyScale = (std::max)(real(VsmDirectionalReceiverTraceDepthSafetyScaleSettingName), 0.0f);
    return result;
}

} // namespace org::vsm
