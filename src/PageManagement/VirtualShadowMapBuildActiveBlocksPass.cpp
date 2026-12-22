#include "PageManagement/VirtualShadowMapBuildActiveBlocksPass.h"
#include "Render/PassBuilders.h"

#include <ORGVirtualShadowMaps/VsmNames.h>
#include <ORGModuleServices/Modules/ModulePipelineService.h>
#include <ORGVirtualShadowMaps/VsmLayout.h>
#include <ORGVirtualShadowMaps/VsmRootConstants.h>
#include <ORGVirtualShadowMaps/VsmSettingNames.h>
#include "Resources/Buffers/Buffer.h"
#include "Resources/PixelBuffer.h"
#include <ORGVirtualShadowMaps/RootConstants/vsmBuildActiveBlocksRootConstants.h>

namespace org::vsm {

VirtualShadowMapBuildActiveBlocksPass::VirtualShadowMapBuildActiveBlocksPass(
    org::vsm::Services services,
    std::shared_ptr<org::PixelBuffer> pageTableTexture,
    std::shared_ptr<org::Buffer> clipmapInfoBuffer,
    std::shared_ptr<org::Buffer> activeBlockMetadataBuffer,
    bool dynamicPages)
    : m_services(services)
    , m_pageTableTexture(std::move(pageTableTexture))
    , m_clipmapInfoBuffer(std::move(clipmapInfoBuffer))
    , m_activeBlockMetadataBuffer(std::move(activeBlockMetadataBuffer))
    , m_dynamicPages(dynamicPages)
{
}

VirtualShadowMapBuildActiveBlocksBindings VirtualShadowMapBuildActiveBlocksPass::Declare(org::PassBuilder& builder)
{
    builder.PreferQueue(org::QueueKind::Compute).AutomaticQueueAssignment();
    builder.ConstantBuffer(org::vsm::res::Frame);
    return {m_services.Pipelines().DeclarePipeline(org::modules::ComputePipeline(L"VsmShaders/vsmPageManagement.hlsl",
                L"VsmBuildActiveBlocksCSMain", "CLod.VirtualShadow.BuildActiveBlocks.PSO",
                {{L"CLOD_VSM_TWO_LAYER_ACTIVE_BLOCKS_VERSION", L"2"}})),
        builder.ShaderResource(m_pageTableTexture, {static_cast<uint32_t>(org::SRVViewType::Texture2DArrayFull)}),
        builder.ShaderResource(m_clipmapInfoBuffer),
        builder.UnorderedAccess(m_activeBlockMetadataBuffer), m_dynamicPages};
}

void VirtualShadowMapBuildActiveBlocksPass::Record(const VirtualShadowMapBuildActiveBlocksBindings& bindings,
    org::PassRecordContext& recording) {
    org::modules::record::MiscConstants constants{};
    constants[VSM_BUILD_ACTIVE_BLOCKS_PAGE_TABLE_DESCRIPTOR_INDEX] = recording.Index(bindings.pageTable);
    constants[VSM_BUILD_ACTIVE_BLOCKS_CLIPMAP_INFO_DESCRIPTOR_INDEX] = recording.Index(bindings.clipmapInfo);
    constants[VSM_BUILD_ACTIVE_BLOCKS_OUTPUT_DESCRIPTOR_INDEX] = recording.Index(bindings.output);
    constants[VSM_BUILD_ACTIVE_BLOCKS_COUNT] = VsmMaxMarkedBlockCount;
    constants[VSM_BUILD_ACTIVE_BLOCKS_DYNAMIC] = bindings.dynamicPages ? 1u : 0u;
    org::modules::record::DispatchCompute(recording, bindings.pipeline, constants, (VsmMaxMarkedBlockCount + 63u) / 64u);
}

} // namespace org::vsm
