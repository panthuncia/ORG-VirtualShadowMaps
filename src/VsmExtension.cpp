#include <ORGVirtualShadowMaps/VsmExtension.h>

#include <algorithm>
#include <stdexcept>

#include <spdlog/spdlog.h>

#include <ORGModuleServices/Modules/ModulePipelineService.h>

#include <ORGVirtualShadowMaps/VsmAtlas.h>
#include <ORGVirtualShadowMaps/VsmManifest.h>
#include <ORGVirtualShadowMaps/VsmNames.h>

#include <ORGVirtualShadowMaps/VsmLayout.h>
#include <ORGVirtualShadowMaps/VsmServices.h>
#include <ORGVirtualShadowMaps/VsmSettingNames.h>
#include <ORGVirtualShadowMaps/VsmSettings.h>
#include "Render/MemoryIntrospectionAPI.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Resources/Buffers/Buffer.h"
#include "Resources/PixelBuffer.h"
#include "PageManagement/VirtualShadowMapAdmitPagesPass.h"
#include "PageManagement/VirtualShadowMapAllocatePagesPass.h"
#include "PageManagement/VirtualShadowMapBuildActiveBlocksPass.h"
#include "PageManagement/VirtualShadowMapBuildDispatchArgsPass.h"
#include "PageManagement/VirtualShadowMapBuildMarkTilesPass.h"
#include "PageManagement/VirtualShadowMapBuildPageListsPass.h"
#include "PageManagement/VirtualShadowMapClearDirtyBitsPass.h"
#include "PageManagement/VirtualShadowMapClearPagesPass.h"
#include "PageManagement/VirtualShadowMapComposePagesPass.h"
#include "PageManagement/VirtualShadowMapDeduplicatePredictedPagesPass.h"
#include "PageManagement/VirtualShadowMapDirtyHierarchyPass.h"
#include "PageManagement/VirtualShadowMapExpandPredictedPagesPass.h"
#include "PageManagement/VirtualShadowMapFreeWrappedPagesPass.h"
#include "PageManagement/VirtualShadowMapGatherStatsPass.h"
#include "PageManagement/VirtualShadowMapInvalidatePagesPass.h"
#include "PageManagement/VirtualShadowMapMarkPagesPass.h"
#include "PageManagement/VirtualShadowMapResolveMarkedBlocksPass.h"
#include "PageManagement/VirtualShadowMapSetupPass.h"

namespace org::vsm {

namespace {

std::string PassName(std::string_view suffix)
{
    return std::string(org::vsm::kPassPrefix) + std::string(suffix);
}

std::string ResourceName(std::string_view suffix)
{
    return "VSM " + std::string(suffix);
}

org::ExternalInsertPoint MakeShadowTailInsertPoint(const std::string& afterPassName, const std::vector<std::string>& receiverPasses)
{
    auto insertPoint = org::ExternalInsertPoint::After(afterPassName);
    // The dynamic atlas contains current-pose skinned depth. Keep the complete shadow producer chain ahead of every receiver
    // instead of allowing one to sample the previous frame. A receiver is ordered against only when the graph has it: a host's
    // receivers run in some builds (reflections) or in a later graph.
    insertPoint.beforeIfPresent.insert(insertPoint.beforeIfPresent.end(), receiverPasses.begin(), receiverPasses.end());
    return insertPoint;
}

} // namespace

// ---- Build

namespace {

org::vsm::Services ServicesOf(const org::vsm::BuildOptions& options)
{
    if (!options.host) throw std::invalid_argument("vsm::BuildOptions::host is required");
    org::vsm::Services services = org::vsm::Services::FromHost(*options.host);
    org::modules::RegisterModuleShaderRoot(services.Pipelines(), org::vsm::kShaderPrefix, options.shaderDirectory, { "Vsm::" });
    return services;
}

} // namespace

Build::Build(org::vsm::BuildOptions options)
    : m_options(std::move(options))
    , m_services(ServicesOf(m_options))
    , m_state(m_options.state ? m_options.state : std::make_shared<org::vsm::State>())
{
    // The VSM's own settings (a host that registered them already keeps their values).
    org::vsm::RegisterSettings(m_services);
}

const FrameResources& Build::Resources()
{
    std::call_once(m_resourcesMade, [this] { MakeResources(); });
    return m_resources;
}

org::vsm::Anchors Build::Anchors()
{
    // Writers prepare after the wrapped pages are freed, draw once the pages are allocated, cleared and their active blocks
    // built (the prelude's last pass), and are done before the fallback pages are finalized; the compose ends the VSM's frame.
    return org::vsm::Anchors{
        .prepare = std::string(org::vsm::AnchorPassName(org::vsm::kAnchorPrepare)),
        .rasterBegin = std::string(org::vsm::AnchorPassName(org::vsm::kAnchorRasterBegin)),
        .rasterEnd = std::string(org::vsm::AnchorPassName(org::vsm::kAnchorRasterEnd)),
        .finalize = std::string(org::vsm::AnchorPassName(org::vsm::kAnchorFinalize)),
    };
}

org::vsm::WriterContext Build::MakeWriterContext()
{
    const auto& resources = Resources();
    org::vsm::WriterContext context{};
    context.pageTable = resources.pageTable;
    context.staticPhysicalPages = resources.staticPhysicalPages;
    context.dynamicPhysicalPages = resources.physicalPages;
    context.clipmapInfo = resources.clipmapInfo;
    context.sliceCameras = resources.sliceCameras;
    context.staticActiveBlockMetadata = resources.activeBlockMetadata;
    context.dynamicActiveBlockMetadata = resources.dynamicActiveBlockMetadata;
    context.statistics = resources.stats;
    if (const auto& writers = m_options.writers) {
        context.invalidationQueue = writers->GetInvalidationQueue();
    }
    context.state = m_state;
    context.anchors = Anchors();
    return context;
}

void Build::MakeResources()
{
    const auto Publish = [this](org::vsm::DiagnosticBuffer buffer, const auto& resource) {
        if (resource && m_options.publishResource) m_options.publishResource(resource, buffer);
    };
    auto& r = m_resources;
    const org::vsm::ResolutionSettings resolutionSettings = org::vsm::ReadResolutionSettings(m_services);
    r.backingResolution = org::vsm::ConfiguredBackingResolution(resolutionSettings);
    r.maxPhysicalPageCount = org::vsm::ConfiguredMaxPhysicalPageCapacity(resolutionSettings);
    // The passes copy the services after this (every pass takes Resources() first).
    m_services.pagePool = org::vsm::PagePoolSize{ r.backingResolution, r.maxPhysicalPageCount };

    const uint32_t maxShadowPhysicalPageCount = r.maxPhysicalPageCount;
    const uint32_t shadowAtlasPagesWide = VsmPhysicalAtlasPagesWideFromPhysicalPageCount(
        maxShadowPhysicalPageCount,
        r.backingResolution);
    const uint32_t shadowAtlasPagesHigh = VsmPhysicalAtlasPagesHighFromPhysicalPageCount(
        maxShadowPhysicalPageCount,
        r.backingResolution);
    const uint64_t shadowAtlasWidth = static_cast<uint64_t>(shadowAtlasPagesWide) * VsmPhysicalPageSize;
    const uint64_t shadowAtlasHeight = static_cast<uint64_t>(shadowAtlasPagesHigh) * VsmPhysicalPageSize;
    const uint64_t combinedAtlasBytes = shadowAtlasWidth * shadowAtlasHeight * sizeof(uint32_t) * 2u;
    spdlog::info(
        "VSM sizing: backingResolution={} physicalAtlas={}x{} pages={} texture={}x{} atlasLayers=2 combinedAtlasMiB={:.2f}",
        r.backingResolution,
        shadowAtlasPagesWide,
        shadowAtlasPagesHigh,
        maxShadowPhysicalPageCount,
        shadowAtlasWidth,
        shadowAtlasHeight,
        static_cast<double>(combinedAtlasBytes) / (1024.0 * 1024.0));

    // The atlas is the renderer's (org::vsm::EnsureDirectionalAtlas, made for this build's settings): every graph binds the same one.
    // Without one that matches, this graph makes its own.
    const auto* atlas = m_options.directionalVsm.get();
    const bool atlasMatches = atlas && atlas->backingResolution == r.backingResolution &&
        atlas->physicalPageCount == maxShadowPhysicalPageCount;
    if (!atlasMatches) {
        spdlog::warn("VSM: no persistent atlas for this build's settings; the graph makes its own");
    }
    if (atlasMatches) {
        r.pageTable = std::dynamic_pointer_cast<org::PixelBuffer>(atlas->pageTable);
        r.physicalPages = std::dynamic_pointer_cast<org::PixelBuffer>(atlas->physicalPages);
        r.staticPhysicalPages = std::dynamic_pointer_cast<org::PixelBuffer>(atlas->staticPhysicalPages);
        r.setupHistory = atlas->setupHistory;
    }
    if (!r.setupHistory) r.setupHistory = org::vsm::MakeSetupHistory();
    if (!r.pageTable) {
        r.pageTable = org::PixelBuffer::CreateSharedUnmaterialized(org::vsm::PageTableDescription());
        r.pageTable->SetName(ResourceName("Page Table"));
    }
    Publish(org::vsm::DiagnosticBuffer::None, r.pageTable);

    if (!r.physicalPages) {
        r.physicalPages = org::PixelBuffer::CreateSharedUnmaterialized(
            org::vsm::PhysicalPagesDescription(r.backingResolution, maxShadowPhysicalPageCount));
        r.physicalPages->SetName(ResourceName("Physical Pages"));
    }
    Publish(org::vsm::DiagnosticBuffer::None, r.physicalPages);

    if (!r.staticPhysicalPages) {
        r.staticPhysicalPages = org::PixelBuffer::CreateSharedUnmaterialized(
            org::vsm::PhysicalPagesDescription(r.backingResolution, maxShadowPhysicalPageCount));
        r.staticPhysicalPages->SetName(ResourceName("Static Physical Pages"));
    }
    Publish(org::vsm::DiagnosticBuffer::None, r.staticPhysicalPages);

    // The receiver-side buffers are the atlas's too (org::vsm::EnsureDirectionalAtlas), or this graph's own without one.
    const auto atlasBuffer = [&](const std::shared_ptr<org::Resource>& resource) {
        return atlasMatches ? std::dynamic_pointer_cast<org::Buffer>(resource) : nullptr;
    };
    r.pageMetadata = atlas ? atlasBuffer(atlas->pageMetadata) : nullptr;
    if (!r.pageMetadata) {
        r.pageMetadata = org::vsm::MakeStructuredBuffer(
            maxShadowPhysicalPageCount, sizeof(VsmPhysicalPageInfo), true, false, false, false);
        r.pageMetadata->SetName(ResourceName("Physical Page Info Buffer"));
    }
    Publish(org::vsm::DiagnosticBuffer::None, r.pageMetadata);

    r.writersIncomplete = org::vsm::MakeStructuredBuffer(1, sizeof(uint32_t), true, false, false);
    r.writersIncomplete->SetName(ResourceName("Writers Incomplete Buffer"));
    Publish(org::vsm::DiagnosticBuffer::None, r.writersIncomplete);

    // The upgrade upload slots are the atlas's too: CLod streaming maps them from its worker, and the same slots carry over
    // from one graph to the next. Streaming takes them through the build's binding at the attach
    // (RecordShadowStreamingResources).
    if (atlas && atlas->upgradeUploadSlots.size() == org::vsm::UpgradeUploadSlotCount(m_services)) {
        for (const auto& slot : atlas->upgradeUploadSlots) {
            if (auto buffer = std::dynamic_pointer_cast<org::Buffer>(slot)) r.upgradeUploadBuffers.push_back(std::move(buffer));
        }
    }
    if (r.upgradeUploadBuffers.size() != org::vsm::UpgradeUploadSlotCount(m_services)) {
        r.upgradeUploadBuffers.clear();
        for (uint32_t slotIndex = 0u; slotIndex < org::vsm::UpgradeUploadSlotCount(m_services); ++slotIndex) {
            auto buffer = org::Buffer::CreateUnmaterializedStructuredBuffer(
                rhi::ContentLifetime::Transient,
                VsmMaxInvalidationInputs,
                sizeof(VsmUpgradeInvalidationInput),
                false,
                false,
                false,
                rhi::HeapType::Upload);
            buffer->SetName(ResourceName("Upgrade Upload Slot " + std::to_string(slotIndex)));
            r.upgradeUploadBuffers.push_back(std::move(buffer));
        }
    }
    for (const auto& buffer : r.upgradeUploadBuffers) {
        Publish(org::vsm::DiagnosticBuffer::None, buffer);
    }

    r.predictiveCandidates = org::vsm::MakeStructuredBuffer(
        VsmPredictiveCandidateCapacity, sizeof(VsmPredictiveInvalidationCandidate), true, false, false);
    r.predictiveCandidates->SetName(ResourceName("Predictive Invalidation Candidates Buffer"));
    Publish(org::vsm::DiagnosticBuffer::None, r.predictiveCandidates);

    r.predictiveCandidateCount = org::vsm::MakeStructuredBuffer(1, sizeof(uint32_t), true, false, false);
    r.predictiveCandidateCount->SetName(ResourceName("Predictive Invalidation Candidate Count Buffer"));
    Publish(org::vsm::DiagnosticBuffer::None, r.predictiveCandidateCount);

    r.predictiveRawPages = org::vsm::MakeStructuredBuffer(
        VsmPredictiveRawPageCapacity, sizeof(VsmPredictedRawPage), true, false, false);
    r.predictiveRawPages->SetName(ResourceName("Predictive Raw Pages Buffer"));
    Publish(org::vsm::DiagnosticBuffer::None, r.predictiveRawPages);

    r.predictiveRawPageCount = org::vsm::MakeStructuredBuffer(1, sizeof(uint32_t), true, false, false);
    r.predictiveRawPageCount->SetName(ResourceName("Predictive Raw Page Count Buffer"));
    Publish(org::vsm::DiagnosticBuffer::None, r.predictiveRawPageCount);

    r.predictedScratchBitset = org::vsm::MakeStructuredBuffer(
        VsmFallbackDependencyHashCapacity, sizeof(uint64_t), true, false, false, true);
    r.predictedScratchBitset->SetName(ResourceName("Predicted Invalidation Scratch Bitset Buffer"));
    Publish(org::vsm::DiagnosticBuffer::None, r.predictedScratchBitset);

    r.predictedPages = org::vsm::MakeStructuredBuffer(
        VsmPredictedPageListCapacity(), sizeof(VsmPredictedPage), true, false, false, false);
    r.predictedPages->SetName(ResourceName("Predicted Invalidation Pages Buffer"));
    Publish(org::vsm::DiagnosticBuffer::None, r.predictedPages);

    r.predictedPageCount = org::vsm::MakeStructuredBuffer(1, sizeof(uint32_t), true, false, false, false);
    r.predictedPageCount->SetName(ResourceName("Predicted Invalidation Page Count Buffer"));
    Publish(org::vsm::DiagnosticBuffer::None, r.predictedPageCount);

    r.allocationRequests = org::vsm::MakeStructuredBuffer(
        VsmMaxAllocationRequests, sizeof(VsmPageAllocationRequest), true, false, false, true);
    r.allocationRequests->SetName(ResourceName("Allocation Requests Buffer"));
    Publish(org::vsm::DiagnosticBuffer::None, r.allocationRequests);

    r.allocationCount = org::vsm::MakeStructuredBuffer(1, sizeof(uint32_t), true, false, false);
    r.allocationCount->SetName(ResourceName("Allocation Count Buffer"));
    Publish(org::vsm::DiagnosticBuffer::None, r.allocationCount);

    r.allocationIndirectArgs = org::vsm::MakeStructuredBuffer(1, sizeof(org::vsm::DispatchIndirectCommand), true, false, false);
    r.allocationIndirectArgs->SetName(ResourceName("Allocation Indirect Args Buffer"));

    r.markTileWork = org::vsm::MakeStructuredBuffer(
        VsmMaxMarkTileCount, sizeof(VsmMarkTileWorkItem), true, false, false, true);
    r.markTileWork->SetName(ResourceName("Mark Tile Work Buffer"));

    r.markTileCount = org::vsm::MakeStructuredBuffer(1, sizeof(uint32_t), true, false, false);
    r.markTileCount->SetName(ResourceName("Mark Tile Count Buffer"));

    r.markTileIndirectArgs = org::vsm::MakeStructuredBuffer(1, sizeof(org::vsm::DispatchIndirectCommand), true, false, false);
    r.markTileIndirectArgs->SetName(ResourceName("Mark Tile Indirect Args Buffer"));

    r.markedBlocksMask = org::vsm::MakeStructuredBuffer(
        VsmMaxMarkedBlockCount, sizeof(uint32_t), true, false, false, false);
    r.markedBlocksMask->SetName(ResourceName("Marked Blocks Mask Buffer"));

    r.markedBlocksList = org::vsm::MakeStructuredBuffer(
        VsmMaxMarkedBlockCount, sizeof(uint32_t), true, false, false, false);
    r.markedBlocksList->SetName(ResourceName("Marked Blocks List Buffer"));

    r.markedBlocksCount = org::vsm::MakeStructuredBuffer(1, sizeof(uint32_t), true, false, false);
    r.markedBlocksCount->SetName(ResourceName("Marked Blocks Count Buffer"));

    const uint32_t receiverSubpageMode = static_cast<uint32_t>(m_services.GetInt(
        VsmDirectionalReceiverSubpageModeSettingName));
    if (receiverSubpageMode == VsmReceiverSubpageMode4x4 ||
        receiverSubpageMode == VsmReceiverSubpageMode8x8) {
        r.receiverSubpageMask = org::vsm::MakeStructuredBuffer(
            VsmMaxReceiverPageCount,
            receiverSubpageMode == VsmReceiverSubpageMode8x8 ? sizeof(uint32_t) * 2u : sizeof(uint32_t),
            true,
            false,
            false,
            false);
        r.receiverSubpageMask->SetName(ResourceName("Receiver Subpage Mask Buffer"));
        r.receiverSubpageMode = receiverSubpageMode;
    }

    r.activeBlockMetadata = org::vsm::MakeStructuredBuffer(
        VsmMaxMarkedBlockCount, sizeof(uint32_t), true, false, false, false);
    r.activeBlockMetadata->SetName(ResourceName("Active Block Metadata Buffer"));

    r.dynamicActiveBlockMetadata = org::vsm::MakeStructuredBuffer(
        VsmMaxMarkedBlockCount, sizeof(uint32_t), true, false, false, false);
    r.dynamicActiveBlockMetadata->SetName(ResourceName("Dynamic Active Block Metadata Buffer"));

    r.freePhysicalPages = org::vsm::MakeStructuredBuffer(
        maxShadowPhysicalPageCount, sizeof(uint32_t), true, false, false, false);
    r.freePhysicalPages->SetName(ResourceName("Free Physical Pages Buffer"));
    Publish(org::vsm::DiagnosticBuffer::None, r.freePhysicalPages);

    r.reusablePhysicalPages = org::vsm::MakeStructuredBuffer(
        maxShadowPhysicalPageCount, sizeof(uint32_t), true, false, false, false);
    r.reusablePhysicalPages->SetName(ResourceName("Reusable Physical Pages Buffer"));
    Publish(org::vsm::DiagnosticBuffer::None, r.reusablePhysicalPages);

    r.pageListHeader = org::vsm::MakeStructuredBuffer(1, sizeof(VsmPageListHeader), true, false, false, false);
    r.pageListHeader->SetName(ResourceName("Page List Header Buffer"));
    Publish(org::vsm::DiagnosticBuffer::None, r.pageListHeader);

    r.dirtyPageFlags = org::vsm::MakeStructuredBuffer(
        VsmDirtyWordCount(maxShadowPhysicalPageCount), sizeof(uint32_t), true, false, false, false);
    r.dirtyPageFlags->SetName(ResourceName("Dirty Page Flags Buffer"));
    Publish(org::vsm::DiagnosticBuffer::None, r.dirtyPageFlags);

    r.dirtyPageHierarchy = org::PixelBuffer::CreateSharedUnmaterialized(org::vsm::DirtyHierarchyDescription());
    r.dirtyPageHierarchy->SetName(ResourceName("Dirty Hierarchy"));
    Publish(org::vsm::DiagnosticBuffer::None, r.dirtyPageHierarchy);

    // One row per slice.
    r.clipmapInfo = atlas ? atlasBuffer(atlas->clipmapInfo) : nullptr;
    if (!r.clipmapInfo) {
        r.clipmapInfo = org::vsm::MakeStructuredBuffer(
            VsmMaxSliceCount, sizeof(VsmClipmapInfo), true, false, false, false);
        r.clipmapInfo->SetName(ResourceName("Clipmap Info Buffer"));
    }
    Publish(org::vsm::DiagnosticBuffer::None, r.clipmapInfo);

    r.frame = atlas ? atlasBuffer(atlas->frame) : nullptr;
    if (!r.frame) {
        r.frame = org::vsm::MakeFrameBuffer();
    }
    Publish(org::vsm::DiagnosticBuffer::Frame, r.frame);

    // One per slice; both slices of a local face hold that face's camera.
    r.sliceCameras = atlas ? atlasBuffer(atlas->shadowCameras) : nullptr;
    if (!r.sliceCameras) {
        r.sliceCameras = org::vsm::MakeStructuredBuffer(
            VsmMaxSliceCount, sizeof(VsmSliceCamera), true, false, false, false);
        r.sliceCameras->SetName(ResourceName("Slice Camera Buffer"));
    }

    // The first slice each camera buffer index renders. Only this graph's writers read it.
    r.viewSlices = org::vsm::MakeStructuredBuffer(VsmMaxViewRowCount, sizeof(uint32_t), true, false, false, false);
    r.viewSlices->SetName(ResourceName("View Slice Buffer"));
    Publish(org::vsm::DiagnosticBuffer::None, r.viewSlices);


    r.stats = atlas ? atlasBuffer(atlas->stats) : nullptr;
    if (!r.stats) {
        r.stats = org::vsm::MakeStructuredBuffer(1, sizeof(VsmStats), true, false, false, true);
        r.stats->SetName(ResourceName("Stats Buffer"));
    }
    Publish(org::vsm::DiagnosticBuffer::Stats, r.stats);
    r.receiverHistory = atlas ? atlas->receiverHistory : nullptr;

    // One frame's receivers write it and the next frame's marking reads it.
    r.receiverRequests = atlas ? atlasBuffer(atlas->receiverRequests) : nullptr;
    if (!r.receiverRequests) {
        r.receiverRequests = org::vsm::MakeStructuredBuffer(VsmReceiverRequestWordCount, sizeof(uint32_t), true, false, false, false);
        r.receiverRequests->SetName(ResourceName("Receiver Requests Buffer"));
    }
    Publish(org::vsm::DiagnosticBuffer::None, r.receiverRequests);

    // Usage hints for the memory introspection.
    const auto tag = [](const auto& resource) {
        if (resource) org::memory::SetResourceUsageHint(*resource, "Cluster LOD virtual shadow maps");
    };
    for (const auto& texture : { r.pageTable, r.physicalPages, r.staticPhysicalPages, r.dirtyPageHierarchy }) {
        tag(texture);
    }
    for (const auto& buffer : {
             r.pageMetadata, r.writersIncomplete, r.predictiveCandidates, r.predictiveCandidateCount,
             r.predictiveRawPages, r.predictiveRawPageCount, r.predictedScratchBitset, r.predictedPages, r.predictedPageCount,
             r.allocationRequests, r.allocationCount, r.allocationIndirectArgs, r.markTileWork, r.markTileCount,
             r.markTileIndirectArgs, r.markedBlocksMask, r.markedBlocksList, r.markedBlocksCount, r.receiverSubpageMask,
             r.activeBlockMetadata, r.dynamicActiveBlockMetadata, r.freePhysicalPages, r.reusablePhysicalPages,
             r.pageListHeader, r.dirtyPageFlags, r.clipmapInfo, r.frame,
             r.sliceCameras, r.viewSlices, r.stats, r.receiverRequests }) {
        tag(buffer);
    }
    for (const auto& buffer : r.upgradeUploadBuffers) tag(buffer);
}

// ---- Extension

Extension::Extension(std::shared_ptr<Build> build)
    : m_build(std::move(build))
{
    if (!m_build) throw std::invalid_argument("Extension needs a Build");
    m_build->Resources();
}

Extension::~Extension() = default;

const org::ModuleManifest* Extension::GetManifest() const
{
    return &org::vsm::Manifest();
}

void Extension::PrepareForBuild(org::RenderGraph& rg)
{
    rg.RegisterProvider(this);
}

void Extension::GatherStructuralPasses(org::RenderGraph&, std::vector<org::ExternalPassDesc>& outPasses)
{
    AppendPrelude(outPasses);
    // Nothing drew: no fallback pages to finalize, nothing to compose.
    const std::string lastWriterPass = AppendWriterRasterPasses(outPasses);
    if (lastWriterPass == Build::Anchors().rasterBegin) {
        return;
    }
    AppendTail(outPasses, lastWriterPass);
}

void Extension::AppendPrelude(std::vector<org::ExternalPassDesc>& outPasses)
{
    const org::vsm::Services& services = m_build->HostServices();
    const auto& r = m_build->Resources();
    const auto& writers = m_build->Options().writers;

    const std::string shadowSetupPassName = PassName("SetupPass");
    auto shadowSetupPassDesc = org::ExternalPassDesc::Compute(
        shadowSetupPassName,
        std::make_shared<VirtualShadowMapSetupPass>(
            services,
            m_build->SharedState(),
            r.pageTable,
            r.pageMetadata,
            r.allocationCount,
            r.dirtyPageFlags,
            r.clipmapInfo,
            r.frame,
            r.sliceCameras,
            r.viewSlices,
            r.stats,
            r.predictiveCandidateCount,
            r.writersIncomplete,
            writers,
            r.setupHistory,
            r.physicalPages,
            r.staticPhysicalPages));
    // The host binds the frame-begin anchor (BasicRenderer: after CLod streaming begins its frame).
    shadowSetupPassDesc.At(org::ExternalInsertPoint::After(std::string(org::vsm::kHostAnchorFrameBegin)));
    outPasses.push_back(std::move(shadowSetupPassDesc));

    const std::string shadowFreeWrappedPagesPassName = PassName("FreeWrappedPagesPass");
    auto shadowFreeWrappedPagesPassDesc = org::ExternalPassDesc::Compute(
        shadowFreeWrappedPagesPassName,
        std::make_shared<VirtualShadowMapFreeWrappedPagesPass>(services, r.pageTable, r.pageMetadata, r.clipmapInfo, r.stats));
    shadowFreeWrappedPagesPassDesc.At(org::ExternalInsertPoint::After(shadowSetupPassName));
    outPasses.push_back(std::move(shadowFreeWrappedPagesPassDesc));

    const std::string shadowInvalidatePagesPassName = PassName("InvalidatePagesPass");
    std::string invalidateAfterPassName = shadowFreeWrappedPagesPassName;
    if (writers && !writers->Empty()) {
        org::vsm::PassBuilder preparationBuilder(outPasses, shadowFreeWrappedPagesPassName, shadowInvalidatePagesPassName);
        writers->GatherPreparation(m_build->MakeWriterContext(), preparationBuilder);
        invalidateAfterPassName = preparationBuilder.LastPassName();
    }
    auto shadowInvalidatePagesPassDesc = org::ExternalPassDesc::Compute(
        shadowInvalidatePagesPassName,
        std::make_shared<VirtualShadowMapInvalidatePagesPass>(
            services,
            m_build->SharedState(),
            r.clipmapInfo,
            r.pageTable,
            r.dirtyPageFlags,
            r.pageMetadata,
            r.stats,
            writers ? writers->GetInvalidationQueue() : nullptr));
    shadowInvalidatePagesPassDesc.At(org::ExternalInsertPoint::After(invalidateAfterPassName));
    outPasses.push_back(std::move(shadowInvalidatePagesPassDesc));

    const std::string shadowMarkPagesPassName = PassName("MarkPagesPass");
    const std::string shadowBuildMarkTilesPassName = PassName("BuildMarkTilesPass");
    auto shadowBuildMarkTilesPassDesc = org::ExternalPassDesc::Compute(
        shadowBuildMarkTilesPassName,
        std::make_shared<VirtualShadowMapBuildMarkTilesPass>(services, r.markTileWork, r.markTileCount, r.receiverRequests));
    shadowBuildMarkTilesPassDesc.At(org::ExternalInsertPoint::After(shadowInvalidatePagesPassName));
    outPasses.push_back(std::move(shadowBuildMarkTilesPassDesc));

    const std::string shadowBuildMarkTileDispatchArgsPassName = PassName("BuildMarkTileDispatchArgsPass");
    auto shadowBuildMarkTileDispatchArgsPassDesc = org::ExternalPassDesc::Compute(
        shadowBuildMarkTileDispatchArgsPassName,
        std::make_shared<VirtualShadowMapBuildDispatchArgsPass>(
            services,
            r.markTileCount,
            r.markTileIndirectArgs,
            128u,
            VsmMaxMarkTileCount));
    shadowBuildMarkTileDispatchArgsPassDesc.At(org::ExternalInsertPoint::After(shadowBuildMarkTilesPassName));
    outPasses.push_back(std::move(shadowBuildMarkTileDispatchArgsPassDesc));

    auto shadowMarkPagesPassDesc = org::ExternalPassDesc::Compute(
        shadowMarkPagesPassName,
        std::make_shared<VirtualShadowMapMarkPagesPass>(
            services,
            m_build->SharedState(),
            r.markTileWork,
            r.markTileCount,
            r.markTileIndirectArgs,
            r.markedBlocksMask,
            r.markedBlocksList,
            r.markedBlocksCount,
            r.receiverSubpageMask,
            r.receiverSubpageMode));
    shadowMarkPagesPassDesc.At(org::ExternalInsertPoint::After(shadowBuildMarkTileDispatchArgsPassName));
    shadowMarkPagesPassDesc.preferredQueueKind = org::QueueKind::Graphics;
    outPasses.push_back(std::move(shadowMarkPagesPassDesc));

    const std::string shadowResolveMarkedBlocksPassName = PassName("ResolveMarkedBlocksPass");
    auto shadowResolveMarkedBlocksPassDesc = org::ExternalPassDesc::Compute(
        shadowResolveMarkedBlocksPassName,
        std::make_shared<VirtualShadowMapResolveMarkedBlocksPass>(
            services,
            r.markedBlocksMask,
            r.markedBlocksList,
            r.markedBlocksCount,
            r.allocationRequests,
            r.allocationCount,
            r.clipmapInfo,
            r.pageTable,
            r.dirtyPageFlags,
            r.pageMetadata,
            r.stats));
    shadowResolveMarkedBlocksPassDesc.At(org::ExternalInsertPoint::After(shadowMarkPagesPassName));
    shadowResolveMarkedBlocksPassDesc.preferredQueueKind = org::QueueKind::Graphics;
    outPasses.push_back(std::move(shadowResolveMarkedBlocksPassDesc));

    const std::string shadowBuildPageListsPassName = PassName("BuildPageListsPass");
    auto shadowBuildPageListsPassDesc = org::ExternalPassDesc::Compute(
        shadowBuildPageListsPassName,
        std::make_shared<VirtualShadowMapBuildPageListsPass>(
            services,
            r.pageTable,
            r.pageMetadata,
            r.freePhysicalPages,
            r.reusablePhysicalPages,
            r.pageListHeader));
    shadowBuildPageListsPassDesc.At(org::ExternalInsertPoint::After(shadowResolveMarkedBlocksPassName));
    outPasses.push_back(std::move(shadowBuildPageListsPassDesc));

    const std::string shadowBuildDispatchArgsPassName = PassName("BuildAllocationDispatchArgsPass");
    auto shadowBuildDispatchArgsPassDesc = org::ExternalPassDesc::Compute(
        shadowBuildDispatchArgsPassName,
        std::make_shared<VirtualShadowMapBuildDispatchArgsPass>(
            services,
            r.allocationCount,
            r.allocationIndirectArgs,
            64u,
            r.maxPhysicalPageCount));
    shadowBuildDispatchArgsPassDesc.At(org::ExternalInsertPoint::After(shadowBuildPageListsPassName));
    outPasses.push_back(std::move(shadowBuildDispatchArgsPassDesc));

    const std::string shadowPreAllocateStatsPassName = PassName("PreAllocateStatsPass");
    auto shadowPreAllocateStatsPassDesc = org::ExternalPassDesc::Compute(
        shadowPreAllocateStatsPassName,
        std::make_shared<VirtualShadowMapGatherStatsPass>(
            services, m_build->SharedState(),
            r.pageTable,
            r.allocationCount,
            r.allocationIndirectArgs,
            r.pageListHeader,
            r.pageMetadata,
            r.clipmapInfo,
            r.stats,
            true));
    shadowPreAllocateStatsPassDesc.At(org::ExternalInsertPoint::After(shadowBuildDispatchArgsPassName));
    outPasses.push_back(std::move(shadowPreAllocateStatsPassDesc));

    const std::string shadowAllocationPassName = PassName("AllocatePagesPass");
    auto shadowAllocationPassDesc = org::ExternalPassDesc::Compute(
        shadowAllocationPassName,
        std::make_shared<VirtualShadowMapAllocatePagesPass>(
            services,
            r.allocationRequests,
            r.allocationCount,
            r.allocationIndirectArgs,
            r.clipmapInfo,
            r.pageTable,
            r.pageMetadata,
            r.dirtyPageFlags,
            r.freePhysicalPages,
            r.reusablePhysicalPages,
            r.pageListHeader,
            r.stats));
    shadowAllocationPassDesc.At(org::ExternalInsertPoint::After(shadowPreAllocateStatsPassName));
    outPasses.push_back(std::move(shadowAllocationPassDesc));

    const std::string shadowGatherStatsPassName = PassName("GatherStatsPass");
    auto shadowGatherStatsPassDesc = org::ExternalPassDesc::Compute(
        shadowGatherStatsPassName,
        std::make_shared<VirtualShadowMapGatherStatsPass>(
            services, m_build->SharedState(),
            r.pageTable,
            r.allocationCount,
            r.allocationIndirectArgs,
            r.pageListHeader,
            r.pageMetadata,
            r.clipmapInfo,
            r.stats,
            false));
    shadowGatherStatsPassDesc.At(org::ExternalInsertPoint::After(shadowAllocationPassName));
    outPasses.push_back(std::move(shadowGatherStatsPassDesc));

    const std::string shadowAdmitPagesPassName = PassName("AdmitPagesPass");
    auto shadowAdmitPagesPassDesc = org::ExternalPassDesc::Compute(
        shadowAdmitPagesPassName,
        std::make_shared<VirtualShadowMapAdmitPagesPass>(
            services, m_build->SharedState(),
            r.pageTable,
            r.dirtyPageFlags,
            r.upgradeUploadBuffers,
            r.pageMetadata,
            r.clipmapInfo,
            r.sliceCameras,
            r.stats,
            m_build->Options().upgrades));
    shadowAdmitPagesPassDesc.At(org::ExternalInsertPoint::After(shadowGatherStatsPassName));
    outPasses.push_back(std::move(shadowAdmitPagesPassDesc));

    const std::string shadowClearPagesPassName = PassName("ClearPagesPass");
    auto shadowClearPagesPassDesc = org::ExternalPassDesc::Compute(
        shadowClearPagesPassName,
        std::make_shared<VirtualShadowMapClearPagesPass>(
            services,
            r.staticPhysicalPages,
            r.physicalPages,
            r.dirtyPageFlags,
            r.pageTable,
            r.pageMetadata,
            r.clipmapInfo,
            r.stats));
    shadowClearPagesPassDesc.At(org::ExternalInsertPoint::After(shadowAdmitPagesPassName));
    outPasses.push_back(std::move(shadowClearPagesPassDesc));

    const std::string shadowBuildActiveBlocksPassName = PassName("BuildActiveBlocksPass");
    auto shadowBuildActiveBlocksPassDesc = org::ExternalPassDesc::Compute(
        shadowBuildActiveBlocksPassName,
        std::make_shared<VirtualShadowMapBuildActiveBlocksPass>(services, r.pageTable, r.clipmapInfo, r.activeBlockMetadata));
    shadowBuildActiveBlocksPassDesc.At(org::ExternalInsertPoint::After(shadowClearPagesPassName));
    outPasses.push_back(std::move(shadowBuildActiveBlocksPassDesc));

    const std::string shadowBuildDynamicActiveBlocksPassName = PassName("BuildDynamicActiveBlocksPass");
    auto shadowBuildDynamicActiveBlocksPassDesc = org::ExternalPassDesc::Compute(
        shadowBuildDynamicActiveBlocksPassName,
        std::make_shared<VirtualShadowMapBuildActiveBlocksPass>(services, r.pageTable, r.clipmapInfo, r.dynamicActiveBlockMetadata, true));
    shadowBuildDynamicActiveBlocksPassDesc.At(org::ExternalInsertPoint::After(shadowBuildActiveBlocksPassName));
    outPasses.push_back(std::move(shadowBuildDynamicActiveBlocksPassDesc));

    const std::string shadowDirtyHierarchyPassName = PassName("DirtyHierarchyPass");
    auto shadowDirtyHierarchyPassDesc = org::ExternalPassDesc::Compute(
        shadowDirtyHierarchyPassName,
        std::make_shared<VirtualShadowMapDirtyHierarchyPass>(services, m_build->SharedState(), r.pageTable, r.dirtyPageHierarchy, r.clipmapInfo));
    shadowDirtyHierarchyPassDesc.At(org::ExternalInsertPoint::After(shadowBuildDynamicActiveBlocksPassName));
    outPasses.push_back(std::move(shadowDirtyHierarchyPassDesc));
}

std::string Extension::AppendWriterRasterPasses(std::vector<org::ExternalPassDesc>& outPasses)
{
    const std::string rasterBegin = Build::Anchors().rasterBegin;
    const auto& writers = m_build->Options().writers;
    if (!writers || writers->Empty()) {
        return rasterBegin;
    }
    org::vsm::PassBuilder builder(outPasses, rasterBegin, PassName("FinalizeFallbackPagesPass"));
    writers->GatherRaster(m_build->MakeWriterContext(), builder);
    return builder.LastPassName();
}

void Extension::AppendTail(std::vector<org::ExternalPassDesc>& outPasses, const std::string& afterPassName)
{
    const org::vsm::Services& services = m_build->HostServices();
    const auto& r = m_build->Resources();
    const std::string shadowExpandPredictedPagesPassName = PassName("FinalizeFallbackPagesPass");
    auto shadowExpandPredictedPagesPassDesc = org::ExternalPassDesc::Compute(
        shadowExpandPredictedPagesPassName,
        std::make_shared<VirtualShadowMapExpandPredictedPagesPass>(
            services,
            r.predictiveCandidates,
            r.predictiveCandidateCount,
            r.predictiveRawPages,
            r.predictiveRawPageCount,
            r.clipmapInfo,
            r.predictedScratchBitset,
            r.stats,
            r.pageTable,
            r.pageMetadata,
            r.maxPhysicalPageCount,
            r.writersIncomplete,
            r.dirtyPageFlags));
    shadowExpandPredictedPagesPassDesc.At(org::ExternalInsertPoint::After(afterPassName));
    outPasses.push_back(std::move(shadowExpandPredictedPagesPassDesc));

    const std::string shadowDeduplicatePredictedPagesPassName = PassName("DeduplicateFallbackPagesPass");
    auto shadowDeduplicatePredictedPagesPassDesc = org::ExternalPassDesc::Compute(
        shadowDeduplicatePredictedPagesPassName,
        std::make_shared<VirtualShadowMapDeduplicatePredictedPagesPass>(
            services,
            r.predictiveRawPages,
            r.predictiveRawPageCount,
            r.predictedScratchBitset,
            r.predictedPages,
            r.predictedPageCount,
            r.stats,
            r.pageTable,
            r.pageMetadata,
            r.dirtyPageFlags,
            r.maxPhysicalPageCount));
    shadowDeduplicatePredictedPagesPassDesc.At(org::ExternalInsertPoint::After(shadowExpandPredictedPagesPassName));
    outPasses.push_back(std::move(shadowDeduplicatePredictedPagesPassDesc));

    const std::string shadowClearDirtyBitsPassName = PassName("ClearDirtyBitsPass");
    auto shadowClearDirtyBitsPassDesc = org::ExternalPassDesc::Compute(
        shadowClearDirtyBitsPassName,
        std::make_shared<VirtualShadowMapClearDirtyBitsPass>(
            services, m_build->SharedState(),
            r.pageTable,
            r.allocationRequests,
            r.allocationCount,
            r.allocationIndirectArgs,
            r.dirtyPageFlags,
            r.stats));
    shadowClearDirtyBitsPassDesc.At(org::ExternalInsertPoint::After(shadowDeduplicatePredictedPagesPassName));
    outPasses.push_back(std::move(shadowClearDirtyBitsPassDesc));

    const std::string shadowComposePagesPassName = PassName("ComposePagesPass");
    auto shadowComposePagesPassDesc = org::ExternalPassDesc::Compute(
        shadowComposePagesPassName,
        std::make_shared<VirtualShadowMapComposePagesPass>(
            services,
            r.staticPhysicalPages,
            r.physicalPages,
            r.pageTable,
            r.pageMetadata,
            r.stats));
    shadowComposePagesPassDesc.At(MakeShadowTailInsertPoint(shadowClearDirtyBitsPassName, m_build->Options().receiverPasses));
    outPasses.push_back(std::move(shadowComposePagesPassDesc));
}

std::shared_ptr<org::Resource> Extension::ProvideResource(org::ResourceIdentifier const& key)
{
    // A host that turns shadows off builds no VSM, so a build always provides its resources.
    const auto& r = m_build->Resources();
    if (key == org::vsm::res::PageTable) return r.pageTable;
    if (key == org::vsm::res::PhysicalPages) return r.physicalPages;
    if (key == org::vsm::res::ClipmapInfo) return r.clipmapInfo;
    if (key == org::vsm::res::Frame) return r.frame;
    if (key == org::vsm::res::SliceCameras) return r.sliceCameras;
    if (key == org::vsm::res::ViewSlices) return r.viewSlices;
    if (key == org::vsm::res::PhysicalPageInfo) return r.pageMetadata;
    if (key == org::vsm::res::Stats) return r.stats;
    if (key == org::vsm::res::ReceiverRequests) return r.receiverRequests;
    if (key == org::vsm::res::ReceiverHistory) return r.receiverHistory;
    return nullptr;
}

std::vector<org::ResourceIdentifier> Extension::GetSupportedKeys()
{
    const auto& r = m_build->Resources();
    std::vector<org::ResourceIdentifier> keys = {
        org::vsm::res::PageTable,
        org::vsm::res::PhysicalPages,
        org::vsm::res::ClipmapInfo,
        org::vsm::res::Frame,
        org::vsm::res::SliceCameras,
        org::vsm::res::ViewSlices,
        org::vsm::res::PhysicalPageInfo,
        org::vsm::res::Stats,
        org::vsm::res::ReceiverRequests,
    };
    if (r.receiverHistory) keys.push_back(org::vsm::res::ReceiverHistory);
    return keys;
}

} // namespace org::vsm
