#include "PageManagement/VirtualShadowMapBuildMarkTilesPass.h"
#include "Render/PassBuilders.h"

#include <ORGVirtualShadowMaps/VsmNames.h>
#include <ORGModuleServices/Modules/ModulePipelineService.h>
#include <ORGVirtualShadowMaps/VsmLayout.h>
#include <ORGVirtualShadowMaps/VsmRootConstants.h>
#include <ORGVirtualShadowMaps/VsmSettingNames.h>
#include "Render/Runtime/UploadTypes.h"
#include "Resources/Buffers/Buffer.h"
#include <ORGVirtualShadowMaps/RootConstants/vsmBuildMarkTilesRootConstants.h>

namespace org::vsm {

VirtualShadowMapBuildMarkTilesPass::VirtualShadowMapBuildMarkTilesPass(
    org::vsm::Services services,
    std::shared_ptr<org::Buffer> tileWorkBuffer,
    std::shared_ptr<org::Buffer> tileCountBuffer,
    std::shared_ptr<org::Buffer> receiverRequestsBuffer)
    : m_services(services)
    , m_tileWorkBuffer(std::move(tileWorkBuffer))
    , m_tileCountBuffer(std::move(tileCountBuffer))
    , m_receiverRequestsBuffer(std::move(receiverRequestsBuffer))
{
}

VirtualShadowMapBuildMarkTilesBindings VirtualShadowMapBuildMarkTilesPass::Declare(org::PassBuilder& builder)
{
    builder.PreferQueue(org::QueueKind::Compute).AutomaticQueueAssignment();
    builder.ConstantBuffer(org::vsm::res::Frame);
    builder.ShaderResource(Subresources(org::vsm::in::view::PrimaryLinearDepth, org::Mip{ 0, 1 }));
    return {m_services.Pipelines().DeclarePipeline(org::modules::ComputePipeline(L"VsmShaders/vsmPageManagement.hlsl",
                L"VsmBuildMarkTilesCSMain", "CLod.VirtualShadow.BuildMarkTiles.PSO")),
        builder.UnorderedAccess(m_tileWorkBuffer), builder.UnorderedAccess(m_tileCountBuffer),
        builder.UnorderedAccess(m_receiverRequestsBuffer)};
}

void VirtualShadowMapBuildMarkTilesPass::Initialize() {}

void VirtualShadowMapBuildMarkTilesPass::Update(const org::UpdateExecutionContext& executionContext)
{
    (void)executionContext;
    const uint32_t zero = 0u;
    UploadBufferData(&zero, sizeof(uint32_t), org::runtime::UploadTarget::FromShared(m_tileCountBuffer), 0);
}

VirtualShadowMapBuildMarkTilesFrame VirtualShadowMapBuildMarkTilesPass::Prepare(
    const VirtualShadowMapBuildMarkTilesBindings&, const org::PassPrepareContext& preparation) const {
    const auto frame = org::vsm::ReadFrame(preparation.preparationData);
    if (!frame) return {};
    return {frame->renderWidth, frame->renderHeight};
}

void VirtualShadowMapBuildMarkTilesPass::ShutdownPass() {}

void VirtualShadowMapBuildMarkTilesPass::Record(const VirtualShadowMapBuildMarkTilesBindings& bindings,
    const VirtualShadowMapBuildMarkTilesFrame& frame, org::PassRecordContext& recording) {
    org::modules::record::MiscConstants constants{};
    constants[VSM_BUILD_MARK_TILES_TILE_WORK_DESCRIPTOR_INDEX] = recording.Index(bindings.tileWork);
    constants[VSM_BUILD_MARK_TILES_TILE_COUNT_DESCRIPTOR_INDEX] = recording.Index(bindings.tileCount);
    constants[VSM_BUILD_MARK_TILES_SCREEN_WIDTH] = frame.screenWidth;
    constants[VSM_BUILD_MARK_TILES_SCREEN_HEIGHT] = frame.screenHeight;
    constants[VSM_BUILD_MARK_TILES_MAX_TILE_COUNT] = VsmMaxMarkTileCount;
    constants[VSM_BUILD_MARK_TILES_RECEIVER_REQUESTS_DESCRIPTOR_INDEX] = recording.Index(bindings.receiverRequests);
    org::modules::record::DispatchCompute(recording, bindings.pipeline, constants,
        (frame.screenWidth + VsmMarkTileSize - 1u) / VsmMarkTileSize,
        (frame.screenHeight + VsmMarkTileSize - 1u) / VsmMarkTileSize);
}

} // namespace org::vsm
