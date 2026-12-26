#include "PageManagement/VirtualShadowMapInvalidatePagesPass.h"
#include "Render/PassBuilders.h"

#include <algorithm>
#include <vector>

#include <ORGModuleServices/Modules/ModulePipelineService.h>
#include <ORGVirtualShadowMaps/VsmNames.h>
#include <ORGVirtualShadowMaps/VsmLayout.h>
#include <ORGVirtualShadowMaps/VsmRootConstants.h>
#include <ORGVirtualShadowMaps/VsmSettingNames.h>
#include "Render/Runtime/UploadTypes.h"
#include "Resources/Buffers/Buffer.h"
#include "Resources/PixelBuffer.h"
#include <ORGVirtualShadowMaps/VsmTypes.h>
#include <ORGVirtualShadowMaps/RootConstants/vsmInvalidateRootConstants.h>

namespace org::vsm {

VirtualShadowMapInvalidatePagesPass::VirtualShadowMapInvalidatePagesPass(
    org::vsm::Services services,
    std::shared_ptr<org::vsm::State> state,
    std::shared_ptr<org::Buffer> clipmapInfoBuffer,
    std::shared_ptr<org::PixelBuffer> pageTableTexture,
    std::shared_ptr<org::Buffer> dirtyPageFlagsBuffer,
    std::shared_ptr<org::Buffer> pageMetadataBuffer,
    std::shared_ptr<org::Buffer> statsBuffer,
    std::shared_ptr<org::vsm::InvalidationQueue> extensionInvalidations)
    : m_services(services)
    , m_state(std::move(state))
    , m_clipmapInfoBuffer(std::move(clipmapInfoBuffer))
    , m_pageTableTexture(std::move(pageTableTexture))
    , m_dirtyPageFlagsBuffer(std::move(dirtyPageFlagsBuffer))
    , m_pageMetadataBuffer(std::move(pageMetadataBuffer))
    , m_statsBuffer(std::move(statsBuffer))
    , m_extensionInvalidations(std::move(extensionInvalidations))
{
    // The writers' invalidation bounds, uploaded each frame there are any (one 32-byte row each).
    m_boundsInvalidationBuffer = org::Buffer::CreateUnmaterializedStructuredBuffer(
        rhi::ContentLifetime::Transient, VsmMaxInvalidationInputs, sizeof(float) * 4u + sizeof(uint32_t) * 4u, false);
    m_boundsInvalidationBuffer->SetAllowAlias(false);
    m_boundsInvalidationBuffer->Materialize();
    m_boundsInvalidationBuffer->SetName("CLod.VirtualShadow.ExtensionInvalidationBounds");
}

VirtualShadowMapInvalidatePagesBindings VirtualShadowMapInvalidatePagesPass::Declare(org::PassBuilder& builder)
{
    builder.PreferQueue(org::QueueKind::Compute).AutomaticQueueAssignment();
    builder.ShaderResource(org::vsm::res::SliceCameras);
    builder.ConstantBuffer(org::vsm::res::Frame);
    return {m_services.Pipelines().DeclarePipeline(org::modules::ComputePipeline(L"VsmShaders/vsmPageManagement.hlsl",
                L"VsmInvalidateBoundsCSMain", "CLod.VirtualShadow.InvalidateBounds.PSO")),
        builder.ShaderResource(m_clipmapInfoBuffer), builder.ShaderResource(m_boundsInvalidationBuffer),
        builder.UnorderedAccess(m_pageTableTexture, {static_cast<uint32_t>(org::UAVViewType::Texture2DArrayFull)}), builder.UnorderedAccess(m_dirtyPageFlagsBuffer),
        builder.UnorderedAccess(m_pageMetadataBuffer),
        builder.UnorderedAccess(m_statsBuffer)};
}

void VirtualShadowMapInvalidatePagesPass::Update(const org::UpdateExecutionContext& executionContext)
{
    (void)executionContext;

    struct BoundsGpu {
        float centerRadius[4];
        uint32_t clipmapMask;
        uint32_t providerLabel;
        uint32_t mobility;
        uint32_t pad;
    };
    std::vector<BoundsGpu> extensionBounds;
    m_invalidateAllActiveClipmaps = false;
    if (m_extensionInvalidations) {
        auto batch = m_extensionInvalidations->Drain(
            m_state->Counters().effectiveDynamicClipmapCount.load(std::memory_order_relaxed));
        m_invalidateAllActiveClipmaps = batch.invalidateAllActiveClipmaps;
        extensionBounds.reserve(batch.bounds.size());
        for (const auto& bounds : batch.bounds) {
            extensionBounds.push_back(BoundsGpu{
                { bounds.center[0], bounds.center[1], bounds.center[2], bounds.radius },
                bounds.clipmapMask,
                bounds.providerLabel,
                static_cast<uint32_t>(bounds.mobility),
                0u });
        }
    }
    m_pendingBoundsCount = static_cast<uint32_t>(extensionBounds.size());
    if (!extensionBounds.empty()) {
        UploadBufferData(
            extensionBounds.data(),
            static_cast<uint32_t>(extensionBounds.size() * sizeof(BoundsGpu)),
            org::runtime::UploadTarget::FromShared(m_boundsInvalidationBuffer),
            0);
    }
}

VirtualShadowMapInvalidatePagesFrame VirtualShadowMapInvalidatePagesPass::Prepare(
    const VirtualShadowMapInvalidatePagesBindings&, const org::PassPrepareContext&) const
{
    return {org::vsm::ReadResolutionConfig(m_services).pageTableResolution, m_pendingBoundsCount, m_invalidateAllActiveClipmaps,
        m_state->Counters().activeLocalFaceCount.load(std::memory_order_relaxed)};
}

void VirtualShadowMapInvalidatePagesPass::Record(const VirtualShadowMapInvalidatePagesBindings& bindings,
    const VirtualShadowMapInvalidatePagesFrame& frame, org::PassRecordContext& recording) {
    org::modules::record::MiscConstants constants{};
    constants[VSM_INVALIDATE_CLIPMAP_INFO_DESCRIPTOR_INDEX] = recording.Index(bindings.clipmapInfo);
    constants[VSM_INVALIDATE_PAGE_TABLE_DESCRIPTOR_INDEX] = recording.Index(bindings.pageTable);
    constants[VSM_INVALIDATE_DIRTY_FLAGS_DESCRIPTOR_INDEX] = recording.Index(bindings.dirtyFlags);
    constants[VSM_INVALIDATE_PAGE_METADATA_DESCRIPTOR_INDEX] = recording.Index(bindings.pageMetadata);
    constants[VSM_INVALIDATE_CLIPMAP_COUNT] = VsmMaxSupportedClipmapCount;
    constants[VSM_INVALIDATE_LOCAL_FACE_COUNT] = frame.activeLocalFaceCount;
    constants[VSM_INVALIDATE_PAGE_TABLE_RESOLUTION] = frame.pageTableResolution;
    constants[VSM_INVALIDATE_STATS_DESCRIPTOR_INDEX] = recording.Index(bindings.stats);
    constants[VSM_INVALIDATE_BOUNDS_DESCRIPTOR_INDEX] = recording.Index(bindings.bounds);
    constants[VSM_INVALIDATE_BOUNDS_COUNT] = frame.pendingBoundsCount;
    constants[VSM_INVALIDATE_ALL_ACTIVE_CLIPMAPS] = frame.invalidateAllActiveClipmaps ? 1u : 0u;
    if (frame.pendingBoundsCount != 0u || frame.invalidateAllActiveClipmaps) {
        const uint32_t workCount = frame.invalidateAllActiveClipmaps
            ? frame.pageTableResolution * frame.pageTableResolution *
                (VsmFirstLocalSlice + std::min(frame.activeLocalFaceCount, VsmMaxLocalFaceCount) * VsmLocalSlicesPerFace)
            : frame.pendingBoundsCount;
        org::modules::record::DispatchCompute(recording, bindings.boundsPipeline, constants, (workCount + 63u) / 64u);
    }
}

} // namespace org::vsm
