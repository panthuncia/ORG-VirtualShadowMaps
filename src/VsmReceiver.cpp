#include <VSM/VsmReceiver.h>

#include <string>
#include <string_view>

#include "Render/PassBuilders.h"
#include "Render/RenderGraph/ModuleBindings.h"
#include <VSM/VsmNames.h>

namespace vsm {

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
    builder.ConstantBuffer(name(Vsm::Frame));
    builder.ShaderResource(name(Vsm::ClipmapInfo));
    builder.ShaderResource(name(Vsm::SliceCameras));
    builder.ShaderResource(name(Vsm::PhysicalPageInfo));
    builder.ShaderResource(name(Vsm::PhysicalPages));
    builder.ShaderResource(name(Vsm::PageTable), org::SrvView{ static_cast<uint32_t>(org::SRVViewType::Texture2DArrayFull) });
    if (reads.telemetry) {
        builder.UnorderedAccess(name(Vsm::Stats));
        builder.UnorderedAccess(name(Vsm::ReceiverHistory), org::UavView{ static_cast<uint32_t>(org::UAVViewType::Texture2DArrayFull) });
    }
}

} // namespace vsm
