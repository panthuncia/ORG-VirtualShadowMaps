#include "ORGVirtualShadowMaps/VsmServices.h"

#include "ORGVirtualShadowMaps/VsmLayout.h"
#include "ORGVirtualShadowMaps/VsmSettingNames.h"
#include "ORGVirtualShadowMaps/VsmSettings.h"

#include <stdexcept>
#include <string>
#include <variant>

#include <ORGModuleServices/Modules/ModuleHost.h>
#include <ORGModuleServices/Modules/ModulePipelineService.h>
#include <ORGModuleServices/Modules/SettingsService.h>
#include <ORGModuleServices/Modules/TelemetryService.h>

namespace org::vsm {

Services Services::FromHost(org::modules::IModuleHost& host)
{
    Services services;
    services.pipelines = host.GetService<org::modules::IModulePipelineService>();
    services.settings = host.GetService<org::modules::ISettingsService>();
    services.telemetry = host.GetService<org::modules::ITelemetryService>();
    if (!services.pipelines) {
        throw std::invalid_argument("The virtual shadow map needs a host with a pipeline service (org.modules.pipelines)");
    }
    return services;
}

std::optional<bool> Services::TryGetBool(std::string_view id) const
{
    if (!settings) return std::nullopt;
    const auto value = settings->GetSetting(id);
    if (!value) return std::nullopt;
    if (const auto* b = std::get_if<bool>(&*value)) return *b;
    return std::nullopt;
}

std::optional<int64_t> Services::TryGetInt(std::string_view id) const
{
    if (!settings) return std::nullopt;
    const auto value = settings->GetSetting(id);
    if (!value) return std::nullopt;
    if (const auto* i = std::get_if<int64_t>(&*value)) return *i;
    if (const auto* d = std::get_if<double>(&*value)) return static_cast<int64_t>(*d);
    return std::nullopt;
}

std::optional<double> Services::TryGetFloat(std::string_view id) const
{
    if (!settings) return std::nullopt;
    const auto value = settings->GetSetting(id);
    if (!value) return std::nullopt;
    if (const auto* d = std::get_if<double>(&*value)) return *d;
    if (const auto* i = std::get_if<int64_t>(&*value)) return static_cast<double>(*i);
    return std::nullopt;
}

namespace {

// The declared default of a setting the VSM reads. A setting it reads and does not declare is a defect of the module, which a
// host could only meet as an unexplained failure, so the error names it.
template <class T>
T DeclaredDefault(std::string_view id, const char* kind)
{
    if (const auto* desc = FindSettingDesc(id)) {
        if (const auto* value = std::get_if<T>(&desc->defaultValue)) return *value;
    }
    throw std::logic_error("The virtual shadow map reads the " + std::string(kind) + " setting '" + std::string(id) +
        "', which it does not declare (vsm::MakeSettingDescs)");
}

} // namespace

bool Services::GetBool(std::string_view id) const
{
    const auto value = TryGetBool(id);
    return value ? *value : DeclaredDefault<bool>(id, "bool");
}

int64_t Services::GetInt(std::string_view id) const
{
    const auto value = TryGetInt(id);
    return value ? *value : DeclaredDefault<int64_t>(id, "integer");
}

double Services::GetFloat(std::string_view id) const
{
    const auto value = TryGetFloat(id);
    return value ? *value : DeclaredDefault<double>(id, "float");
}

ResolutionSettings ReadResolutionSettings(const Services& services)
{
    return ResolutionSettings{
        .maxBackingResolution = static_cast<uint32_t>(services.GetInt(VsmDirectionalMaxBackingResolutionSettingName)),
        .maxPhysicalPages = static_cast<uint32_t>(services.GetInt(VsmDirectionalMaxPhysicalPagesSettingName)),
        .lodBias = static_cast<float>(services.GetFloat(VsmDirectionalLodBiasSettingName)),
        .autoLodBias = services.GetBool(VsmDirectionalAutoLodBiasSettingName),
        .autoLodBiasScale = static_cast<float>(services.GetFloat(VsmDirectionalAutoLodBiasScaleSettingName)),
    };
}

VsmResolutionConfig ReadResolutionConfig(const Services& services)
{
    const VsmResolutionConfig config = ResolveResolutionConfig(ReadResolutionSettings(services));
    if (!services.pagePool) return config;
    return VsmBuildResolutionConfig(config.virtualResolution, services.pagePool->physicalPageCount,
        config.directionalLodBias, services.pagePool->backingResolution);
}

} // namespace org::vsm
