#include "PageManagement/VirtualShadowMapFreeWrappedPagesPass.h"
#include "Render/PassBuilders.h"

#include <ORGModuleServices/Modules/ModulePipelineService.h>
#include <ORGVirtualShadowMaps/VsmLayout.h>
#include <ORGVirtualShadowMaps/VsmRootConstants.h>
#include <ORGVirtualShadowMaps/VsmSettingNames.h>
#include "Resources/Buffers/Buffer.h"
#include "Resources/PixelBuffer.h"

#include <ORGVirtualShadowMaps/RootConstants/vsmFreeWrappedRootConstants.h>

namespace org::vsm {

VirtualShadowMapFreeWrappedPagesPass::VirtualShadowMapFreeWrappedPagesPass(
    org::vsm::Services services,
    std::shared_ptr<org::PixelBuffer> pageTableTexture,
    std::shared_ptr<org::Buffer> pageMetadataBuffer,
    std::shared_ptr<org::Buffer> clipmapInfoBuffer,
    std::shared_ptr<org::Buffer> statsBuffer)
    : m_services(services)
    , m_pageTableTexture(std::move(pageTableTexture))
    , m_pageMetadataBuffer(std::move(pageMetadataBuffer))
    , m_clipmapInfoBuffer(std::move(clipmapInfoBuffer))
    , m_statsBuffer(std::move(statsBuffer))
{
}

VirtualShadowMapFreeWrappedPagesBindings VirtualShadowMapFreeWrappedPagesPass::Declare(org::PassBuilder& builder)
{
    builder.PreferQueue(org::QueueKind::Compute).AutomaticQueueAssignment();
    return {m_services.Pipelines().DeclarePipeline(org::modules::ComputePipeline(L"VsmShaders/vsmPageManagement.hlsl",
                L"VsmFreeWrappedPagesCSMain", "CLod.VirtualShadow.FreeWrappedPages.PSO")),
        builder.UnorderedAccess(m_pageTableTexture, {static_cast<uint32_t>(org::UAVViewType::Texture2DArrayFull)}), builder.UnorderedAccess(m_pageMetadataBuffer),
        builder.ShaderResource(m_clipmapInfoBuffer), builder.UnorderedAccess(m_statsBuffer)};
}

void VirtualShadowMapFreeWrappedPagesPass::Initialize() {}

VirtualShadowMapFreeWrappedPagesFrame VirtualShadowMapFreeWrappedPagesPass::Prepare(
    const VirtualShadowMapFreeWrappedPagesBindings&, const org::PassPrepareContext&) const {
    const auto config = org::vsm::ResolveResolutionConfig(org::vsm::ReadResolutionSettings(m_services));
    return {config.pageTableResolution, config.maxPhysicalPages};
}

void VirtualShadowMapFreeWrappedPagesPass::ShutdownPass() {}

void VirtualShadowMapFreeWrappedPagesPass::Record(const VirtualShadowMapFreeWrappedPagesBindings& bindings,
    const VirtualShadowMapFreeWrappedPagesFrame& frame, org::PassRecordContext& recording) {
    org::modules::record::MiscConstants constants{};
    constants[VSM_FREE_WRAPPED_PAGE_TABLE_DESCRIPTOR_INDEX] = recording.Index(bindings.pageTable);
    constants[VSM_FREE_WRAPPED_PAGE_METADATA_DESCRIPTOR_INDEX] = recording.Index(bindings.pageMetadata);
    constants[VSM_FREE_WRAPPED_CLIPMAP_INFO_DESCRIPTOR_INDEX] = recording.Index(bindings.clipmapInfo);
    constants[VSM_FREE_WRAPPED_STATS_DESCRIPTOR_INDEX] = recording.Index(bindings.stats);
    constants[VSM_FREE_WRAPPED_PAGE_TABLE_RESOLUTION] = frame.pageTableResolution;
    constants[VSM_FREE_WRAPPED_CLIPMAP_COUNT] = VsmMaxSupportedClipmapCount;
    constants[VSM_FREE_WRAPPED_PHYSICAL_PAGE_COUNT] = frame.maxPhysicalPages;
    const uint32_t groups = (frame.pageTableResolution + 7u) / 8u;
    org::modules::record::DispatchCompute(recording, bindings.pipeline, constants, groups, groups, VsmMaxSupportedClipmapCount);
}

} // namespace org::vsm
