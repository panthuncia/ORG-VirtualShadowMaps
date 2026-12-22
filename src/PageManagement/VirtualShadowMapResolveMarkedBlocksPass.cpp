#include "PageManagement/VirtualShadowMapResolveMarkedBlocksPass.h"
#include "Render/PassBuilders.h"

#include <algorithm>

#include <ORGModuleServices/Modules/ModulePipelineService.h>
#include <ORGVirtualShadowMaps/VsmFrame.h>
#include <ORGVirtualShadowMaps/VsmLayout.h>
#include <ORGVirtualShadowMaps/VsmRootConstants.h>
#include <ORGVirtualShadowMaps/VsmSettingNames.h>
#include "Resources/Buffers/Buffer.h"
#include "Resources/PixelBuffer.h"
#include <ORGVirtualShadowMaps/RootConstants/vsmResolveMarkedBlocksRootConstants.h>

namespace org::vsm {

VirtualShadowMapResolveMarkedBlocksPass::VirtualShadowMapResolveMarkedBlocksPass(
    org::vsm::Services services,
    std::shared_ptr<org::Buffer> markedBlocksMaskBuffer,
    std::shared_ptr<org::Buffer> markedBlocksListBuffer,
    std::shared_ptr<org::Buffer> markedBlocksCountBuffer,
    std::shared_ptr<org::Buffer> allocationRequestsBuffer,
    std::shared_ptr<org::Buffer> allocationCountBuffer,
    std::shared_ptr<org::Buffer> clipmapInfoBuffer,
    std::shared_ptr<org::PixelBuffer> pageTableTexture,
    std::shared_ptr<org::Buffer> dirtyPageFlagsBuffer,
    std::shared_ptr<org::Buffer> pageMetadataBuffer,
    std::shared_ptr<org::Buffer> statsBuffer)
    : m_services(services)
    , m_markedBlocksMaskBuffer(std::move(markedBlocksMaskBuffer))
    , m_markedBlocksListBuffer(std::move(markedBlocksListBuffer))
    , m_markedBlocksCountBuffer(std::move(markedBlocksCountBuffer))
    , m_allocationRequestsBuffer(std::move(allocationRequestsBuffer))
    , m_allocationCountBuffer(std::move(allocationCountBuffer))
    , m_clipmapInfoBuffer(std::move(clipmapInfoBuffer))
    , m_pageTableTexture(std::move(pageTableTexture))
    , m_dirtyPageFlagsBuffer(std::move(dirtyPageFlagsBuffer))
    , m_pageMetadataBuffer(std::move(pageMetadataBuffer))
    , m_statsBuffer(std::move(statsBuffer))
{
}

VirtualShadowMapResolveMarkedBlocksBindings VirtualShadowMapResolveMarkedBlocksPass::Declare(org::PassBuilder& builder)
{
    builder.PreferQueue(org::QueueKind::Compute).AutomaticQueueAssignment();
    return {m_services.Pipelines().DeclarePipeline(org::modules::ComputePipeline(L"VsmShaders/vsmPageManagement.hlsl",
                L"VsmResolveMarkedBlocksCSMain", "CLod.VirtualShadow.ResolveMarkedBlocks.PSO")),
        builder.ShaderResource(m_markedBlocksMaskBuffer), builder.ShaderResource(m_markedBlocksListBuffer),
        builder.ShaderResource(m_markedBlocksCountBuffer), builder.UnorderedAccess(m_allocationRequestsBuffer),
        builder.UnorderedAccess(m_allocationCountBuffer), builder.ShaderResource(m_clipmapInfoBuffer),
        builder.UnorderedAccess(m_pageTableTexture, {static_cast<uint32_t>(org::UAVViewType::Texture2DArrayFull)}), builder.UnorderedAccess(m_dirtyPageFlagsBuffer),
        builder.UnorderedAccess(m_pageMetadataBuffer), builder.UnorderedAccess(m_statsBuffer)};
}

void VirtualShadowMapResolveMarkedBlocksPass::Initialize() {}

void VirtualShadowMapResolveMarkedBlocksPass::Update(const org::UpdateExecutionContext& executionContext)
{
    const auto frame = org::vsm::ReadFrame(executionContext.hostData);
    m_activeClipmapCount = (std::min)(frame ? frame->directionalClipmapCount : 0u, VsmMaxSupportedClipmapCount);
}

VirtualShadowMapResolveMarkedBlocksFrame VirtualShadowMapResolveMarkedBlocksPass::Prepare(
    const VirtualShadowMapResolveMarkedBlocksBindings&, const org::PassPrepareContext&) const {
    return {m_activeClipmapCount, org::vsm::ResolveResolutionConfig(org::vsm::ReadResolutionSettings(m_services)).maxAllocationRequests};
}

void VirtualShadowMapResolveMarkedBlocksPass::ShutdownPass() {}

void VirtualShadowMapResolveMarkedBlocksPass::Record(const VirtualShadowMapResolveMarkedBlocksBindings& bindings,
    const VirtualShadowMapResolveMarkedBlocksFrame& frame, org::PassRecordContext& recording) {
    org::modules::record::MiscConstants constants{};
    constants[VSM_RESOLVE_MARKED_BLOCKS_MASK_DESCRIPTOR_INDEX] = recording.Index(bindings.mask);
    constants[VSM_RESOLVE_MARKED_BLOCKS_LIST_DESCRIPTOR_INDEX] = recording.Index(bindings.list);
    constants[VSM_RESOLVE_MARKED_BLOCKS_COUNT_DESCRIPTOR_INDEX] = recording.Index(bindings.count);
    constants[VSM_RESOLVE_MARKED_BLOCKS_REQUESTS_DESCRIPTOR_INDEX] = recording.Index(bindings.requests);
    constants[VSM_RESOLVE_MARKED_BLOCKS_REQUEST_COUNT_DESCRIPTOR_INDEX] = recording.Index(bindings.requestCount);
    constants[VSM_RESOLVE_MARKED_BLOCKS_PAGE_TABLE_DESCRIPTOR_INDEX] = recording.Index(bindings.pageTable);
    constants[VSM_RESOLVE_MARKED_BLOCKS_DIRTY_FLAGS_DESCRIPTOR_INDEX] = recording.Index(bindings.dirtyFlags);
    constants[VSM_RESOLVE_MARKED_BLOCKS_PAGE_METADATA_DESCRIPTOR_INDEX] = recording.Index(bindings.pageMetadata);
    constants[VSM_RESOLVE_MARKED_BLOCKS_STATS_DESCRIPTOR_INDEX] = recording.Index(bindings.stats);
    constants[VSM_RESOLVE_MARKED_BLOCKS_ACTIVE_CLIPMAP_COUNT] = frame.activeClipmapCount;
    constants[VSM_RESOLVE_MARKED_BLOCKS_CLIPMAP_INFO_DESCRIPTOR_INDEX] = recording.Index(bindings.clipmapData);
    constants[VSM_RESOLVE_MARKED_BLOCKS_MAX_REQUEST_COUNT] = frame.maxAllocationRequests;
    org::modules::record::DispatchCompute(recording, bindings.pipeline, constants, (VsmMaxMarkedBlockCount + 63u) / 64u);
}

} // namespace org::vsm
