#include "PageManagement/VirtualShadowMapDeduplicatePredictedPagesPass.h"
#include "Render/PassBuilders.h"

#include <ORGVirtualShadowMaps/VsmNames.h>
#include <ORGModuleServices/Modules/ModulePipelineService.h>
#include <ORGVirtualShadowMaps/VsmLayout.h>
#include <ORGVirtualShadowMaps/VsmRootConstants.h>
#include <ORGVirtualShadowMaps/VsmSettingNames.h>
#include "Resources/Buffers/Buffer.h"
#include "Resources/PixelBuffer.h"

#include <ORGVirtualShadowMaps/RootConstants/vsmDeduplicatePredictedPagesRootConstants.h>
#include "Render/ShaderAPI.h"

namespace org::vsm {

VirtualShadowMapDeduplicatePredictedPagesPass::VirtualShadowMapDeduplicatePredictedPagesPass(
    org::vsm::Services services,
    std::shared_ptr<org::Buffer> predictiveRawPagesBuffer,
    std::shared_ptr<org::Buffer> predictiveRawPageCountBuffer,
    std::shared_ptr<org::Buffer> predictedScratchBitsetBuffer,
    std::shared_ptr<org::Buffer> predictedPagesBuffer,
    std::shared_ptr<org::Buffer> predictedPageCountBuffer,
    std::shared_ptr<org::Buffer> statsBuffer,
    std::shared_ptr<org::PixelBuffer> pageTableTexture,
    std::shared_ptr<org::Buffer> pageMetadataBuffer,
    std::shared_ptr<org::Buffer> dirtyFlagsBuffer,
    uint32_t physicalPageCount)
    : m_services(services)
    , m_predictiveRawPagesBuffer(std::move(predictiveRawPagesBuffer))
    , m_predictiveRawPageCountBuffer(std::move(predictiveRawPageCountBuffer))
    , m_predictedScratchBitsetBuffer(std::move(predictedScratchBitsetBuffer))
    , m_predictedPagesBuffer(std::move(predictedPagesBuffer))
    , m_predictedPageCountBuffer(std::move(predictedPageCountBuffer))
    , m_statsBuffer(std::move(statsBuffer))
    , m_pageTableTexture(std::move(pageTableTexture))
    , m_pageMetadataBuffer(std::move(pageMetadataBuffer))
    , m_dirtyFlagsBuffer(std::move(dirtyFlagsBuffer))
    , m_physicalPageCount(physicalPageCount)
{
}

VirtualShadowMapDeduplicatePredictedPagesBindings VirtualShadowMapDeduplicatePredictedPagesPass::Declare(org::PassBuilder& declaration)
{
    declaration.PreferQueue(org::QueueKind::Compute).AutomaticQueueAssignment();
    declaration.ConstantBuffer(org::vsm::res::Frame);
    return {m_services.Pipelines().DeclarePipeline(org::modules::ComputePipeline(L"VsmShaders/vsmPageManagement.hlsl",
                L"VsmClearPredictedPageDedupStateCSMain", "CLod.VirtualShadow.ClearPredictedPageDedupState.PSO")),
        m_services.Pipelines().DeclarePipeline(org::modules::ComputePipeline(L"VsmShaders/vsmPageManagement.hlsl",
                L"VsmDeduplicatePredictedPagesCSMain", "CLod.VirtualShadow.DeduplicatePredictedPages.PSO")),
        declaration.ShaderResource(m_predictiveRawPagesBuffer),
        declaration.ShaderResource(m_predictiveRawPageCountBuffer),
        declaration.UnorderedAccess(m_predictedScratchBitsetBuffer),
        declaration.UnorderedAccess(m_predictedPagesBuffer),
        declaration.UnorderedAccess(m_predictedPageCountBuffer),
        declaration.UnorderedAccess(m_statsBuffer), declaration.UnorderedAccess(m_pageTableTexture, {static_cast<uint32_t>(org::UAVViewType::Texture2DArrayFull)}),
        declaration.UnorderedAccess(m_pageMetadataBuffer), declaration.UnorderedAccess(m_dirtyFlagsBuffer),
        m_physicalPageCount};
}

void VirtualShadowMapDeduplicatePredictedPagesPass::Record(const VirtualShadowMapDeduplicatePredictedPagesBindings& bindings,
    org::PassRecordContext& recording) {
    org::modules::record::MiscConstants c{};
    c[VSM_DEDUPLICATE_RAW_PAGES_DESCRIPTOR_INDEX] = recording.Index(bindings.rawPages);
    c[VSM_DEDUPLICATE_RAW_PAGE_COUNT_DESCRIPTOR_INDEX] = recording.Index(bindings.rawCount);
    c[VSM_DEDUPLICATE_SCRATCH_BITSET_DESCRIPTOR_INDEX] = recording.Index(bindings.scratch);
    c[VSM_DEDUPLICATE_OUTPUT_PAGES_DESCRIPTOR_INDEX] = recording.Index(bindings.pages);
    c[VSM_DEDUPLICATE_OUTPUT_PAGE_COUNT_DESCRIPTOR_INDEX] = recording.Index(bindings.pageCount);
    c[VSM_DEDUPLICATE_STATS_DESCRIPTOR_INDEX] = recording.Index(bindings.stats);
    c[VSM_DEDUPLICATE_PAGE_TABLE_DESCRIPTOR_INDEX] = recording.Index(bindings.pageTable);
    c[VSM_DEDUPLICATE_PAGE_METADATA_DESCRIPTOR_INDEX] = recording.Index(bindings.pageMetadata);
    c[VSM_DEDUPLICATE_DIRTY_FLAGS_DESCRIPTOR_INDEX] = recording.Index(bindings.dirtyFlags);
    c[VSM_DEDUPLICATE_PHYSICAL_PAGE_COUNT] = bindings.physicalPageCount;
    org::modules::record::DispatchCompute(recording, bindings.clearStatePipeline, c, (VsmFallbackDependencyHashCapacity + 63u) / 64u);
    recording.UavBarrier();
    org::modules::record::DispatchCompute(recording, bindings.deduplicatePipeline, c, (VsmPredictiveRawPageCapacity + 63u) / 64u);
    recording.UavBarrier();
}

} // namespace org::vsm
