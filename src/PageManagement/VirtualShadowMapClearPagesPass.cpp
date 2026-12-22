#include "PageManagement/VirtualShadowMapClearPagesPass.h"
#include "Render/PassBuilders.h"

#include <ORGModuleServices/Modules/ModulePipelineService.h>
#include <ORGVirtualShadowMaps/VsmLayout.h>
#include <ORGVirtualShadowMaps/VsmRootConstants.h>
#include <ORGVirtualShadowMaps/VsmSettingNames.h>
#include <ORGVirtualShadowMaps/VsmNames.h>
#include "Resources/Buffers/Buffer.h"
#include "Resources/PixelBuffer.h"

#include <ORGVirtualShadowMaps/RootConstants/vsmClearRootConstants.h>

namespace org::vsm {

VirtualShadowMapClearPagesPass::VirtualShadowMapClearPagesPass(
    org::vsm::Services services,
    std::shared_ptr<org::PixelBuffer> staticPagesTexture,
    std::shared_ptr<org::PixelBuffer> dynamicPagesTexture,
    std::shared_ptr<org::Buffer> dirtyPageFlagsBuffer,
    std::shared_ptr<org::PixelBuffer> pageTableTexture,
    std::shared_ptr<org::Buffer> pageMetadataBuffer,
    std::shared_ptr<org::Buffer> clipmapInfoBuffer,
    std::shared_ptr<org::Buffer> statsBuffer)
    : m_services(services)
    , m_staticPagesTexture(std::move(staticPagesTexture))
    , m_dynamicPagesTexture(std::move(dynamicPagesTexture))
    , m_dirtyPageFlagsBuffer(std::move(dirtyPageFlagsBuffer))
    , m_pageTableTexture(std::move(pageTableTexture))
    , m_pageMetadataBuffer(std::move(pageMetadataBuffer))
    , m_clipmapInfoBuffer(std::move(clipmapInfoBuffer))
    , m_statsBuffer(std::move(statsBuffer))
{
}

VirtualShadowMapClearPagesBindings VirtualShadowMapClearPagesPass::Declare(org::PassBuilder& builder)
{
    builder.PreferQueue(org::QueueKind::Compute).AutomaticQueueAssignment();
    builder.ShaderResource(org::vsm::res::SliceCameras);
    builder.ConstantBuffer(org::vsm::res::Frame);
    return {m_services.Pipelines().DeclarePipeline(org::modules::ComputePipeline(L"VsmShaders/vsmPageManagement.hlsl",
                L"VsmClearPhysicalPagesCSMain", "CLod.VirtualShadow.ClearPhysicalPages.PSO",
                {{L"CLOD_VSM_TWO_LAYER_CLEAR_VERSION", L"2"}})),
        builder.UnorderedAccess(m_staticPagesTexture), builder.UnorderedAccess(m_dynamicPagesTexture),
        builder.UnorderedAccess(m_dirtyPageFlagsBuffer), builder.UnorderedAccess(m_pageTableTexture, {static_cast<uint32_t>(org::UAVViewType::Texture2DArrayFull)}),
        builder.UnorderedAccess(m_pageMetadataBuffer), builder.ShaderResource(m_clipmapInfoBuffer),
        builder.UnorderedAccess(m_statsBuffer),
        m_services.GetBool(VsmDirectionalDynamicContentFilterSettingName)};
}

void VirtualShadowMapClearPagesPass::Initialize()
{
}

VirtualShadowMapClearPagesFrame VirtualShadowMapClearPagesPass::Prepare(
    const VirtualShadowMapClearPagesBindings&, const org::PassPrepareContext&) const
{
    const auto config = org::vsm::ResolveResolutionConfig(org::vsm::ReadResolutionSettings(m_services));
    return {config.pageTableResolution, config.maxPhysicalPages, config.physicalAtlasPagesWide};
}

void VirtualShadowMapClearPagesPass::ShutdownPass()
{
}

void VirtualShadowMapClearPagesPass::Record(const VirtualShadowMapClearPagesBindings& bindings,
    const VirtualShadowMapClearPagesFrame& frame, org::PassRecordContext& recording) {
    org::modules::record::MiscConstants constants{};
    constants[VSM_CLEAR_STATIC_PAGES_DESCRIPTOR_INDEX] = recording.Index(bindings.staticPages);
    constants[VSM_CLEAR_DYNAMIC_PAGES_DESCRIPTOR_INDEX] = recording.Index(bindings.dynamicPages);
    constants[VSM_CLEAR_DIRTY_FLAGS_DESCRIPTOR_INDEX] = recording.Index(bindings.dirtyFlags);
    constants[VSM_CLEAR_PAGE_TABLE_DESCRIPTOR_INDEX] = recording.Index(bindings.pageTable);
    constants[VSM_CLEAR_PAGE_METADATA_DESCRIPTOR_INDEX] = recording.Index(bindings.pageMetadata);
    constants[VSM_CLEAR_PAGE_TABLE_RESOLUTION] = frame.pageTableResolution;
    constants[VSM_CLEAR_PHYSICAL_PAGE_COUNT] = frame.maxPhysicalPages;
    constants[VSM_CLEAR_PHYSICAL_ATLAS_PAGES_WIDE] = frame.physicalAtlasPagesWide;
    constants[VSM_CLEAR_STATS_DESCRIPTOR_INDEX] = recording.Index(bindings.stats);
    constants[VSM_CLEAR_CLIPMAP_INFO_DESCRIPTOR_INDEX] = recording.Index(bindings.clipmapInfo);
    constants[VSM_CLEAR_DYNAMIC_CONTENT_FILTER_ENABLED] = bindings.dynamicContentFilter ? 1u : 0u;
    org::modules::record::DispatchCompute(recording, bindings.pipeline, constants, frame.maxPhysicalPages);
}

} // namespace org::vsm
