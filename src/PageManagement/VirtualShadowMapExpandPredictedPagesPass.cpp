#include "PageManagement/VirtualShadowMapExpandPredictedPagesPass.h"
#include "Render/PassBuilders.h"

#include <ORGVirtualShadowMaps/VsmNames.h>
#include <ORGModuleServices/Modules/ModulePipelineService.h>
#include <ORGVirtualShadowMaps/VsmLayout.h>
#include <ORGVirtualShadowMaps/VsmRootConstants.h>
#include <ORGVirtualShadowMaps/VsmSettingNames.h>
#include "Resources/Buffers/Buffer.h"
#include "Resources/PixelBuffer.h"

#include <algorithm>

#include <ORGVirtualShadowMaps/RootConstants/vsmExpandPredictedPagesRootConstants.h>

namespace org::vsm {

VirtualShadowMapExpandPredictedPagesPass::VirtualShadowMapExpandPredictedPagesPass(
    org::vsm::Services services,
    std::shared_ptr<org::Buffer> predictiveCandidatesBuffer,
    std::shared_ptr<org::Buffer> predictiveCandidateCountBuffer,
    std::shared_ptr<org::Buffer> predictiveRawPagesBuffer,
    std::shared_ptr<org::Buffer> predictiveRawPageCountBuffer,
    std::shared_ptr<org::Buffer> clipmapInfoBuffer,
    std::shared_ptr<org::Buffer> scratchBitsetBuffer,
    std::shared_ptr<org::Buffer> statsBuffer,
    std::shared_ptr<org::PixelBuffer> pageTableTexture,
    std::shared_ptr<org::Buffer> pageMetadataBuffer,
    uint32_t physicalPageCount,
    std::shared_ptr<org::Buffer> writersIncompleteBuffer,
    std::shared_ptr<org::Buffer> dirtyFlagsBuffer)
    : m_services(services)
    , m_predictiveCandidatesBuffer(std::move(predictiveCandidatesBuffer))
    , m_predictiveCandidateCountBuffer(std::move(predictiveCandidateCountBuffer))
    , m_predictiveRawPagesBuffer(std::move(predictiveRawPagesBuffer))
    , m_predictiveRawPageCountBuffer(std::move(predictiveRawPageCountBuffer))
    , m_clipmapInfoBuffer(std::move(clipmapInfoBuffer))
    , m_scratchBitsetBuffer(std::move(scratchBitsetBuffer))
    , m_statsBuffer(std::move(statsBuffer))
    , m_pageTableTexture(std::move(pageTableTexture))
    , m_pageMetadataBuffer(std::move(pageMetadataBuffer))
    , m_physicalPageCount(physicalPageCount)
    , m_writersIncompleteBuffer(std::move(writersIncompleteBuffer))
    , m_dirtyFlagsBuffer(std::move(dirtyFlagsBuffer))
{
}

VirtualShadowMapExpandPredictedPagesBindings VirtualShadowMapExpandPredictedPagesPass::Declare(org::PassBuilder& builder)
{
    builder.PreferQueue(org::QueueKind::Compute).AutomaticQueueAssignment();
    builder.ShaderResource(org::vsm::res::SliceCameras);

    builder.ConstantBuffer(org::vsm::res::Frame);
    VirtualShadowMapExpandPredictedPagesBindings bindings{m_services.Pipelines().DeclarePipeline(org::modules::ComputePipeline(L"VsmShaders/vsmPageManagement.hlsl",
                L"VsmStampRenderedPageGenerationsCSMain", "CLod.VirtualShadow.StampRenderedPageGenerations.PSO")),
        m_services.Pipelines().DeclarePipeline(org::modules::ComputePipeline(L"VsmShaders/vsmPageManagement.hlsl",
                L"VsmExpandPredictedPagesCSMain", "CLod.VirtualShadow.ExpandPredictedPages.PSO")),
        m_services.Pipelines().DeclarePipeline(org::modules::ComputePipeline(L"VsmShaders/vsmPageManagement.hlsl",
                L"VsmResetFallbackCandidateCountCSMain", "CLod.VirtualShadow.ResetFallbackCandidateCount.PSO")),
        builder.UnorderedAccess(m_predictiveCandidatesBuffer),
        builder.UnorderedAccess(m_predictiveCandidateCountBuffer), builder.UnorderedAccess(m_predictiveRawPagesBuffer),
        builder.UnorderedAccess(m_predictiveRawPageCountBuffer), builder.ShaderResource(m_clipmapInfoBuffer),
        builder.UnorderedAccess(m_scratchBitsetBuffer), builder.UnorderedAccess(m_statsBuffer),
        builder.UnorderedAccess(m_pageTableTexture, {static_cast<uint32_t>(org::UAVViewType::Texture2DArrayFull)}), builder.UnorderedAccess(m_pageMetadataBuffer)};
    bindings.physicalPageCount = m_physicalPageCount;
    bindings.writersIncomplete = builder.ShaderResource(m_writersIncompleteBuffer);
    bindings.dirtyFlags = builder.UnorderedAccess(m_dirtyFlagsBuffer);
    return bindings;
}

void VirtualShadowMapExpandPredictedPagesPass::Record(const VirtualShadowMapExpandPredictedPagesBindings& bindings,
    org::PassRecordContext& recording) {
    org::modules::record::MiscConstants constants{};
    constants[VSM_EXPAND_PREDICTED_PAGES_CANDIDATES_DESCRIPTOR_INDEX] = recording.Index(bindings.candidates);
    constants[VSM_EXPAND_PREDICTED_PAGES_CANDIDATE_COUNT_DESCRIPTOR_INDEX] = recording.Index(bindings.candidateCount);
    constants[VSM_EXPAND_PREDICTED_PAGES_RAW_PAGES_DESCRIPTOR_INDEX] = recording.Index(bindings.rawPages);
    constants[VSM_EXPAND_PREDICTED_PAGES_RAW_PAGE_COUNT_DESCRIPTOR_INDEX] = recording.Index(bindings.rawCount);
    constants[VSM_EXPAND_PREDICTED_PAGES_CLIPMAP_INFO_DESCRIPTOR_INDEX] = recording.Index(bindings.clipmapInfo);
    constants[VSM_EXPAND_PREDICTED_PAGES_SCRATCH_BITSET_DESCRIPTOR_INDEX] = recording.Index(bindings.scratch);
    constants[VSM_EXPAND_PREDICTED_PAGES_STATS_DESCRIPTOR_INDEX] = recording.Index(bindings.stats);
    constants[VSM_EXPAND_PREDICTED_PAGES_PAGE_TABLE_DESCRIPTOR_INDEX] = recording.Index(bindings.pageTable);
    constants[VSM_EXPAND_PREDICTED_PAGES_PAGE_METADATA_DESCRIPTOR_INDEX] = recording.Index(bindings.pageMetadata);
    constants[VSM_EXPAND_PREDICTED_PAGES_PHYSICAL_PAGE_COUNT] = bindings.physicalPageCount;
    constants[VSM_EXPAND_PREDICTED_PAGES_CLIPMAP_COUNT] = VsmMaxSliceCount;
    constants[VSM_EXPAND_PREDICTED_PAGES_WRITERS_INCOMPLETE_DESCRIPTOR_INDEX] = recording.Index(bindings.writersIncomplete);
    constants[VSM_EXPAND_PREDICTED_PAGES_DIRTY_FLAGS_DESCRIPTOR_INDEX] = recording.Index(bindings.dirtyFlags);
    org::modules::record::DispatchCompute(recording, bindings.stampContentGenerationPipeline, constants, (bindings.physicalPageCount + 63u) / 64u);
    recording.UavBarrier();
    org::modules::record::DispatchCompute(recording, bindings.expandPipeline, constants, (VsmPredictiveCandidateCapacity + 63u) / 64u);
    recording.UavBarrier();
    org::modules::record::DispatchCompute(recording, bindings.resetCandidateCountPipeline, constants, 1u);
}

} // namespace org::vsm
