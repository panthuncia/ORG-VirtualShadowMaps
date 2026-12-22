#include "PageManagement/VirtualShadowMapMarkPagesPass.h"

#include "Render/PassBuilders.h"

#include <algorithm>
#include <stdexcept>

#include <ORGModuleServices/Modules/ModulePipelineService.h>
#include <ORGVirtualShadowMaps/VsmNames.h>
#include <ORGVirtualShadowMaps/VsmLayout.h>
#include <ORGVirtualShadowMaps/VsmRootConstants.h>
#include <ORGVirtualShadowMaps/VsmSettingNames.h>
#include "Resources/Buffers/Buffer.h"
#include <ORGVirtualShadowMaps/RootConstants/vsmClearUintBufferRootConstants.h>
#include <ORGVirtualShadowMaps/RootConstants/vsmMarkBlocksRootConstants.h>

namespace org::vsm {

VirtualShadowMapMarkPagesPass::VirtualShadowMapMarkPagesPass(
    org::vsm::Services services,
    std::shared_ptr<org::vsm::State> state,
    std::shared_ptr<org::Buffer> tileWorkBuffer,
    std::shared_ptr<org::Buffer> tileCountBuffer,
    std::shared_ptr<org::Buffer> indirectArgsBuffer,
    std::shared_ptr<org::Buffer> markedBlocksMaskBuffer,
    std::shared_ptr<org::Buffer> markedBlocksListBuffer,
    std::shared_ptr<org::Buffer> markedBlocksCountBuffer,
    std::shared_ptr<org::Buffer> receiverSubpageMaskBuffer,
    uint32_t maskReceiverSubpageMode)
    : m_services(services)
    , m_state(std::move(state))
    , m_tileWorkBuffer(std::move(tileWorkBuffer))
    , m_tileCountBuffer(std::move(tileCountBuffer))
    , m_indirectArgsBuffer(std::move(indirectArgsBuffer))
    , m_markedBlocksMaskBuffer(std::move(markedBlocksMaskBuffer))
    , m_markedBlocksListBuffer(std::move(markedBlocksListBuffer))
    , m_markedBlocksCountBuffer(std::move(markedBlocksCountBuffer))
    , m_receiverSubpageMaskBuffer(std::move(receiverSubpageMaskBuffer))
    , m_maskReceiverSubpageMode(maskReceiverSubpageMode)
{
}

VirtualShadowMapMarkPagesBindings VirtualShadowMapMarkPagesPass::Declare(org::PassBuilder& declaration)
{
    declaration.PreferQueue(org::QueueKind::Compute).AutomaticQueueAssignment();
    auto* builder = &declaration;
    builder->ConstantBuffer(org::vsm::res::Frame);
    // Local light faces' slice rows and cameras.
    builder->ShaderResource(org::vsm::res::SliceCameras);
    org::modules::CommandSignatureDesc signature;
    signature.args = {{.kind = rhi::IndirectArgKind::Dispatch}};
    signature.byteStride = sizeof(org::vsm::DispatchIndirectCommand);
    signature.name = "CLod.VirtualShadow.MarkPages.Signature";
    VirtualShadowMapMarkPagesBindings bindings{
        m_services.Pipelines().DeclarePipeline(org::modules::ComputePipeline(L"VsmShaders/vsmPageManagement.hlsl",
            L"VsmMarkBlocksCSMain", "CLod.VirtualShadow.MarkPages.PSO")),
        m_services.Pipelines().DeclarePipeline(org::modules::ComputePipeline(L"VsmShaders/vsmPageManagement.hlsl",
            L"VsmClearUintBufferCSMain", "CLod.VirtualShadow.MarkBlocks.Clear.PSO")),
        m_services.Pipelines().DeclarePipeline(org::modules::ComputePipeline(L"VsmShaders/vsmPageManagement.hlsl",
            L"VsmClearUint2BufferCSMain", "CLod.VirtualShadow.ReceiverMask.ClearUint2.PSO")),
        m_services.Pipelines().DeclareCommandSignature(signature),
        builder->ShaderResource(m_tileWorkBuffer), builder->ShaderResource(m_tileCountBuffer),
        builder->IndirectArguments(m_indirectArgsBuffer), builder->ShaderResource(org::vsm::res::ClipmapInfo),
        builder->UnorderedAccess(m_markedBlocksMaskBuffer), builder->UnorderedAccess(m_markedBlocksListBuffer),
        builder->UnorderedAccess(m_markedBlocksCountBuffer), {}};
    if (m_receiverSubpageMaskBuffer) {
        bindings.receiverMask = builder->UnorderedAccess(m_receiverSubpageMaskBuffer);
    }
    return bindings;
}



void VirtualShadowMapMarkPagesPass::Update(const org::UpdateExecutionContext& executionContext)
{
    const auto frame = org::vsm::ReadFrame(executionContext.hostData);
    m_activeClipmapCount = (std::min)(frame ? frame->directionalClipmapCount : 0u, VsmMaxSupportedClipmapCount);
    m_receiverSubpageMode = m_receiverSubpageMaskBuffer ? m_maskReceiverSubpageMode : VsmReceiverSubpageModeOff;
}

VirtualShadowMarkFrameData VirtualShadowMapMarkPagesPass::Prepare(
    const VirtualShadowMapMarkPagesBindings& bindings, const org::PassPrepareContext& preparation) const
{
    const auto frame = org::vsm::ReadFrame(preparation.preparationData);
    const uint32_t width = frame ? frame->renderWidth : 0u;
    const uint32_t height = frame ? frame->renderHeight : 0u;
    if (m_receiverSubpageMode != VsmReceiverSubpageModeOff && !bindings.receiverMask)
        throw std::logic_error("receiver subpage mode requires a declared mask");
    return {width, height, m_activeClipmapCount, m_receiverSubpageMode,
        m_state->Counters().activeLocalFaceCount.load(std::memory_order_relaxed),
        VsmActiveSliceCount(m_state->Counters().activeLocalFaceCount.load(std::memory_order_relaxed))};
}

void VirtualShadowMapMarkPagesPass::Record(const VirtualShadowMapMarkPagesBindings& bindings,
    const VirtualShadowMarkFrameData& frame, org::PassRecordContext& recording)
{
    auto& commands = recording.Commands();
    org::modules::record::MiscConstants clearMask{};
    clearMask[VSM_CLEAR_UINT_BUFFER_DESCRIPTOR_INDEX] = recording.Index(bindings.mask);
    // Only active slices are ever marked.
    const uint32_t markedBlockCount = frame.sliceCount * VsmMaxBlocksPerClipmap;
    clearMask[VSM_CLEAR_UINT_BUFFER_COUNT] = markedBlockCount;
    const bool receiver = frame.receiverSubpageMode != VsmReceiverSubpageModeOff;

    recording.BindComputePipeline(bindings.clearPipeline);
    org::modules::record::PushMiscConstants(recording, clearMask);
    commands.Dispatch((markedBlockCount + 63u) / 64u, 1u, 1u);
    if (receiver) {
        org::modules::record::MiscConstants clearReceiver = clearMask;
        clearReceiver[VSM_CLEAR_UINT_BUFFER_DESCRIPTOR_INDEX] = recording.Index(*bindings.receiverMask);
        const uint32_t receiverPageCount = frame.sliceCount *
            VsmMaxPageTableResolution * VsmMaxPageTableResolution;
        clearReceiver[VSM_CLEAR_UINT_BUFFER_COUNT] = receiverPageCount;
        recording.BindComputePipeline(frame.receiverSubpageMode == VsmReceiverSubpageMode8x8
            ? bindings.clearUint2Pipeline : bindings.clearPipeline);
        org::modules::record::PushMiscConstants(recording, clearReceiver);
        commands.Dispatch((receiverPageCount + 63u) / 64u, 1u, 1u);
        recording.BindComputePipeline(bindings.clearPipeline);
    }
    org::modules::record::MiscConstants clearCount = clearMask;
    clearCount[VSM_CLEAR_UINT_BUFFER_DESCRIPTOR_INDEX] = recording.Index(bindings.count);
    clearCount[VSM_CLEAR_UINT_BUFFER_COUNT] = 1u;
    org::modules::record::PushMiscConstants(recording, clearCount);
    commands.Dispatch(1u, 1u, 1u);

    constexpr auto uav = rhi::ResourceAccessType::UnorderedAccess;
    if (receiver) recording.BufferBarriers({bindings.mask.Resource(), bindings.count.Resource(), bindings.receiverMask->Resource()}, uav, uav);
    else recording.BufferBarriers({bindings.mask.Resource(), bindings.count.Resource()}, uav, uav);

    org::modules::record::MiscConstants mark{};
    mark[VSM_MARK_BLOCKS_TILE_WORK_DESCRIPTOR_INDEX] = recording.Index(bindings.tileWork);
    mark[VSM_MARK_BLOCKS_TILE_COUNT_DESCRIPTOR_INDEX] = recording.Index(bindings.tileCount);
    mark[VSM_MARK_BLOCKS_SCREEN_WIDTH] = frame.screenWidth;
    mark[VSM_MARK_BLOCKS_SCREEN_HEIGHT] = frame.screenHeight;
    mark[VSM_MARK_BLOCKS_ACTIVE_CLIPMAP_COUNT] = frame.activeClipmapCount;
    mark[VSM_MARK_BLOCKS_CLIPMAP_INFO_DESCRIPTOR_INDEX] = recording.Index(bindings.clipmapData);
    mark[VSM_MARK_BLOCKS_MASK_DESCRIPTOR_INDEX] = recording.Index(bindings.mask);
    mark[VSM_MARK_BLOCKS_LIST_DESCRIPTOR_INDEX] = recording.Index(bindings.list);
    mark[VSM_MARK_BLOCKS_COUNT_DESCRIPTOR_INDEX] = recording.Index(bindings.count);
    mark[VSM_MARK_BLOCKS_RECEIVER_MASK_DESCRIPTOR_INDEX] = bindings.receiverMask ? recording.Index(*bindings.receiverMask) : 0u;
    mark[VSM_MARK_BLOCKS_RECEIVER_MASK_ENABLED] = frame.receiverSubpageMode;
    mark[VSM_MARK_BLOCKS_LOCAL_FACE_COUNT] = frame.localFaceCount;
    org::modules::record::DispatchComputeIndirect(recording, bindings.markPipeline, mark, bindings.commandSignature, bindings.indirectArgs);
}

} // namespace org::vsm
