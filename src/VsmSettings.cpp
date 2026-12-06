#include <VSM/VsmSettings.h>

#include <algorithm>

#include <VSM/VsmLayout.h>
#include <VSM/VsmServices.h>
#include <VSM/VsmSettingNames.h>

namespace vsm {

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

} // namespace

std::vector<org::modules::SettingDesc> MakeSettingDescs()
{
    return {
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

size_t RegisterSettings(const Services& services)
{
    if (!services.settings) return 0u;
    size_t refused = 0u;
    for (const auto& desc : MakeSettingDescs()) {
        if (!services.settings->RegisterSetting(desc)) ++refused;
    }
    return refused;
}

ReceiverSettings ReadReceiverSettings(const Services& services)
{
    const auto count = [&](const char* id, uint32_t fallback) {
        const int64_t value = services.TryGetInt(id).value_or(fallback);
        return static_cast<uint32_t>(std::clamp<int64_t>(value, 0, 0xFFFFFFFFll));
    };
    const auto real = [&](const char* id, float fallback) {
        return static_cast<float>(services.TryGetFloat(id).value_or(fallback));
    };
    ReceiverSettings result;
    result.smrtRayCount = (std::min)(count(VsmDirectionalSmrtRayCountDirectionalSettingName, VsmDefaultSmrtRayCountDirectional), 0xFFFFu);
    result.smrtSamplesPerRay =
        (std::min)(count(VsmDirectionalSmrtSamplesPerRayDirectionalSettingName, VsmDefaultSmrtSamplesPerRayDirectional), 0xFFFFu);
    result.smrtMaxRayAngleFromLightDegrees =
        real(VsmDirectionalSmrtMaxRayAngleFromLightDegreesSettingName, VsmDefaultSmrtMaxRayAngleFromLightDegrees);
    result.smrtMaxLateralTexels = real(VsmDirectionalSmrtMaxLateralTexelsSettingName, VsmDefaultSmrtMaxLateralTexels);
    result.smrtMaxTraceDistanceWorld = real(VsmDirectionalSmrtMaxTraceDistanceWorldSettingName, VsmDefaultSmrtMaxTraceDistanceWorld);
    result.smrtRayLengthScale = real(VsmDirectionalSmrtRayLengthScaleDirectionalSettingName, VsmDefaultSmrtRayLengthScaleDirectional);
    result.receiverTraceEnabled =
        services.TryGetBool(VsmDirectionalReceiverTraceEnabledSettingName).value_or(VsmDefaultReceiverTraceEnabled);
    result.receiverTraceSampleCount =
        std::clamp(count(VsmDirectionalReceiverTraceSampleCountSettingName, VsmDefaultReceiverTraceSampleCount), 1u, 32u);
    result.receiverTraceMaxDistanceWorld =
        (std::max)(real(VsmDirectionalReceiverTraceMaxDistanceWorldSettingName, VsmDefaultReceiverTraceMaxDistanceWorld), 0.0f);
    result.receiverTraceUncertaintyScale =
        (std::max)(real(VsmDirectionalReceiverTraceUncertaintyScaleSettingName, VsmDefaultReceiverTraceUncertaintyScale), 0.0f);
    result.receiverTraceDepthSafetyScale =
        (std::max)(real(VsmDirectionalReceiverTraceDepthSafetyScaleSettingName, VsmDefaultReceiverTraceDepthSafetyScale), 0.0f);
    return result;
}

} // namespace vsm
