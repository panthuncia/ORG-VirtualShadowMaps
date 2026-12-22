#include "PageManagement/VirtualShadowMapAllocatePagesPass.h"
#include "Render/PassBuilders.h"

#include <ORGVirtualShadowMaps/VsmNames.h>
#include <ORGModuleServices/Modules/ModulePipelineService.h>
#include <ORGVirtualShadowMaps/VsmLayout.h>
#include <ORGVirtualShadowMaps/VsmRootConstants.h>
#include <ORGVirtualShadowMaps/VsmSettingNames.h>
#include "Resources/Buffers/Buffer.h"
#include "Resources/PixelBuffer.h"
#include <ORGVirtualShadowMaps/RootConstants/vsmAllocateRootConstants.h>

namespace org::vsm {

VirtualShadowMapAllocatePagesPass::VirtualShadowMapAllocatePagesPass(
    org::vsm::Services services,
    std::shared_ptr<org::Buffer> allocationRequestsBuffer,
    std::shared_ptr<org::Buffer> allocationCountBuffer,
    std::shared_ptr<org::Buffer> indirectArgsBuffer,
    std::shared_ptr<org::Buffer> clipmapInfoBuffer,
    std::shared_ptr<org::PixelBuffer> pageTableTexture,
    std::shared_ptr<org::Buffer> pageMetadataBuffer,
    std::shared_ptr<org::Buffer> dirtyPageFlagsBuffer,
    std::shared_ptr<org::Buffer> freePhysicalPagesBuffer,
    std::shared_ptr<org::Buffer> reusablePhysicalPagesBuffer,
    std::shared_ptr<org::Buffer> pageListHeaderBuffer,
    std::shared_ptr<org::Buffer> statsBuffer)
    : m_services(services)
    , m_allocationRequestsBuffer(std::move(allocationRequestsBuffer))
    , m_allocationCountBuffer(std::move(allocationCountBuffer))
    , m_indirectArgsBuffer(std::move(indirectArgsBuffer))
    , m_clipmapInfoBuffer(std::move(clipmapInfoBuffer))
    , m_pageTableTexture(std::move(pageTableTexture))
    , m_pageMetadataBuffer(std::move(pageMetadataBuffer))
    , m_dirtyPageFlagsBuffer(std::move(dirtyPageFlagsBuffer))
    , m_freePhysicalPagesBuffer(std::move(freePhysicalPagesBuffer))
    , m_reusablePhysicalPagesBuffer(std::move(reusablePhysicalPagesBuffer))
    , m_pageListHeaderBuffer(std::move(pageListHeaderBuffer))
    , m_statsBuffer(std::move(statsBuffer))
{
}

VirtualShadowMapAllocatePagesBindings VirtualShadowMapAllocatePagesPass::Declare(org::PassBuilder& builder)
{
    builder.PreferQueue(org::QueueKind::Compute).AutomaticQueueAssignment();
    builder.ConstantBuffer(org::vsm::res::Frame);
    org::modules::CommandSignatureDesc signature;
    signature.args = {{.kind = rhi::IndirectArgKind::Dispatch}};
    signature.byteStride = sizeof(org::vsm::DispatchIndirectCommand);
    signature.name = "CLod.VirtualShadow.AllocatePages.Signature";
    return {m_services.Pipelines().DeclarePipeline(org::modules::ComputePipeline(L"VsmShaders/vsmPageManagement.hlsl",
                L"VsmAllocatePagesCSMain", "CLod.VirtualShadow.AllocatePages.PSO")),
        m_services.Pipelines().DeclareCommandSignature(signature), builder.ShaderResource(m_allocationRequestsBuffer), builder.ShaderResource(m_allocationCountBuffer),
        builder.IndirectArguments(m_indirectArgsBuffer), builder.ShaderResource(m_clipmapInfoBuffer),
        builder.UnorderedAccess(m_pageTableTexture, {static_cast<uint32_t>(org::UAVViewType::Texture2DArrayFull)}), builder.UnorderedAccess(m_pageMetadataBuffer),
        builder.UnorderedAccess(m_dirtyPageFlagsBuffer), builder.ShaderResource(m_freePhysicalPagesBuffer),
        builder.ShaderResource(m_reusablePhysicalPagesBuffer), builder.ShaderResource(m_pageListHeaderBuffer),
        builder.UnorderedAccess(m_statsBuffer)};
}

VirtualShadowMapAllocatePagesFrame VirtualShadowMapAllocatePagesPass::Prepare(
    const VirtualShadowMapAllocatePagesBindings&, const org::PassPrepareContext&) const {
    const auto config = org::vsm::ResolveResolutionConfig(org::vsm::ReadResolutionSettings(m_services));
    return {config.pageTableResolution, config.maxPhysicalPages,
        static_cast<uint32_t>(m_services.GetInt(VsmDirectionalPageRenderBudgetSettingName))};
}

void VirtualShadowMapAllocatePagesPass::Record(const VirtualShadowMapAllocatePagesBindings& bindings,
    const VirtualShadowMapAllocatePagesFrame& frame, org::PassRecordContext& recording) {
    org::modules::record::MiscConstants constants{};
    constants[VSM_ALLOCATE_REQUESTS_DESCRIPTOR_INDEX] = recording.Index(bindings.requests);
    constants[VSM_ALLOCATE_REQUEST_COUNT_DESCRIPTOR_INDEX] = recording.Index(bindings.requestCount);
    constants[VSM_ALLOCATE_PAGE_TABLE_DESCRIPTOR_INDEX] = recording.Index(bindings.pageTable);
    constants[VSM_ALLOCATE_PAGE_METADATA_DESCRIPTOR_INDEX] = recording.Index(bindings.pageMetadata);
    constants[VSM_ALLOCATE_DIRTY_FLAGS_DESCRIPTOR_INDEX] = recording.Index(bindings.dirtyFlags);
    constants[VSM_ALLOCATE_FREE_PAGES_DESCRIPTOR_INDEX] = recording.Index(bindings.freePages);
    constants[VSM_ALLOCATE_REUSABLE_PAGES_DESCRIPTOR_INDEX] = recording.Index(bindings.reusablePages);
    constants[VSM_ALLOCATE_PAGE_LIST_HEADER_DESCRIPTOR_INDEX] = recording.Index(bindings.header);
    constants[VSM_ALLOCATE_CLIPMAP_INFO_DESCRIPTOR_INDEX] = recording.Index(bindings.clipmapInfo);
    constants[VSM_ALLOCATE_PAGE_TABLE_RESOLUTION] = frame.pageTableResolution;
    constants[VSM_ALLOCATE_CLIPMAP_COUNT] = VsmMaxSliceCount;
    constants[VSM_ALLOCATE_PHYSICAL_PAGE_COUNT] = frame.maxPhysicalPages;
    constants[VSM_ALLOCATE_PAGE_RENDER_BUDGET] = frame.pageRenderBudget;
    constants[VSM_ALLOCATE_STATS_DESCRIPTOR_INDEX] = recording.Index(bindings.stats);
    org::modules::record::DispatchComputeIndirect(recording, bindings.pipeline, constants, bindings.commandSignature,
        bindings.indirectArgs);
}

} // namespace org::vsm
