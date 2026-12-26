#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

namespace org::modules {
class IModuleHost;
class IModulePipelineService;
class ISettingsService;
class ITelemetryService;
}

// The host services the virtual shadow map's passes use, looked up once from the host (ORGModuleServices/Modules/). Pipelines
// are required; settings and telemetry are optional (without a settings service every setting has its declared default).
namespace org::vsm {

// What a graph's physical page atlas, page info and page lists were made for.
struct PagePoolSize {
    uint32_t backingResolution = 0;
    uint32_t physicalPageCount = 0;
};

struct Services {
    org::modules::IModulePipelineService* pipelines = nullptr;
    org::modules::ISettingsService* settings = nullptr;
    org::modules::ITelemetryService* telemetry = nullptr;
    // Set by the build that made the pool, for its passes: the settings may change under a running graph, the pool does not.
    std::optional<PagePoolSize> pagePool;

    // The host's services. Throws std::invalid_argument when the host offers no pipeline service.
    static Services FromHost(org::modules::IModuleHost& host);

    org::modules::IModulePipelineService& Pipelines() const { return *pipelines; }

    // A setting's value; none when there is no settings service, no such setting, or it is of another kind (an integer
    // setting reads as a float and the other way round).
    std::optional<bool> TryGetBool(std::string_view id) const;
    std::optional<int64_t> TryGetInt(std::string_view id) const;
    std::optional<double> TryGetFloat(std::string_view id) const;

    // What the VSM reads its own settings with: the value as above, else the default the VSM declares it with
    // (ORGVirtualShadowMaps/VsmSettings.h). Throws std::logic_error naming the setting when the VSM declares none of that name and kind.
    bool GetBool(std::string_view id) const;
    int64_t GetInt(std::string_view id) const;
    double GetFloat(std::string_view id) const;
};

struct ResolutionSettings;
struct VsmResolutionConfig;

// The resolution settings (ORGVirtualShadowMaps/VsmLayout.h) as the host's settings service holds them, or their declared defaults.
ResolutionSettings ReadResolutionSettings(const Services& services);

// What a pass runs with: the current settings, with the page counts of the pool its graph has (Services::pagePool), if any. Only
// the bias follows a changed page count at once, as the host's clipmap cameras do.
VsmResolutionConfig ReadResolutionConfig(const Services& services);

} // namespace org::vsm
