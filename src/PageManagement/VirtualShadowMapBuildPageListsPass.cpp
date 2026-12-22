#include "PageManagement/VirtualShadowMapBuildPageListsPass.h"
#include "Render/PassBuilders.h"

#include <ORGModuleServices/Modules/ModulePipelineService.h>
#include <ORGVirtualShadowMaps/VsmLayout.h>
#include <ORGVirtualShadowMaps/VsmRootConstants.h>
#include <ORGVirtualShadowMaps/VsmSettingNames.h>
#include <ORGVirtualShadowMaps/VsmNames.h>
#include "Resources/Buffers/Buffer.h"
#include "Resources/PixelBuffer.h"

#include <ORGVirtualShadowMaps/RootConstants/vsmBuildPageListsRootConstants.h>

namespace org::vsm {

VirtualShadowMapBuildPageListsPass::VirtualShadowMapBuildPageListsPass(
    org::vsm::Services services,
    std::shared_ptr<org::PixelBuffer> pageTableTexture,
    std::shared_ptr<org::Buffer> pageMetadataBuffer,
    std::shared_ptr<org::Buffer> allocationCountBuffer,
    std::shared_ptr<org::Buffer> freePhysicalPagesBuffer,
    std::shared_ptr<org::Buffer> reusablePhysicalPagesBuffer,
    std::shared_ptr<org::Buffer> pageListHeaderBuffer)
    : m_services(services)
    , m_pageTableTexture(std::move(pageTableTexture))
    , m_pageMetadataBuffer(std::move(pageMetadataBuffer))
    , m_allocationCountBuffer(std::move(allocationCountBuffer))
    , m_freePhysicalPagesBuffer(std::move(freePhysicalPagesBuffer))
    , m_reusablePhysicalPagesBuffer(std::move(reusablePhysicalPagesBuffer))
    , m_pageListHeaderBuffer(std::move(pageListHeaderBuffer))
{
}

VirtualShadowMapBuildPageListsBindings VirtualShadowMapBuildPageListsPass::Declare(org::PassBuilder& builder)
{
    builder.PreferQueue(org::QueueKind::Compute).AutomaticQueueAssignment();
    builder.ConstantBuffer(org::vsm::res::Frame);
    return {m_services.Pipelines().DeclarePipeline(org::modules::ComputePipeline(L"VsmShaders/vsmPageManagement.hlsl",
                L"VsmBuildPageListsCSMain", "CLod.VirtualShadow.BuildPageLists.PSO")),
        builder.ShaderResource(m_pageTableTexture, {static_cast<uint32_t>(org::SRVViewType::Texture2DArrayFull)}), builder.ShaderResource(m_pageMetadataBuffer),
        builder.ShaderResource(m_allocationCountBuffer), builder.UnorderedAccess(m_freePhysicalPagesBuffer),
        builder.UnorderedAccess(m_reusablePhysicalPagesBuffer), builder.UnorderedAccess(m_pageListHeaderBuffer)};
}

void VirtualShadowMapBuildPageListsPass::Initialize() {}

VirtualShadowMapBuildPageListsFrame VirtualShadowMapBuildPageListsPass::Prepare(
    const VirtualShadowMapBuildPageListsBindings&, const org::PassPrepareContext&) const {
    const auto config = org::vsm::ResolveResolutionConfig(org::vsm::ReadResolutionSettings(m_services));
    return {config.maxPhysicalPages, config.pageTableResolution};
}

void VirtualShadowMapBuildPageListsPass::ShutdownPass() {}

void VirtualShadowMapBuildPageListsPass::Record(const VirtualShadowMapBuildPageListsBindings& bindings,
    const VirtualShadowMapBuildPageListsFrame& frame, org::PassRecordContext& recording) {
    org::modules::record::MiscConstants constants{};
    constants[VSM_BUILD_PAGE_LISTS_PAGE_TABLE_DESCRIPTOR_INDEX] = recording.Index(bindings.pageTable);
    constants[VSM_BUILD_PAGE_LISTS_PAGE_METADATA_DESCRIPTOR_INDEX] = recording.Index(bindings.pageMetadata);
    constants[VSM_BUILD_PAGE_LISTS_FREE_PAGES_DESCRIPTOR_INDEX] = recording.Index(bindings.freePages);
    constants[VSM_BUILD_PAGE_LISTS_REUSABLE_PAGES_DESCRIPTOR_INDEX] = recording.Index(bindings.reusablePages);
    constants[VSM_BUILD_PAGE_LISTS_HEADER_DESCRIPTOR_INDEX] = recording.Index(bindings.header);
    constants[VSM_BUILD_PAGE_LISTS_PHYSICAL_PAGE_COUNT] = frame.maxPhysicalPages;
    constants[VSM_BUILD_PAGE_LISTS_PAGE_TABLE_RESOLUTION] = frame.pageTableResolution;
    constants[VSM_BUILD_PAGE_LISTS_ALLOCATION_COUNT_DESCRIPTOR_INDEX] = recording.Index(bindings.allocationCount);
    org::modules::record::DispatchCompute(recording, bindings.pipeline, constants, 1);
}

} // namespace org::vsm
