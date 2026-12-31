#include "PageManagement/VirtualShadowMapSetupPass.h"
#include "Render/PassBuilders.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <vector>

#include <spdlog/spdlog.h>

#include <ORGVirtualShadowMaps/VsmMath.h>

#include <ORGModuleServices/Modules/ModulePipelineService.h>
#include <ORGModuleServices/Modules/SceneContracts.h>
#include <ORGVirtualShadowMaps/VsmFrame.h>
#include <ORGVirtualShadowMaps/VsmLayout.h>
#include <ORGVirtualShadowMaps/VsmNames.h>
#include <ORGVirtualShadowMaps/VsmRootConstants.h>
#include <ORGVirtualShadowMaps/VsmSettingNames.h>
#include <ORGVirtualShadowMaps/VsmWriter.h>
#include "Render/Runtime/UploadTypes.h"
#include "Resources/Buffers/Buffer.h"
#include "Resources/PixelBuffer.h"
#include <ORGVirtualShadowMaps/RootConstants/vsmSetupRootConstants.h>
#include <ORGVirtualShadowMaps/VsmSettings.h>

namespace org::vsm {

namespace {

// A view's camera (the host's, org::modules::scene::Camera) in DirectXMath types, for the setup's math.
struct ViewCamera {
    DirectX::XMFLOAT4 positionWorldSpace;
    DirectX::XMMATRIX view;
    DirectX::XMMATRIX viewInverse;
    DirectX::XMMATRIX projectionInverse;
    DirectX::XMMATRIX viewProjection;
    DirectX::XMMATRIX prevView;
    DirectX::XMMATRIX prevJitteredProjection;
    DirectX::XMMATRIX unjitteredProjection;
    float zNear = 0.0f;
    float zFar = 0.0f;
    uint32_t isOrtho = 0u;
};

DirectX::XMMATRIX LoadMatrix(const org::modules::scene::Float4x4& m)
{
    return DirectX::XMLoadFloat4x4(reinterpret_cast<const DirectX::XMFLOAT4X4*>(&m));
}

ViewCamera AsViewCamera(const org::modules::scene::Camera& camera)
{
    ViewCamera result;
    result.positionWorldSpace = DirectX::XMFLOAT4(
        camera.positionWorldSpace.x, camera.positionWorldSpace.y, camera.positionWorldSpace.z, camera.positionWorldSpace.w);
    result.view = LoadMatrix(camera.view);
    result.viewInverse = LoadMatrix(camera.viewInverse);
    result.projectionInverse = LoadMatrix(camera.projectionInverse);
    result.viewProjection = LoadMatrix(camera.viewProjection);
    result.prevView = LoadMatrix(camera.prevView);
    result.prevJitteredProjection = LoadMatrix(camera.prevJitteredProjection);
    result.unjitteredProjection = LoadMatrix(camera.unjitteredProjection);
    result.zNear = camera.zNear;
    result.zFar = camera.zFar;
    result.isOrtho = camera.isOrtho;
    return result;
}

VsmResolutionConfig GetVirtualShadowResolutionConfig(const org::vsm::Services& services)
{
    return org::vsm::ReadResolutionConfig(services);
}

uint32_t WrapPageOffset(int64_t pageCoord, uint32_t pageTableResolution)
{
    if (pageTableResolution == 0u) {
        return 0u;
    }

    const int64_t resolution = static_cast<int64_t>(pageTableResolution);
    int64_t wrapped = pageCoord % resolution;
    if (wrapped < 0) {
        wrapped += resolution;
    }

    return static_cast<uint32_t>(wrapped);
}

float ExtractOrthographicWidth(const DirectX::XMMATRIX& projection)
{
    const float m11 = DirectX::XMVectorGetX(projection.r[0]);
    return std::abs(m11) > 1.0e-6f ? (2.0f / std::abs(m11)) : 0.0f;
}

float ExtractOrthographicHeight(const DirectX::XMMATRIX& projection)
{
    const float m22 = DirectX::XMVectorGetY(projection.r[1]);
    return std::abs(m22) > 1.0e-6f ? (2.0f / std::abs(m22)) : 0.0f;
}

bool NearlyEqualFloat(float lhs, float rhs, float epsilon = 1.0e-5f)
{
    return std::abs(lhs - rhs) <= epsilon * std::max(std::max(std::abs(lhs), std::abs(rhs)), 1.0f);
}

// For sizes, which can all be far below 1 in a small scene.
bool NearlyEqualSize(float lhs, float rhs, float epsilon = 1.0e-5f)
{
    return std::abs(lhs - rhs) <= epsilon * std::max(std::abs(lhs), std::abs(rhs));
}

// The direction an orthographic view looks along (right-handed, row vectors): what the light's pages are rendered from.
DirectX::XMFLOAT3 ViewDirection(const DirectX::XMMATRIX& view)
{
    return DirectX::XMFLOAT3(-DirectX::XMVectorGetZ(view.r[0]), -DirectX::XMVectorGetZ(view.r[1]), -DirectX::XMVectorGetZ(view.r[2]));
}

bool ClipmapStructureEquals(const VsmClipmapInfo& lhs, const VsmClipmapInfo& rhs)
{
    return NearlyEqualSize(lhs.texelWorldSize, rhs.texelWorldSize) &&
        NearlyEqualFloat(lhs.directionalLodBias, rhs.directionalLodBias) &&
        NearlyEqualFloat(lhs.depthNear, rhs.depthNear) &&
        NearlyEqualFloat(lhs.depthRange, rhs.depthRange) &&
        lhs.pageTableLayer == rhs.pageTableLayer &&
        lhs.clipLevel == rhs.clipLevel &&
    ((lhs.flags & VsmClipmapValidFlag) == (rhs.flags & VsmClipmapValidFlag));
}

bool IsClipmapValid(const VsmClipmapInfo& clipmapInfo)
{
    return (clipmapInfo.flags & VsmClipmapValidFlag) != 0u;
}

int32_t ClampClearOffset(int64_t delta, uint32_t pageTableResolution)
{
    if (pageTableResolution == 0u) {
        return 0;
    }

    const int64_t limit = static_cast<int64_t>(pageTableResolution);
    if (delta >= limit) {
        return static_cast<int32_t>(pageTableResolution);
    }
    if (delta <= -limit) {
        return -static_cast<int32_t>(pageTableResolution);
    }

    return static_cast<int32_t>(delta);
}

} // namespace

VirtualShadowMapSetupPass::VirtualShadowMapSetupPass(
    org::vsm::Services services,
    std::shared_ptr<org::vsm::State> state,
    std::shared_ptr<org::PixelBuffer> pageTableTexture,
    std::shared_ptr<org::Buffer> pageMetadataBuffer,
    std::shared_ptr<org::Buffer> allocationCountBuffer,
    std::shared_ptr<org::Buffer> dirtyPageFlagsBuffer,
    std::shared_ptr<org::Buffer> clipmapInfoBuffer,
    std::shared_ptr<org::Buffer> frameBuffer,
    std::shared_ptr<org::Buffer> sliceCameraBuffer,
    std::shared_ptr<org::Buffer> viewSliceBuffer,
    std::shared_ptr<org::Buffer> statsBuffer,
    std::shared_ptr<org::Buffer> fallbackCandidateCountBuffer,
    std::shared_ptr<org::Buffer> writersIncompleteBuffer,
    std::shared_ptr<org::vsm::WriterRegistry> virtualShadowCasters,
    std::shared_ptr<org::vsm::SetupHistory> history,
    std::shared_ptr<org::PixelBuffer> physicalPagesTexture,
    std::shared_ptr<org::PixelBuffer> staticPhysicalPagesTexture)
    : m_services(services)
    , m_state(std::move(state))
    , m_pageTableTexture(std::move(pageTableTexture))
    , m_pageMetadataBuffer(std::move(pageMetadataBuffer))
    , m_allocationCountBuffer(std::move(allocationCountBuffer))
    , m_dirtyPageFlagsBuffer(std::move(dirtyPageFlagsBuffer))
    , m_clipmapInfoBuffer(std::move(clipmapInfoBuffer))
    , m_frameBuffer(std::move(frameBuffer))
    , m_sliceCameraBuffer(std::move(sliceCameraBuffer))
    , m_viewSliceBuffer(std::move(viewSliceBuffer))
    , m_statsBuffer(std::move(statsBuffer))
    , m_fallbackCandidateCountBuffer(std::move(fallbackCandidateCountBuffer))
    , m_writersIncompleteBuffer(std::move(writersIncompleteBuffer))
    , m_virtualShadowCasters(std::move(virtualShadowCasters))
    , m_physicalPagesTexture(std::move(physicalPagesTexture))
    , m_staticPhysicalPagesTexture(std::move(staticPhysicalPagesTexture))
    , m_history(std::move(history))
{
}

VirtualShadowMapSetupBindings VirtualShadowMapSetupPass::Declare(org::PassBuilder& builder)
{
    builder.PreferQueue(org::QueueKind::Compute).AutomaticQueueAssignment();
    builder.UnorderedAccess(
        m_sliceCameraBuffer,
        m_viewSliceBuffer,
        m_writersIncompleteBuffer);
    builder.ConstantBuffer(m_frameBuffer);
    return {m_services.Pipelines().DeclarePipeline(org::modules::ComputePipeline(L"VsmShaders/vsmPageManagement.hlsl",
                L"VsmSetupCSMain", "CLod.VirtualShadow.Setup.PSO")),
        builder.UnorderedAccess(m_pageTableTexture, {static_cast<uint32_t>(org::UAVViewType::Texture2DArrayFull)}), builder.UnorderedAccess(m_pageMetadataBuffer),
        builder.UnorderedAccess(m_allocationCountBuffer), builder.UnorderedAccess(m_dirtyPageFlagsBuffer),
        builder.UnorderedAccess(m_clipmapInfoBuffer),
        builder.UnorderedAccess(m_statsBuffer),
        builder.UnorderedAccess(m_fallbackCandidateCountBuffer)};
}

void VirtualShadowMapSetupPass::Initialize() {}

void VirtualShadowMapSetupPass::Update(const org::UpdateExecutionContext& executionContext)
{
    const bool disableVirtualShadowPageCaching =
        m_services.GetBool(VsmDisableVirtualShadowPageCachingSettingName);
    const auto frame = org::vsm::ReadFrame(executionContext.hostData);
    auto& history = *m_history;
    std::scoped_lock historyLock(history.mutex);
    const std::array<uint64_t, 4> backings{m_pageTableTexture->GetBackingGeneration(), m_physicalPagesTexture->GetBackingGeneration(),
        m_staticPhysicalPagesTexture->GetBackingGeneration(), m_pageMetadataBuffer->GetBackingGeneration()};
    const uint32_t frameIndex = frame ? frame->frameIndex : history.frameIndex + 1u;
    const bool leftOutCastersDrawn = m_state->TakeLeftOutCastersDrawn();
    const char* startsOver = !history.clipmapInfosValid ? "nothing cached"
        : history.backings != backings ? "new memory"
        : frameIndex != history.frameIndex + 1u ? "frames without shadow maps in between"
        : leftOutCastersDrawn ? "casters whose pipelines were building can be drawn" : nullptr;
    if (startsOver) history.Forget();
    if (m_firstSetup || startsOver) {
        spdlog::info("VSM: {} the shadow cache at frame {}{}{}", startsOver ? "starts" : "a new graph continues", frameIndex,
            startsOver ? ": " : "", startsOver ? startsOver : "");
    }
    m_firstSetup = false;
    history.backings = backings;
    history.frameIndex = frameIndex;
    const bool renderResolutionChanged =
        frame != nullptr &&
        history.renderResolutionValid &&
        (history.renderResolution.x != frame->renderWidth ||
            history.renderResolution.y != frame->renderHeight);
    if (renderResolutionChanged) {
        // Virtual shadow page marking samples the primary linear-depth texture
        // before the current frame repopulates it, so a resolution change needs
        // one reset for the resize frame and one more once the new-size depth is valid.
        history.pendingRenderResolutionResetFrames = 2u;
    }
    const bool renderResolutionResetPending = history.pendingRenderResolutionResetFrames > 0u;
    const bool forceResetResources = disableVirtualShadowPageCaching || renderResolutionResetPending;
    m_feedbackRecoveryRefresh =
        m_state->FeedbackRecoveryRequest().exchange(
            false,
            std::memory_order_acq_rel);
    if (renderResolutionResetPending) {
        --history.pendingRenderResolutionResetFrames;
    }
    const VsmResolutionConfig virtualShadowConfig = GetVirtualShadowResolutionConfig(m_services);
    const uint32_t virtualShadowResolution = virtualShadowConfig.virtualResolution;
    const uint32_t virtualShadowPageTableResolution = virtualShadowConfig.pageTableResolution;
    const uint32_t virtualShadowPhysicalPageCount = virtualShadowConfig.maxPhysicalPages;
    const uint32_t virtualShadowPhysicalAtlasPagesWide = virtualShadowConfig.physicalAtlasPagesWide;
    const uint32_t virtualShadowPhysicalAtlasPagesHigh = virtualShadowConfig.physicalAtlasPagesHigh;

    m_resetReasonForced = forceResetResources;
    m_resetReasonNoPreviousState = !history.clipmapInfosValid;
    m_resetReasonStructureMismatch = false;
    m_resetReasonLightDirectionChanged = false;
    m_resetResources = m_resetReasonForced || m_resetReasonNoPreviousState;

    VsmFrameInfo frameInfo{};
    std::vector<VsmClipmapInfo> clipmapInfos(VsmMaxSliceCount);
    // org::vsm::res::ViewSlices: the first slice each camera buffer index renders.
    std::vector<uint32_t> viewSlices(VsmMaxViewRowCount, VsmInvalidSlice);
    std::vector<VsmSliceCamera> sliceCameras(VsmMaxSliceCount);
    const auto setViewRow = [&](uint32_t cameraBufferIndex, uint32_t slice) {
        if (cameraBufferIndex >= VsmMaxViewRowCount) {
            if (!m_warnedViewRowOverflow) {
                spdlog::warn("Virtual shadow view with camera buffer index {} has no view row (at most {}); it renders nothing",
                    cameraBufferIndex, VsmMaxViewRowCount);
                m_warnedViewRowOverflow = true;
            }
            return;
        }
        viewSlices[cameraBufferIndex] = slice;
    };
    VsmMainCameraInfo& compactMainCamera = frameInfo.primary;
    DirectX::XMFLOAT3 currentDirectionalLightDirection{};
    bool currentDirectionalLightDirectionValid = false;
    uint32_t activeClipmapCount = 0u;
    const std::span<const org::vsm::FrameView> views = frame ? std::span<const org::vsm::FrameView>(frame->views) : std::span<const org::vsm::FrameView>{};

    if (frame) {
        for (const auto& view : views) {
            if (!view.primary) continue;
            const ViewCamera viewCamera = AsViewCamera(view.camera);
            compactMainCamera.positionWorldSpace = viewCamera.positionWorldSpace;
            compactMainCamera.viewInverse = viewCamera.viewInverse;
            compactMainCamera.projectionInverse = viewCamera.projectionInverse;
            compactMainCamera.view = viewCamera.view;
            compactMainCamera.viewProjection = viewCamera.viewProjection;
            compactMainCamera.prevView = viewCamera.prevView;
            compactMainCamera.prevJitteredProjection = viewCamera.prevJitteredProjection;
            frameInfo.primaryZNear = viewCamera.zNear;
            // Page marking reads the linear depth before this frame writes it, so
            // its receivers come from the previous frame's camera. Without a
            // previous frame (this pass's first) the current camera is all there is.
            const bool markWithCurrentCamera = !m_previousMarkCameraValid;
            compactMainCamera.markDepthViewInverse = markWithCurrentCamera
                ? viewCamera.viewInverse
                : DirectX::XMMatrixInverse(nullptr, viewCamera.prevView);
            compactMainCamera.markDepthProjectionInverse = markWithCurrentCamera
                ? viewCamera.projectionInverse
                // Matches projectionInverse, which inverts the jittered projection.
                : DirectX::XMMatrixInverse(nullptr, viewCamera.prevJitteredProjection);
            m_previousMarkCameraValid = true;
            break;
        }

        const auto& publishedLights = frame->lights;
        if (publishedLights && !publishedLights->directional.empty()) {
            const auto& lightViewInfo = publishedLights->directional.front();
            const uint32_t clipmapCount = std::min<uint32_t>(
                static_cast<uint32_t>(lightViewInfo.viewIds.size()),
                VsmMaxSupportedClipmapCount);
            activeClipmapCount = clipmapCount;
			// DynamicWind's world-space effect cutoff is also the distance through
			// which skinned VSM clipmaps are required. Keep the two workloads on one
			// quality control instead of allowing shadow skinning beyond wind reach.
			const float configuredSkinnedShadowRadius = (std::max)(0.0f,
				frame->deformationShadowRadius);
			const float casterDynamicShadowRadius = m_virtualShadowCasters
				? m_virtualShadowCasters->RequestedDynamicRadius()
				: 0.0f;
			const float skinnedShadowRadius = (std::max)(
				configuredSkinnedShadowRadius, casterDynamicShadowRadius);
			const int32_t dynamicClipmapOverride =
				static_cast<int32_t>(m_services.GetInt(VsmSkinnedShadowDynamicClipmapCountOverrideSettingName));
			const uint32_t clampedOverride = dynamicClipmapOverride < 0
				? 0u
				: (std::min)(static_cast<uint32_t>(dynamicClipmapOverride), clipmapCount);
			// Receivers leave a clip well inside its edge: the last dynamic clip is the one read at the radius.
			const float clipReadReach = VsmClipReadReach(virtualShadowConfig.directionalLodBias);
			bool autoBoundaryFound = skinnedShadowRadius <= 0.0f;
			constexpr uint32_t kDynamicLayerFlags = VsmClipmapDynamicSkinnedFlag | VsmClipmapDeformationAtRestFlag;
			const uint32_t dynamicLayerFlags = VsmClipmapDynamicSkinnedFlag |
				(frame->deformationAtRest ? VsmClipmapDeformationAtRestFlag : 0u);
			uint32_t effectiveDynamicClipmapCount = dynamicClipmapOverride >= 0 ? clampedOverride : 0u;
			uint32_t reclassifiedClipmapCount = 0u;

            for (uint32_t clipmapIndex = 0; clipmapIndex < clipmapCount; ++clipmapIndex) {
                const auto viewIt = std::ranges::find(views,
                    lightViewInfo.viewIds[clipmapIndex], &org::vsm::FrameView::id);
                if (viewIt == views.end()) {
                    continue;
                }
                const auto& view = *viewIt;
                const ViewCamera viewCamera = AsViewCamera(view.camera);

                const float orthoWidth = ExtractOrthographicWidth(viewCamera.unjitteredProjection);
                const float orthoHeight = ExtractOrthographicHeight(viewCamera.unjitteredProjection);
                const float virtualShadowResolutionFloat = static_cast<float>(virtualShadowResolution);
				const bool dynamicSkinnedClipmap = dynamicClipmapOverride >= 0
					? clipmapIndex < clampedOverride
					: !autoBoundaryFound;
				if (dynamicClipmapOverride < 0 && dynamicSkinnedClipmap) {
					effectiveDynamicClipmapCount = clipmapIndex + 1u;
					if (0.5f * (std::max)(orthoWidth, orthoHeight) * clipReadReach >= skinnedShadowRadius) {
						autoBoundaryFound = true;
					}
				}

                auto& clipmapInfo = clipmapInfos[clipmapIndex];
                // Offsets and matrices come from the same view snapshot. The light
                // table publishes asynchronously; pairing its offsets with this
                // frame's matrices addressed neighbouring pages for a frame or two
                // whenever a clip scrolled, flashing the whole clip.
                const int64_t pageOffsetX = view.pageOffsetX;
                const int64_t pageOffsetY = view.pageOffsetY;
                clipmapInfo.worldOriginX = viewCamera.positionWorldSpace.x;
                clipmapInfo.worldOriginY = viewCamera.positionWorldSpace.y;
                clipmapInfo.worldOriginZ = viewCamera.positionWorldSpace.z;
                clipmapInfo.texelWorldSize = std::max(orthoWidth, orthoHeight) / std::max(virtualShadowResolutionFloat, 1.0f);
                clipmapInfo.pageOffsetX = WrapPageOffset(pageOffsetX, virtualShadowPageTableResolution);
                clipmapInfo.pageOffsetY = WrapPageOffset(pageOffsetY, virtualShadowPageTableResolution);
                clipmapInfo.pageTableLayer = clipmapIndex;
                clipmapInfo.clipLevel = clipmapIndex;
				const uint32_t previousDynamicFlag = history.clipmapInfosValid
					? history.clipmapInfos[clipmapIndex].flags & kDynamicLayerFlags
					: 0u;
				const uint32_t currentDynamicFlag = dynamicSkinnedClipmap
					? dynamicLayerFlags
					: 0u;
				clipmapInfo.flags = VsmClipmapValidFlag | currentDynamicFlag;
				if (history.clipmapInfosValid && previousDynamicFlag != currentDynamicFlag) {
					clipmapInfo.flags |= VsmClipmapInvalidateFlag;
					++reclassifiedClipmapCount;
				}
                clipmapInfo.directionalLodBias = virtualShadowConfig.directionalLodBias;
                clipmapInfo.unwrappedPageOffsetX =
                    static_cast<int32_t>(pageOffsetX);
                clipmapInfo.unwrappedPageOffsetY =
                    static_cast<int32_t>(pageOffsetY);
                clipmapInfo.depthNear = viewCamera.zNear;
                clipmapInfo.depthRange = std::max(
                    viewCamera.zFar - viewCamera.zNear,
                    1.0e-6f);

                // The direction comes from the cameras too: the light table's may trail them.
                if (!currentDirectionalLightDirectionValid) {
                    currentDirectionalLightDirection = ViewDirection(viewCamera.view);
                    currentDirectionalLightDirectionValid = true;
                }

                sliceCameras[clipmapIndex].view = viewCamera.view;
                sliceCameras[clipmapIndex].projection = viewCamera.unjitteredProjection;
                sliceCameras[clipmapIndex].viewProjection = viewCamera.viewProjection;
                sliceCameras[clipmapIndex].isOrtho = viewCamera.isOrtho;
                setViewRow(view.cameraBufferIndex, clipmapIndex);
                if (history.clipmapInfosValid && IsClipmapValid(history.clipmapInfos[clipmapIndex])) {
                    clipmapInfo.clearOffsetX = ClampClearOffset(
                        pageOffsetX - history.clipmapPageOffsetX[clipmapIndex],
                        virtualShadowPageTableResolution);
                    clipmapInfo.clearOffsetY = ClampClearOffset(
                        pageOffsetY - history.clipmapPageOffsetY[clipmapIndex],
                        virtualShadowPageTableResolution);
                }
                history.clipmapPageOffsetX[clipmapIndex] = pageOffsetX;
                history.clipmapPageOffsetY[clipmapIndex] = pageOffsetY;
            }
			m_state->Counters().effectiveDynamicClipmapCount.store(
				effectiveDynamicClipmapCount, std::memory_order_relaxed);
			m_state->Counters().activeClipmapCount.store(
				clipmapCount, std::memory_order_relaxed);
			m_state->Counters().dynamicClipmapMask.store(
				effectiveDynamicClipmapCount >= 32u
					? 0xFFFFFFFFu
					: ((1u << effectiveDynamicClipmapCount) - 1u),
				std::memory_order_relaxed);
			if (reclassifiedClipmapCount != 0u) {
				m_state->Counters().classificationGeneration.fetch_add(1u, std::memory_order_relaxed);
				m_state->Counters().oneShotInvalidationCount.fetch_add(
					reclassifiedClipmapCount, std::memory_order_relaxed);
			}
        }
    }

    if (currentDirectionalLightDirectionValid && history.cachedPagesDirection.Changed(currentDirectionalLightDirection)) {
        m_resetReasonLightDirectionChanged = true;
        m_resetResources = true;
    }

    // The rows no longer carry the atlas layout: a change to it starts over, as a change to a row does.
    const std::array<uint32_t, 4> atlasLayout{virtualShadowResolution, virtualShadowPageTableResolution,
        virtualShadowPhysicalAtlasPagesWide, virtualShadowPhysicalAtlasPagesHigh};
    if (!m_resetResources && atlasLayout != history.atlasLayout) {
        m_resetReasonStructureMismatch = true;
        m_resetResources = true;
    }
    history.atlasLayout = atlasLayout;

    for (uint32_t clipmapIndex = 0; clipmapIndex < VsmMaxSupportedClipmapCount; ++clipmapIndex) {
        auto& info = clipmapInfos[clipmapIndex];
        info.pageTableLayer = clipmapIndex;
        info.directionalLodBias = virtualShadowConfig.directionalLodBias;
        if ((info.flags & VsmClipmapValidFlag) == 0u) {
            info.texelWorldSize = static_cast<float>(VsmPhysicalPageSize << clipmapIndex);
        }

        if (!m_resetResources && !ClipmapStructureEquals(info, history.clipmapInfos[clipmapIndex])) {
            m_resetReasonStructureMismatch = true;
            m_resetResources = true;
        }
    }

    std::copy_n(clipmapInfos.begin(), VsmMaxSupportedClipmapCount, history.clipmapInfos.begin());
    history.clipmapInfosValid = true;
    if (currentDirectionalLightDirectionValid) history.cachedPagesDirection.FrameSetUp(currentDirectionalLightDirection, m_resetResources);
    frameInfo.directionalLightDirection = currentDirectionalLightDirection;
    if (frame) {
        history.renderResolution = DirectX::XMUINT2(frame->renderWidth, frame->renderHeight);
        history.renderResolutionValid = true;
    }

    // Local light faces. Each owns two slices: mip 0, then mips 1-7 packed. Their pages never scroll, so the clipmap
    // offsets stay zero; a face whose light or camera changed starts over (Invalidate).
    for (uint32_t slice = VsmFirstLocalSlice; slice < VsmMaxSliceCount; ++slice) {
        auto& info = clipmapInfos[slice];
        info.pageTableLayer = slice;
    }
    uint32_t activeLocalFaceCount = 0u;
    std::array<bool, VsmMaxLocalFaceCount> localFaceSeen{};
    const float localLodBias = static_cast<float>(m_services.GetFloat(VsmLocalLodBiasSettingName));
    const float localMovingLodBias =
        static_cast<float>(m_services.GetFloat(VsmLocalMovingLodBiasSettingName));
    const bool forceLocalInvalidation =
        m_services.GetBool(VsmLocalForceInvalidateSettingName);
    const auto& publishedLocalLights = frame ? frame->lights : nullptr;
    if (publishedLocalLights) {
        // As for the sun's clips: skinned and wind-deformed casters render into a face's dynamic layer every frame only
        // where they animate, within the wind's reach of the camera. Elsewhere they are cached like rigid casters.
        const float localSkinnedShadowRadius = (std::max)((std::max)(0.0f, frame->deformationShadowRadius),
            m_virtualShadowCasters ? m_virtualShadowCasters->RequestedDynamicRadius() : 0.0f);
        const DirectX::XMVECTOR cameraPosition = DirectX::XMLoadFloat4(&compactMainCamera.positionWorldSpace);
        for (const auto& local : publishedLocalLights->local) {
            for (size_t i = 0; i < local.viewIds.size(); ++i) {
                const uint32_t face = local.firstFace + static_cast<uint32_t>(i);
                if (face >= VsmMaxLocalFaceCount) continue;
                const auto viewIt = std::ranges::find(views, local.viewIds[i], &org::vsm::FrameView::id);
                if (viewIt == views.end()) continue;
                const auto& view = *viewIt;
                const ViewCamera viewCamera = AsViewCamera(view.camera);
                const float lightDistance = DirectX::XMVectorGetX(DirectX::XMVector3Length(DirectX::XMVectorSubtract(
                    DirectX::XMVectorSetW(DirectX::XMLoadFloat4(&viewCamera.positionWorldSpace), 0.0f),
                    DirectX::XMVectorSetW(cameraPosition, 0.0f))));
                const bool dynamicSkinned = localSkinnedShadowRadius > 0.0f &&
                    lightDistance - viewCamera.zFar < localSkinnedShadowRadius;
                DirectX::XMFLOAT4X4 viewProjection;
                DirectX::XMStoreFloat4x4(&viewProjection, viewCamera.viewProjection);
                auto& previous = history.localFaces[face];
                const bool sameLight = previous.valid && previous.lightIndex == local.lightIndex;
                const bool viewChanged = std::memcmp(&previous.viewProjection, &viewProjection, sizeof(viewProjection)) != 0;
                const bool changed = forceLocalInvalidation || !sameLight || previous.dynamicSkinned != dynamicSkinned ||
                    (dynamicSkinned && previous.deformationAtRest != frame->deformationAtRest) || viewChanged;
                // A face given to another light starts over but has not moved: only the same light's view moving counts.
                const uint32_t framesSinceMoved = (forceLocalInvalidation || (sameLight && viewChanged))
                    ? 0u
                    : (sameLight && previous.framesSinceMoved != UINT32_MAX ? previous.framesSinceMoved + 1u : UINT32_MAX);
                const bool moving = framesSinceMoved < VsmLocalMovingHoldFrames;
                previous = {true, local.lightIndex, dynamicSkinned, frame->deformationAtRest, viewProjection, framesSinceMoved};
                localFaceSeen[face] = true;
                const uint32_t firstSlice = VsmFirstLocalSlice + face * VsmLocalSlicesPerFace;
                // A face's texels widen with depth: texelWorldSize is mip 0's at unit view depth.
                const float projectionScale = DirectX::XMVectorGetY(viewCamera.unjitteredProjection.r[1]);
                const float texelPerDepth = projectionScale > 0.0f
                    ? 2.0f / (projectionScale * static_cast<float>(std::max(virtualShadowResolution, 1u)))
                    : 0.0f;
                for (uint32_t s = 0; s < VsmLocalSlicesPerFace; ++s) {
                    const uint32_t slice = firstSlice + s;
                    auto& info = clipmapInfos[slice];
                    info.worldOriginX = viewCamera.positionWorldSpace.x;
                    info.worldOriginY = viewCamera.positionWorldSpace.y;
                    info.worldOriginZ = viewCamera.positionWorldSpace.z;
                    info.texelWorldSize = texelPerDepth;
                    info.clipLevel = s; // 0: mip 0's slice; 1: the slice of mips 1-7
                    info.flags = VsmClipmapValidFlag | VsmClipmapLocalFlag |
                        (dynamicSkinned ? VsmClipmapDynamicSkinnedFlag : 0u) |
                        (dynamicSkinned && frame->deformationAtRest ? VsmClipmapDeformationAtRestFlag : 0u) |
                        (changed ? VsmClipmapInvalidateFlag : 0u) |
                        (local.viewIds.size() > 1u ? VsmClipmapCubeFlag : 0u);
                    // Receivers mark this face's pages, and the lookup picks its mip, with this bias.
                    info.directionalLodBias = localLodBias + (moving ? localMovingLodBias : 0.0f);
                    info.depthNear = viewCamera.zNear;
                    info.depthRange = std::max(viewCamera.zFar - viewCamera.zNear, 1.0e-6f);
                    sliceCameras[slice].view = viewCamera.view;
                    sliceCameras[slice].projection = viewCamera.unjitteredProjection;
                    sliceCameras[slice].viewProjection = viewCamera.viewProjection;
                    sliceCameras[slice].isOrtho = 0u;
                }
                setViewRow(view.cameraBufferIndex, firstSlice);
                activeLocalFaceCount = std::max(activeLocalFaceCount, face + 1u);
            }
        }
    }
    for (uint32_t face = 0; face < VsmMaxLocalFaceCount; ++face) {
        if (!localFaceSeen[face]) history.localFaces[face].valid = false;
    }
    m_state->Counters().activeLocalFaceCount.store(activeLocalFaceCount, std::memory_order_relaxed);
    const uint32_t activeSliceCount = VsmActiveSliceCount(activeLocalFaceCount);
    m_sliceCount = std::max(activeSliceCount, history.sliceCount);
    history.sliceCount = activeSliceCount;

    frameInfo.frameIndex = frame ? frame->frameIndex : 0u;
    frameInfo.directionalClipmapCount = activeClipmapCount;
    frameInfo.virtualResolution = virtualShadowResolution;
    frameInfo.pageTableResolution = virtualShadowPageTableResolution;
    frameInfo.physicalAtlasPagesWide = virtualShadowPhysicalAtlasPagesWide;
    frameInfo.physicalAtlasPagesHigh = virtualShadowPhysicalAtlasPagesHigh;
    frameInfo.maxPhysicalPages = virtualShadowPhysicalPageCount;
    frameInfo.maxAllocationRequests = virtualShadowConfig.maxAllocationRequests;
    frameInfo.directionalLodBias = virtualShadowConfig.directionalLodBias;
    frameInfo.renderWidth = frame ? frame->renderWidth : 0u;
    frameInfo.renderHeight = frame ? frame->renderHeight : 0u;
    const org::vsm::ReceiverSettings receiver = org::vsm::ReadReceiverSettings(m_services);
    frameInfo.smrtRayCount = receiver.smrtRayCount;
    frameInfo.smrtSamplesPerRay = receiver.smrtSamplesPerRay;
    frameInfo.smrtMaxRayAngleFromLightDegrees = receiver.smrtMaxRayAngleFromLightDegrees;
    frameInfo.smrtMaxLateralTexels = receiver.smrtMaxLateralTexels;
    frameInfo.smrtMaxTraceDistanceWorld = receiver.smrtMaxTraceDistanceWorld;
    frameInfo.smrtRayLengthScale = receiver.smrtRayLengthScale;
    frameInfo.receiverTraceEnabled = receiver.receiverTraceEnabled ? 1u : 0u;
    frameInfo.receiverTraceSampleCount = receiver.receiverTraceSampleCount;
    frameInfo.receiverTraceMaxDistanceWorld = receiver.receiverTraceMaxDistanceWorld;
    frameInfo.receiverTraceUncertaintyScale = receiver.receiverTraceUncertaintyScale;
    frameInfo.receiverTraceDepthSafetyScale = receiver.receiverTraceDepthSafetyScale;
    UploadBufferData(&frameInfo, sizeof(frameInfo), org::runtime::UploadTarget::FromShared(m_frameBuffer), 0);

    UploadBufferData(
        clipmapInfos.data(),
        static_cast<uint32_t>(clipmapInfos.size() * sizeof(VsmClipmapInfo)),
        org::runtime::UploadTarget::FromShared(m_clipmapInfoBuffer),
        0);

    UploadBufferData(
        viewSlices.data(),
        static_cast<uint32_t>(viewSlices.size() * sizeof(uint32_t)),
        org::runtime::UploadTarget::FromShared(m_viewSliceBuffer),
        0);

    UploadBufferData(
        sliceCameras.data(),
        static_cast<uint32_t>(sliceCameras.size() * sizeof(VsmSliceCamera)),
        org::runtime::UploadTarget::FromShared(m_sliceCameraBuffer),
        0);

    const uint32_t writersIncomplete = 0u;
    UploadBufferData(&writersIncomplete, sizeof(writersIncomplete), org::runtime::UploadTarget::FromShared(m_writersIncompleteBuffer), 0);
}

VirtualShadowMapSetupFrame VirtualShadowMapSetupPass::Prepare(
    const VirtualShadowMapSetupBindings&, const org::PassPrepareContext&) const
{
    const auto config = GetVirtualShadowResolutionConfig(m_services);
    VirtualShadowMapSetupFrame frame{};
    frame.pageTableResolution = config.pageTableResolution;
    frame.sliceCount = m_sliceCount;
    frame.packedConfig0 =
        ((config.pageTableResolution & VSM_SETUP_PAGE_TABLE_RESOLUTION_MASK) << VSM_SETUP_PAGE_TABLE_RESOLUTION_SHIFT) |
        ((frame.sliceCount & VSM_SETUP_CLIPMAP_COUNT_MASK) << VSM_SETUP_CLIPMAP_COUNT_SHIFT) |
        ((config.maxPhysicalPages & VSM_SETUP_PHYSICAL_PAGE_COUNT_MASK) << VSM_SETUP_PHYSICAL_PAGE_COUNT_SHIFT);
    frame.packedConfig1 = (VsmDirtyWordCount(config.maxPhysicalPages) &
        VSM_SETUP_DIRTY_WORD_COUNT_MASK) << VSM_SETUP_DIRTY_WORD_COUNT_SHIFT;
    frame.packedFlags =
        ((m_resetResources ? 1u : 0u) << VSM_SETUP_RESET_RESOURCES_BIT) |
        ((m_resetReasonForced ? 1u : 0u) << VSM_SETUP_RESET_REASON_FORCED_BIT) |
        ((m_resetReasonNoPreviousState ? 1u : 0u) << VSM_SETUP_RESET_REASON_NO_PREVIOUS_STATE_BIT) |
        ((m_resetReasonStructureMismatch ? 1u : 0u) << VSM_SETUP_RESET_REASON_STRUCTURE_MISMATCH_BIT) |
        ((m_resetReasonLightDirectionChanged ? 1u : 0u) << VSM_SETUP_RESET_REASON_LIGHT_DIRECTION_CHANGED_BIT) |
        ((m_services.GetBool(VsmDirectionalAutoLodBiasSettingName) ? 1u : 0u) << VSM_SETUP_AUTO_BIAS_ENABLED_BIT) |
        ((m_feedbackRecoveryRefresh ? 1u : 0u) << VSM_SETUP_FEEDBACK_RECOVERY_REFRESH_BIT);
    frame.autoBiasScale = static_cast<float>(m_services.GetFloat(VsmDirectionalAutoLodBiasScaleSettingName));
    return frame;
}

void VirtualShadowMapSetupPass::ShutdownPass() {}

void VirtualShadowMapSetupPass::Record(const VirtualShadowMapSetupBindings& bindings,
    const VirtualShadowMapSetupFrame& frame, org::PassRecordContext& recording) {
    org::modules::record::MiscConstants c{};
    c[VSM_SETUP_PAGE_TABLE_DESCRIPTOR_INDEX] = recording.Index(bindings.pageTable);
    c[VSM_SETUP_PAGE_METADATA_DESCRIPTOR_INDEX] = recording.Index(bindings.pageMetadata);
    c[VSM_SETUP_ALLOCATION_COUNT_DESCRIPTOR_INDEX] = recording.Index(bindings.allocationCount);
    c[VSM_SETUP_DIRTY_FLAGS_DESCRIPTOR_INDEX] = recording.Index(bindings.dirtyFlags);
    c[VSM_SETUP_PACKED_CONFIG0] = frame.packedConfig0;
    c[VSM_SETUP_PACKED_CONFIG1] = frame.packedConfig1;
    c[VSM_SETUP_STATS_DESCRIPTOR_INDEX] = recording.Index(bindings.stats);
    c[VSM_SETUP_CLIPMAP_INFO_DESCRIPTOR_INDEX] = recording.Index(bindings.clipmapInfo);
    c[VSM_SETUP_PACKED_FLAGS] = frame.packedFlags;
    c[VSM_SETUP_AUTO_BIAS_SCALE_AS_UINT] = std::bit_cast<uint32_t>(frame.autoBiasScale);
    c[VSM_SETUP_FALLBACK_CANDIDATE_COUNT_DESCRIPTOR_INDEX] = recording.Index(bindings.fallbackCandidateCount);
    const uint32_t groups = (frame.pageTableResolution + 7u) / 8u;
    org::modules::record::DispatchCompute(recording, bindings.pipeline, c, groups, groups, frame.sliceCount);
}

} // namespace org::vsm
