#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "ORGVirtualShadowMaps/VsmFrame.h"
#include "ORGVirtualShadowMaps/VsmUpgrades.h"

namespace org { class Resource; }
namespace org::modules { class IModuleHost; }

// What one frame build's virtual shadow map is made from.
namespace org::vsm {

class WriterRegistry;
class State;
struct DirectionalAtlas;

// The buffers a host's diagnostics look the VSM's up by. Every other resource is published under no name.
enum class DiagnosticBuffer : uint8_t {
    None,
    Stats,        // VsmStats (ORGVirtualShadowMaps/VsmLayout.h)
    Frame,        // VsmFrameInfo (org::vsm::res::Frame)
};

// Lists one of the build's resources in the host's diagnostics, under its name and, for some, a buffer name.
using PublishResource = std::function<void(const std::shared_ptr<org::Resource>& resource, DiagnosticBuffer buffer)>;

struct BuildOptions {
    // The build's writers, gathered in registration order (BasicRenderer: FrameBuildOutputs::virtualShadowCasters; the CLod
    // shadow variant registers itself first).
    std::shared_ptr<WriterRegistry> writers;
    // The host's persistent atlas for this build (org::vsm::EnsureDirectionalAtlas). Without one that matches the build's settings,
    // the build makes its own.
    std::shared_ptr<const DirectionalAtlas> directionalVsm;
    // The page upgrade requests the VSM admits (CLod streaming's: CLodVirtualShadowUpgrades). Empty: none.
    UpgradeQueue upgrades;
    // The host passes that read the shadow map this frame: the VSM's last pass runs before each of them that the graph has.
    std::vector<std::string> receiverPasses;
    // The host whose services the VSM uses (ORGVirtualShadowMaps/VsmServices.h): its pipelines (required) and settings.
    org::modules::IModuleHost* host = nullptr;
    // The folder the host staged the VSM's shaders in (vsm_stage_module_shaders), which the build registers as the VSM's shader
    // root (kShaderPrefix, ORGVirtualShadowMaps/VsmNames.h) with the host's pipeline service. Empty: the host registered the root itself.
    std::filesystem::path shaderDirectory;
    // The VSM's state (ORGVirtualShadowMaps/VsmTypes.h), shared with its writers: the writer registry's. Without one the build makes its own.
    std::shared_ptr<State> state;
    // Where the build lists its resources for the host's diagnostics. Empty: nowhere.
    PublishResource publishResource;
};

} // namespace org::vsm
