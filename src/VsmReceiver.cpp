#include <ORGVirtualShadowMaps/VsmReceiver.h>

#include <string>
#include <string_view>

#include "Render/PassBuilders.h"
#include "Render/RenderGraph/ModuleBindings.h"
#include <ORGVirtualShadowMaps/VsmNames.h>

namespace org::vsm {

namespace {

org::ResourceIdentifier HostName(std::string_view logical, const org::ModuleBindings* bindings)
{
    if (bindings) {
        const auto found = bindings->resources.find(std::string(logical));
        if (found != bindings->resources.end() && !found->second.empty()) return org::ResourceIdentifier{ found->second };
    }
    return org::ResourceIdentifier{ std::string(logical) };
}

} // namespace

void DeclareReceiverReads(org::RenderPassBuilder& builder, const ReceiverReads& reads)
{
    const auto name = [&](std::string_view logical) { return HostName(logical, reads.bindings); };
    builder.ConstantBuffer(name(org::vsm::res::Frame));
    builder.ShaderResource(name(org::vsm::res::ClipmapInfo));
    builder.ShaderResource(name(org::vsm::res::SliceCameras));
    builder.ShaderResource(name(org::vsm::res::PhysicalPageInfo));
    builder.ShaderResource(name(org::vsm::res::PhysicalPages));
    builder.ShaderResource(name(org::vsm::res::PageTable), org::SrvView{ static_cast<uint32_t>(org::SRVViewType::Texture2DArrayFull) });
    if (reads.telemetry) {
        builder.UnorderedAccess(name(org::vsm::res::Stats));
        builder.UnorderedAccess(name(org::vsm::res::ReceiverHistory), org::UavView{ static_cast<uint32_t>(org::UAVViewType::Texture2DArrayFull) });
    }
}

} // namespace org::vsm
