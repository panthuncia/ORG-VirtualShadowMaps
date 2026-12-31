#pragma once

// The virtual shadow map's fixed layout: its limits and sizes, the page table and physical page bit layouts, the helpers that
// derive sizes from them, and the GPU structs its buffers hold (each matches its HLSL twin; the static_asserts check the
// sizes). Constants and plain data only: no settings, globals or graph types. The names match the HLSL ones (Vsm*).

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "ORGVirtualShadowMaps/VsmMath.h"

#include "ORGVirtualShadowMaps/VsmTypes.h"

namespace org::vsm {

inline constexpr uint32_t VsmMaxSupportedClipmapCount = org::vsm::kMaxDirectionalClipmapCount;
inline constexpr uint32_t VsmDefaultClipmapCount = 22u;
// Page-table slices; mirrors vsmClipmap.hlsli. The sun's clip i is slice i. Each spot or point light face
// owns two more after them: mip 0 fills the first, mips 1-7 are packed into the second.
inline constexpr uint32_t VsmMaxLocalFaceCount = 48u;
inline constexpr uint32_t VsmLocalSlicesPerFace = 2u;
inline constexpr uint32_t VsmLocalMipCount = 8u;
inline constexpr uint32_t VsmFirstLocalSlice = VsmMaxSupportedClipmapCount;
inline constexpr uint32_t VsmMaxSliceCount =
    VsmMaxSupportedClipmapCount + VsmMaxLocalFaceCount * VsmLocalSlicesPerFace;
inline constexpr uint32_t VsmInvalidSlice = VsmMaxSliceCount;
// org::vsm::res::ViewSlices holds, per camera buffer index, the first slice that camera renders (VsmInvalidSlice for none). A
// shadow view with a camera buffer index at or past VsmMaxViewRowCount renders nothing.
inline constexpr uint32_t VsmMaxViewRowCount = 512u;
inline constexpr uint32_t VsmPhysicalPageSize = 128u;
inline constexpr uint32_t VsmFixedVirtualPageCountPerAxis = 128u;
inline constexpr uint32_t VsmFixedVirtualResolution =
    VsmFixedVirtualPageCountPerAxis * VsmPhysicalPageSize;
inline constexpr uint32_t VsmDefaultVirtualResolution = VsmFixedVirtualResolution;
inline constexpr uint32_t VsmMaxVirtualResolution = VsmFixedVirtualResolution;
inline constexpr uint32_t VsmDefaultPageTableResolution =
    VsmDefaultVirtualResolution / VsmPhysicalPageSize;
inline constexpr uint32_t VsmMaxPageTableResolution =
    VsmMaxVirtualResolution / VsmPhysicalPageSize;
inline constexpr uint32_t VsmMinBackingResolution = 4096u;
inline constexpr uint32_t VsmMediumBackingResolution = 8192u;
inline constexpr uint32_t VsmMaxBackingResolution = 16384u;
inline constexpr uint32_t VsmDefaultBackingResolution = VsmMaxBackingResolution;
inline constexpr uint32_t VsmDefaultPhysicalAtlasPagesWide =
    VsmDefaultBackingResolution / VsmPhysicalPageSize;
inline constexpr uint32_t VsmDefaultPhysicalAtlasPagesHigh =
    VsmDefaultBackingResolution / VsmPhysicalPageSize;
inline constexpr uint32_t VsmMaxPhysicalAtlasPagesWide =
    VsmMaxBackingResolution / VsmPhysicalPageSize;
inline constexpr uint32_t VsmMaxPhysicalAtlasPagesHigh =
    VsmMaxBackingResolution / VsmPhysicalPageSize;
inline constexpr uint32_t VsmDefaultPhysicalPageCount =
    VsmDefaultPhysicalAtlasPagesWide * VsmDefaultPhysicalAtlasPagesHigh;
inline constexpr uint32_t VsmMaxPhysicalPageCount =
    VsmMaxPhysicalAtlasPagesWide * VsmMaxPhysicalAtlasPagesHigh;
inline constexpr float VsmDefaultDirectionalLodBias = 1.2f;
inline constexpr float VsmDefaultDirectionalSourceAngleDegrees = 6.0f;
inline constexpr float VsmDefaultDirectionalLightStepDegrees = 0.25f;
inline constexpr uint32_t VsmDefaultLocalMaxFaces = 24u;
inline constexpr float VsmDefaultLocalLodBias = 0.0f;
inline constexpr float VsmDefaultLocalMovingLodBias = 1.0f;
inline constexpr uint32_t VsmLocalMovingHoldFrames = 30u;
inline constexpr uint32_t VsmDefaultSmrtRayCountDirectional = 2u;
inline constexpr uint32_t VsmDefaultSmrtSamplesPerRayDirectional = 3u;
inline constexpr float VsmDefaultSmrtMaxRayAngleFromLightDegrees = 5.0f;
inline constexpr float VsmDefaultSmrtRayLengthScaleDirectional = 1.0f;
inline constexpr float VsmDefaultSmrtMaxTraceDistanceWorld = 1500.0f;
// SMRT rays are cut where their sideways drift from the receiver, in texels of the receiver's clipmap, reaches this. It
// keeps the trace inside the pages the receiver's neighborhood allocated whatever the world's scale: a world-unit length
// that suits one scene leaves the allocated pages in another, and a ray that reads an unallocated page is rejected.
inline constexpr float VsmDefaultSmrtMaxLateralTexels = 32.0f;
inline constexpr bool VsmDefaultReceiverTraceEnabled = true;
inline constexpr uint32_t VsmDefaultReceiverTraceSampleCount = 8u;
inline constexpr float VsmDefaultReceiverTraceMaxDistanceWorld = 256.0f;
inline constexpr float VsmDefaultReceiverTraceUncertaintyScale = 1.5f;
inline constexpr float VsmDefaultReceiverTraceDepthSafetyScale = 4.0f;
inline constexpr uint32_t VsmMarkTileSize = 16u;
inline constexpr uint32_t VsmMarkDepthBinCount = 32u;
inline constexpr uint32_t VsmBlockPagesPerAxis = 4u;
inline constexpr uint32_t VsmReceiverSubpagesPerAxis = 4u;
inline constexpr uint32_t VsmMaxReceiverPageCount =
    VsmMaxPageTableResolution *
    VsmMaxPageTableResolution *
    VsmMaxSliceCount;
inline constexpr uint32_t VsmBlockPackedPhysicalPageIndexCount =
    (VsmBlockPagesPerAxis * VsmBlockPagesPerAxis) / 2u;
inline constexpr uint32_t VsmMaxBlocksPerAxis =
    (VsmMaxPageTableResolution + VsmBlockPagesPerAxis - 1u) / VsmBlockPagesPerAxis;
inline constexpr uint32_t VsmMaxBlocksPerClipmap =
    VsmMaxBlocksPerAxis * VsmMaxBlocksPerAxis;
inline constexpr uint32_t VsmMaxMarkedBlockCount =
    VsmMaxBlocksPerClipmap * VsmMaxSliceCount;
inline constexpr uint32_t VsmMaxMarkTileGridDimension = 512u;
inline constexpr uint32_t VsmMaxMarkTileCount =
    VsmMaxMarkTileGridDimension * VsmMaxMarkTileGridDimension;
inline constexpr uint32_t VsmMaxAllocationRequests = 1u << 16;
inline constexpr uint32_t VsmMaxInvalidationInputs = 1u << 16;
inline constexpr uint32_t VsmPredictiveCandidateCapacity = 1u << 16;
inline constexpr uint32_t VsmPredictiveRawPageCapacity = 1u << 20;
inline constexpr uint32_t VsmFallbackDependencyHashCapacity = 1u << 17;
inline constexpr uint32_t VsmClipmapValidFlag = 0x1u;
inline constexpr uint32_t VsmClipmapInvalidateFlag = 0x2u;
inline constexpr uint32_t VsmClipmapDynamicSkinnedFlag = 0x4u;
inline constexpr uint32_t VsmClipmapLocalFlag = 0x8u;
inline constexpr uint32_t VsmClipmapCubeFlag = 0x10u;
inline constexpr uint32_t VsmClipmapDeformationAtRestFlag = 0x20u;
inline constexpr uint32_t VsmPageAllocatedMask = 0x80000000u;
inline constexpr uint32_t VsmPageDirtyMask = 0x40000000u;
inline constexpr uint32_t VsmPageContentValidMask = 0x20000000u;
inline constexpr uint32_t VsmPageVisitedMask = 0x10000000u;
inline constexpr uint32_t VsmPageRerenderedThisFrameMask = 0x08000000u;
inline constexpr uint32_t VsmPageAdmittedThisFrameMask = 0x04000000u;
inline constexpr uint32_t VsmDynamicContentMask = 0x01000000u;
inline constexpr uint32_t VsmPhysicalPageIndexMask = 0x00FFFFFFu;
inline constexpr uint32_t VsmPhysicalPageResidentFlag = 0x1u;
inline constexpr uint32_t VsmPhysicalPageAllocationGenerationShift = 1u;
inline constexpr uint32_t VsmInvalidationFlagUsePreviousBounds = 0x1u;
inline constexpr uint32_t VsmInvalidationFlagUseCurrentBounds = 0x2u;

constexpr uint32_t VsmDirtyWordCount(uint32_t physicalPageCount)
{
    return (physicalPageCount + 31u) / 32u;
}

constexpr uint32_t VsmBlockCountPerAxis(uint32_t pageTableResolution)
{
    return (pageTableResolution + VsmBlockPagesPerAxis - 1u) / VsmBlockPagesPerAxis;
}

constexpr uint32_t VsmSanitizeBackingResolution(uint32_t backingResolution)
{
    if (backingResolution <= VsmMinBackingResolution) {
        return VsmMinBackingResolution;
    }

    if (backingResolution <= VsmMediumBackingResolution) {
        return VsmMediumBackingResolution;
    }

    return VsmMaxBackingResolution;
}

constexpr uint32_t VsmPhysicalAtlasPageAxisLimitFromBackingResolution(uint32_t backingResolution)
{
    return VsmSanitizeBackingResolution(backingResolution) / VsmPhysicalPageSize;
}

constexpr uint32_t VsmMaxPhysicalPageCountFromBackingResolution(uint32_t backingResolution)
{
    const uint32_t axisLimit = VsmPhysicalAtlasPageAxisLimitFromBackingResolution(backingResolution);
    return axisLimit * axisLimit;
}

constexpr uint32_t VsmPredictedPageListCapacity()
{
    return VsmMaxInvalidationInputs;
}

constexpr uint32_t VsmPredictedPageBitsetWordCount()
{
    return (VsmPredictedPageListCapacity() + 31u) / 32u;
}

constexpr uint32_t VsmSanitizeVirtualResolution(uint32_t virtualResolution)
{
    (void)virtualResolution;
    return VsmFixedVirtualResolution;
}

constexpr uint32_t VsmPageTableResolutionFromVirtualResolution(uint32_t virtualResolution)
{
    return VsmSanitizeVirtualResolution(virtualResolution) / VsmPhysicalPageSize;
}

constexpr uint32_t VsmPhysicalAtlasPagesWideFromPageCount(
    uint32_t maxPhysicalPages,
    uint32_t maxAtlasPagesWide = VsmMaxPhysicalAtlasPagesWide)
{
    if (maxPhysicalPages == 0u) {
        return 0u;
    }

    const uint32_t sanitizedAtlasPagesWide = maxAtlasPagesWide > VsmMaxPhysicalAtlasPagesWide
        ? VsmMaxPhysicalAtlasPagesWide
        : maxAtlasPagesWide;

    return maxPhysicalPages < sanitizedAtlasPagesWide
        ? maxPhysicalPages
        : sanitizedAtlasPagesWide;
}

constexpr uint32_t VsmPhysicalAtlasPagesHighFromPageCount(uint32_t maxPhysicalPages, uint32_t atlasPagesWide)
{
    return atlasPagesWide == 0u ? 0u : ((maxPhysicalPages + atlasPagesWide - 1u) / atlasPagesWide);
}

constexpr uint32_t VsmSanitizePhysicalPageCount(uint32_t maxPhysicalPages)
{
    return maxPhysicalPages > VsmMaxPhysicalPageCount
        ? VsmMaxPhysicalPageCount
        : maxPhysicalPages;
}

constexpr uint32_t VsmSanitizePhysicalPageCount(uint32_t maxPhysicalPages, uint32_t maxSupportedPhysicalPages)
{
    const uint32_t sanitizedMaxSupportedPhysicalPages =
        maxSupportedPhysicalPages > VsmMaxPhysicalPageCount
        ? VsmMaxPhysicalPageCount
        : maxSupportedPhysicalPages;
    return maxPhysicalPages > sanitizedMaxSupportedPhysicalPages
        ? sanitizedMaxSupportedPhysicalPages
        : maxPhysicalPages;
}

constexpr uint32_t VsmPhysicalAtlasPagesWideFromPhysicalPageCount(uint32_t maxPhysicalPages)
{
    return VsmPhysicalAtlasPagesWideFromPageCount(
        VsmSanitizePhysicalPageCount(maxPhysicalPages));
}

constexpr uint32_t VsmPhysicalAtlasPagesWideFromPhysicalPageCount(
    uint32_t maxPhysicalPages,
    uint32_t backingResolution)
{
    const uint32_t sanitizedMaxPhysicalPages = VsmSanitizePhysicalPageCount(
        maxPhysicalPages,
        VsmMaxPhysicalPageCountFromBackingResolution(backingResolution));
    return VsmPhysicalAtlasPagesWideFromPageCount(
        sanitizedMaxPhysicalPages,
        VsmPhysicalAtlasPageAxisLimitFromBackingResolution(backingResolution));
}

constexpr uint32_t VsmPhysicalAtlasPagesHighFromPhysicalPageCount(uint32_t maxPhysicalPages)
{
    const uint32_t physicalPageCount = VsmSanitizePhysicalPageCount(maxPhysicalPages);
    const uint32_t atlasPagesWide = VsmPhysicalAtlasPagesWideFromPageCount(physicalPageCount);
    return VsmPhysicalAtlasPagesHighFromPageCount(physicalPageCount, atlasPagesWide);
}

constexpr uint32_t VsmPhysicalAtlasPagesHighFromPhysicalPageCount(
    uint32_t maxPhysicalPages,
    uint32_t backingResolution)
{
    const uint32_t physicalPageCount = VsmSanitizePhysicalPageCount(
        maxPhysicalPages,
        VsmMaxPhysicalPageCountFromBackingResolution(backingResolution));
    const uint32_t atlasPagesWide = VsmPhysicalAtlasPagesWideFromPhysicalPageCount(
        physicalPageCount,
        backingResolution);
    return VsmPhysicalAtlasPagesHighFromPageCount(physicalPageCount, atlasPagesWide);
}

struct VsmResolutionConfig
{
    uint32_t virtualResolution = VsmDefaultVirtualResolution;
    uint32_t pageTableResolution = VsmDefaultPageTableResolution;
    uint32_t physicalAtlasPagesWide = VsmDefaultPhysicalAtlasPagesWide;
    uint32_t physicalAtlasPagesHigh = VsmDefaultPhysicalAtlasPagesHigh;
    uint32_t maxPhysicalPages = VsmDefaultPhysicalPageCount;
    uint32_t maxAllocationRequests = (std::min)(VsmDefaultPhysicalPageCount, VsmMaxAllocationRequests);
    float directionalLodBias = VsmDefaultDirectionalLodBias;
};

constexpr VsmResolutionConfig VsmBuildResolutionConfig(
    uint32_t virtualResolution,
    uint32_t maxPhysicalPages,
    float directionalLodBias = VsmDefaultDirectionalLodBias,
    uint32_t backingResolution = VsmDefaultBackingResolution)
{
    const uint32_t sanitizedVirtualResolution = VsmSanitizeVirtualResolution(virtualResolution);
    const uint32_t maxSupportedPhysicalPages = VsmMaxPhysicalPageCountFromBackingResolution(backingResolution);
    const uint32_t sanitizedMaxPhysicalPages = VsmSanitizePhysicalPageCount(
        maxPhysicalPages,
        maxSupportedPhysicalPages);
    const uint32_t physicalAtlasPagesWide = VsmPhysicalAtlasPagesWideFromPhysicalPageCount(
        sanitizedMaxPhysicalPages,
        backingResolution);

    return {
        .virtualResolution = sanitizedVirtualResolution,
        .pageTableResolution = VsmPageTableResolutionFromVirtualResolution(sanitizedVirtualResolution),
        .physicalAtlasPagesWide = physicalAtlasPagesWide,
        .physicalAtlasPagesHigh = VsmPhysicalAtlasPagesHighFromPageCount(sanitizedMaxPhysicalPages, physicalAtlasPagesWide),
        .maxPhysicalPages = sanitizedMaxPhysicalPages,
        .maxAllocationRequests = (std::min)(sanitizedMaxPhysicalPages, VsmMaxAllocationRequests),
        .directionalLodBias = directionalLodBias,
    };
}

constexpr VsmResolutionConfig VsmBuildResolutionConfig(uint32_t virtualResolution)
{
    return VsmBuildResolutionConfig(
        virtualResolution,
        VsmDefaultPhysicalPageCount,
        VsmDefaultDirectionalLodBias,
        VsmDefaultBackingResolution);
}

constexpr VsmResolutionConfig VsmBuildResolutionConfig()
{
    return VsmBuildResolutionConfig(
        VsmFixedVirtualResolution,
        VsmDefaultPhysicalPageCount,
        VsmDefaultDirectionalLodBias,
        VsmDefaultBackingResolution);
}

static_assert(
    (VsmDefaultVirtualResolution % VsmPhysicalPageSize) == 0u,
    "CLod virtual shadow resolution must be divisible by the page size");

static_assert(
    (VsmMaxVirtualResolution % VsmPhysicalPageSize) == 0u,
    "CLod max virtual shadow resolution must be divisible by the page size");

static_assert(
    VsmDefaultClipmapCount <= VsmMaxSupportedClipmapCount,
    "Default VSM clipmap count must not exceed the supported maximum");

static_assert(
    VsmMaxPhysicalPageCount <= VsmPhysicalPageIndexMask,
    "VSM physical page count must fit in the page table physical page index bits");
static_assert(
    VsmMaxPhysicalPageCount <= (1u << 14u),
    "Packed VSM transient records reserve 14 bits for physical page indices");
static_assert(
    VsmMaxPageTableResolution <= (1u << 7u),
    "Packed VSM page-job records reserve 7 bits per page coordinate");
static_assert(
    VsmMaxSupportedClipmapCount <= (1u << 5u),
    "The visible-cluster VSM payload reserves 5 bits for a clip index");
static_assert(
    VsmMaxSliceCount < (1u << 8u),
    "Packed VSM predicted pages reserve 8 bits for slice indices");

// org::vsm::res::ClipmapInfo, one row per page table slice (VsmMaxSliceCount). The page table and virtual resolutions are fixed
// (VsmFixedVirtualPageCountPerAxis pages of VsmPhysicalPageSize texels); the atlas width is the physical page texture's.
struct VsmClipmapInfo
{
    float worldOriginX = 0.0f;
    float worldOriginY = 0.0f;
    float worldOriginZ = 0.0f;
    float texelWorldSize = 0.0f;
    uint32_t pageOffsetX = 0u;
    uint32_t pageOffsetY = 0u;
    uint32_t pageTableLayer = 0u;
    uint32_t clipLevel = 0u;
    uint32_t flags = 0u;
    int32_t clearOffsetX = 0;
    int32_t clearOffsetY = 0;
    float directionalLodBias = VsmDefaultDirectionalLodBias;
    int32_t unwrappedPageOffsetX = 0;
    int32_t unwrappedPageOffsetY = 0;
    float depthNear = 0.0f;
    float depthRange = 1.0f;
};

static_assert(sizeof(VsmClipmapInfo) == 64u, "VsmClipmapInfo size must match HLSL");

struct VsmMainCameraInfo
{
    DirectX::XMFLOAT4 positionWorldSpace{};
    DirectX::XMMATRIX viewInverse{};
    DirectX::XMMATRIX projectionInverse{};
    // The camera that rendered the linear depth page marking reads. Marking runs
    // before this frame writes that depth, so these are the previous frame's.
    DirectX::XMMATRIX markDepthViewInverse{};
    DirectX::XMMATRIX markDepthProjectionInverse{};
    // For receivers: the view, the jittered view-projection, and the previous frame's view and jittered projection.
    DirectX::XMMATRIX view{};
    DirectX::XMMATRIX viewProjection{};
    DirectX::XMMATRIX prevView{};
    DirectX::XMMATRIX prevJitteredProjection{};
};

static_assert(sizeof(VsmMainCameraInfo) == 528u, "VsmMainCameraInfo size must match HLSL");

// org::vsm::res::Frame, a constant buffer: the frame as the VSM sees it. The setup pass uploads it each frame from the host's
// org::vsm::Frame and the resolution settings; the VSM's passes and its receivers read the frame only through it, never through
// the host's frame constants.
struct VsmFrameInfo
{
    // The host's frame index (org::vsm::Frame::frameIndex), increasing by one per frame.
    uint32_t frameIndex = 0u;
    // The sun's active clipmaps (at most VsmMaxSupportedClipmapCount); 0 without a shadowed sun.
    uint32_t directionalClipmapCount = 0u;
    uint32_t virtualResolution = 0u;
    uint32_t pageTableResolution = 0u;
    uint32_t physicalAtlasPagesWide = 0u;
    uint32_t physicalAtlasPagesHigh = 0u;
    uint32_t maxPhysicalPages = 0u;
    uint32_t maxAllocationRequests = 0u;
    // The configured directional LOD bias. The setup shader may raise it under page pressure; the bias it applied is
    // VsmStats::effectiveDirectionalLodBias (and each directional clipmap row's directionalLodBias).
    float directionalLodBias = VsmDefaultDirectionalLodBias;
    // The primary view's render size (org::vsm::Frame) and its camera's near plane.
    uint32_t renderWidth = 0u;
    uint32_t renderHeight = 0u;
    float primaryZNear = 0.0f;
    // The receiver's settings (org::vsm::ReceiverSettings, ORGVirtualShadowMaps/VsmSettings.h), as the setup read them for the frame.
    uint32_t smrtRayCount = 0u;
    uint32_t smrtSamplesPerRay = 0u;
    float smrtMaxRayAngleFromLightDegrees = 0.0f;
    float smrtMaxLateralTexels = 0.0f;
    float smrtMaxTraceDistanceWorld = 0.0f;
    float smrtRayLengthScale = 0.0f;
    uint32_t receiverTraceEnabled = 0u;
    uint32_t receiverTraceSampleCount = 0u;
    float receiverTraceMaxDistanceWorld = 0.0f;
    float receiverTraceUncertaintyScale = 0.0f;
    float receiverTraceDepthSafetyScale = 0.0f;
    uint32_t pad0 = 0u;
    // The direction the sun's pages are rendered from (its clipmap cameras'), which the receiver traces along; zero without one.
    DirectX::XMFLOAT3 directionalLightDirection{};
    uint32_t pad1 = 0u;
    // The primary view's camera.
    VsmMainCameraInfo primary{};
};

static_assert(sizeof(VsmFrameInfo) == 640u, "VsmFrameInfo size must match HLSL");

// org::vsm::res::SliceCameras, one per page table slice (VsmMaxSliceCount): the camera that renders the slice, which the setup pass
// uploads from the host's views. Both slices of a local face hold that face's camera; an unused slice is all zero. The
// projection is unjittered.
struct VsmSliceCamera
{
    DirectX::XMMATRIX view{};
    DirectX::XMMATRIX projection{};
    DirectX::XMMATRIX viewProjection{};
    uint32_t isOrtho = 0u;
    uint32_t pad[3] = {};
};

static_assert(sizeof(VsmSliceCamera) == 208u, "VsmSliceCamera size must match HLSL");

struct VsmMarkTileWorkItem
{
    uint32_t tileCoordX = 0u;
    uint32_t tileCoordY = 0u;
    uint32_t minDepthBits = 0x7F7FFFFFu;
    uint32_t maxDepthBits = 0u;
    uint32_t depthBins = 0u; // the VsmMarkDepthBinCount bins of [min, max], even in log2(depth), that hold a pixel
};

static_assert(sizeof(VsmMarkTileWorkItem) == 20u, "VsmMarkTileWorkItem size must match HLSL");

// org::vsm::res::ReceiverRequests, in uint32_t words: a header, then the tiles (vsmClipmap.hlsli, kVsmReceiverRequest*).
inline constexpr uint32_t VsmReceiverRequestHeaderWords = 4u;
inline constexpr uint32_t VsmReceiverRequestTileWords = 3u;
inline constexpr uint32_t VsmReceiverRequestWordCount =
    VsmReceiverRequestHeaderWords + VsmReceiverRequestTileWords * VsmMaxMarkTileCount;
static_assert(VsmMaxMarkTileCount == 512u * 512u, "kVsmReceiverRequestMaxTileCount must match");

struct VsmBlockMeta
{
    uint32_t packedVirtualBlockOrigin = 0u;
    uint32_t packedWrappedBlockOrigin = 0u;
    uint32_t activePageMask = 0u;
    uint32_t packedActiveRectAndFlags = 0u;
    uint32_t packedPhysicalPageIndices[VsmBlockPackedPhysicalPageIndexCount] = {};
};

static_assert(sizeof(VsmBlockMeta) == 48u, "VsmBlockMeta size must match HLSL");

struct VsmPageAllocationRequest
{
    uint32_t virtualAddress = 0u;
    uint32_t clipmapIndex = 0u;
    uint32_t priority = 0u;
    uint32_t flags = 0u;
};

static_assert(sizeof(VsmPageAllocationRequest) == 16u, "VsmPageAllocationRequest size must match HLSL");

struct VsmPageToken
{
    uint32_t physicalPageIndex = 0xFFFFFFFFu;
    uint32_t allocationGeneration = 0u;
    uint32_t contentGeneration = 0u;
    uint32_t ownerClipmapIndex = 0xFFFFFFFFu;
    uint32_t ownerVirtualAddress = 0xFFFFFFFFu;
};

// Writer keys: dependencyKey and casterKey are chosen by the writer; the VSM only hashes, compares and returns them.
// dependencyKey names what a page's content depends on (a page is reported back per key when it may be upgraded);
// casterKey names the caster, and only its low 28 bits are kept.
struct VsmUpgradeInvalidationInput
{
    VsmPageToken page{};
    uint32_t dependencyKey = 0xFFFFFFFFu;
    uint32_t residencyGeneration = 0u;
    uint32_t pad0 = 0u;
};

static_assert(sizeof(VsmUpgradeInvalidationInput) == 32u, "VsmUpgradeInvalidationInput size must match HLSL");

struct VsmPredictiveInvalidationCandidate
{
    DirectX::XMFLOAT4 worldCenterAndRadius{};
    uint32_t shadowClipmapIndex = 0xFFFFFFFFu;
    uint32_t dependencyKey = 0xFFFFFFFFu;
    uint32_t casterKey = 0xFFFFFFFFu;
    uint32_t observedFrameIndex = 0u;
};

static_assert(sizeof(VsmPredictiveInvalidationCandidate) == 32u, "VsmPredictiveInvalidationCandidate size must match HLSL");

struct VsmPredictedRawPage
{
    uint32_t dependencyKey = 0xFFFFFFFFu;
    uint32_t physicalClipmapVirtualLow = 0u;
    uint32_t virtualHighAndInstance = 0u;
    uint32_t allocationGeneration = 0u;
    uint32_t contentGeneration = 0u;
};

static_assert(sizeof(VsmPredictedRawPage) == 20u, "VsmPredictedRawPage size must match HLSL");

struct VsmPredictedPage
{
    uint32_t dependencyKey = 0xFFFFFFFFu;
    uint32_t physicalClipmapVirtualLow = 0u;
    uint32_t virtualHighAndInstance = 0u;
    uint32_t allocationGeneration = 0u;
    uint32_t contentGeneration = 0u;

    [[nodiscard]] uint32_t PhysicalPageIndex() const noexcept {
        return physicalClipmapVirtualLow & 0x3FFFu;
    }
    // The slice: 5 bits here, the high 3 in virtualHighAndInstance bits 1-3.
    [[nodiscard]] uint32_t ClipmapIndex() const noexcept {
        return ((physicalClipmapVirtualLow >> 14u) & 0x1Fu) | (((virtualHighAndInstance >> 1u) & 0x7u) << 5u);
    }
    [[nodiscard]] uint32_t VirtualAddress() const noexcept {
        return ((physicalClipmapVirtualLow >> 19u) & 0x1FFFu) |
            ((virtualHighAndInstance & 1u) << 13u);
    }
};

static_assert(sizeof(VsmPredictedPage) == 20u, "VsmPredictedPage size must match HLSL");

struct VsmPhysicalPageMeta
{
    uint32_t ownerVirtualAddress = 0u;
    uint32_t lastTouchedFrame = 0u;
    uint32_t flags = 0u;
    uint32_t ownerClipmapIndex = 0u;
};

static_assert(sizeof(VsmPhysicalPageMeta) == 16u, "VsmPhysicalPageMeta size must match HLSL");

// org::vsm::res::PhysicalPageInfo, one per physical page: its owner and state, and for a directional page the slice camera's view
// translation (xyz) and the absolute page tag (w, as float bits) its texels were rendered with.
struct VsmPhysicalPageInfo
{
    VsmPhysicalPageMeta meta{};
    DirectX::XMFLOAT4 view{};
};

static_assert(sizeof(VsmPhysicalPageInfo) == 32u, "VsmPhysicalPageInfo size must match HLSL");

constexpr bool VsmPageTokenMatches(
    const VsmPageToken& token,
    const VsmPhysicalPageMeta& metadata,
    uint32_t pageEntry)
{
    return
        (metadata.flags & VsmPhysicalPageResidentFlag) != 0u &&
        metadata.ownerVirtualAddress == token.ownerVirtualAddress &&
        metadata.ownerClipmapIndex == token.ownerClipmapIndex &&
        (metadata.flags >> VsmPhysicalPageAllocationGenerationShift) ==
            token.allocationGeneration &&
        metadata.lastTouchedFrame == token.contentGeneration &&
        (pageEntry & (VsmPageAllocatedMask |
            VsmPageContentValidMask)) ==
            (VsmPageAllocatedMask |
                VsmPageContentValidMask) &&
        (pageEntry & VsmPhysicalPageIndexMask) ==
            token.physicalPageIndex;
}

struct VsmPageListHeader
{
    uint32_t freePageCount = 0u;
    uint32_t reusablePageCount = 0u;
    uint32_t pad0 = 0u;
    uint32_t pad1 = 0u;
};

static_assert(sizeof(VsmPageListHeader) == 16u, "VsmPageListHeader size must match HLSL");

struct VsmStats
{
    uint32_t activeClipmapCount = 0u;
    uint32_t validClipmapCount = 0u;
    uint32_t allocationRequestCount = 0u;
    uint32_t allocationDispatchGroupCount = 0u;
    uint32_t freePhysicalPageCount = 0u;
    uint32_t reusablePhysicalPageCount = 0u;
    // Of the pages the frame's receivers need, resident or requested, those the automatic LOD bias cannot reduce: the local
    // faces', which it does not apply to, and those of the sun's coarsest active clip.
    uint32_t localPageCount = 0u;
    uint32_t coarsestClipPageCount = 0u;
    uint32_t setupResetApplied = 0u;
    uint32_t markRequestOverflowCount = 0u;
    uint32_t setupResetForced = 0u;
    uint32_t setupResetNoPreviousState = 0u;
    uint32_t setupResetStructureMismatch = 0u;
    uint32_t setupResetLightDirectionChanged = 0u;
    float currentAllocationPercentage = 0.0f;
    float targetPressureLodBias = 0.0f;
    float smoothedPressureLodBias = 0.0f;
    uint32_t framesSinceOverBudget = 0u;
    uint32_t configuredPageRenderBudget = 0u;
    uint32_t configuredUpgradePageRenderBudget = 0u;
    uint32_t normalEligiblePageCount = 0u;
    uint32_t normalAdmittedPageCount = 0u;
    uint32_t normalDeferredPageCount = 0u;
    uint32_t upgradeEligiblePageCount = 0u;
    uint32_t upgradeAdmittedPageCount = 0u;
    uint32_t upgradeDeferredPageCount = 0u;
    uint32_t invalidUpgradeDependencyCount = 0u;
    uint32_t admittedPageCount = 0u;
    uint32_t normalRenderedPageCount = 0u;
    uint32_t upgradeRenderedPageCount = 0u;
    uint32_t upgradeCandidateInputCount = 0u;
    uint32_t upgradeRawPageCount = 0u;
    uint32_t upgradeRawPageOverflowCount = 0u;
    uint32_t readyUpgradePageCount = 0u;
    uint32_t readyUpgradePageOverflowCount = 0u;
    uint32_t upgradeCandidateAppendOverflowCount = 0u;
    uint32_t cumulativeUpgradePageAdmittedCount = 0u;
    uint32_t cumulativeUpgradePageRenderedCount = 0u;
    uint32_t cumulativeUpgradeCandidateAppendOverflowCount = 0u;
    uint32_t cumulativeUpgradeQueueOverflowCount = 0u;
    uint32_t upgradeInvalidationInputCount = 0u;
    uint32_t upgradeInvalidationRejectedInputCount = 0u;
    uint32_t upgradeInvalidationAllocatedPageTouchCount = 0u;
    uint32_t cumulativeUpgradeInvalidationInputCount = 0u;
    uint32_t cumulativeUpgradeInvalidationAllocatedPageTouchCount = 0u;
    uint32_t pageTableOwnerMismatchCount = 0u;
    uint32_t contentValidOwnerMismatchCount = 0u;
    uint32_t newlyAllocatedPageCount = 0u;
    uint32_t physicalPageClearCount = 0u;
    uint32_t dynamicPageClearCount = 0u;
    uint32_t composedPageCount = 0u;
    uint32_t markResidentTagMismatchCount = 0u;
    uint32_t renderedWithoutMatchingClearCount = 0u;
    uint32_t syntheticEmptyValidPageCount = 0u;
    uint32_t blockExpandedRequestedRecordCount = 0u;
    uint32_t blockExpandedCommittedRecordCount = 0u;
    uint32_t blockExpandedDroppedRecordCount = 0u;
    uint32_t rasterWorkDroppedCount = 0u;
    uint32_t emptyAdmittedCompletedCount = 0u;
    uint32_t upgradeCooldownDeferredPageCount = 0u;
    uint32_t setupWrappedClearedPageTableEntries[VsmMaxSupportedClipmapCount] = {};
    uint32_t setupStaleDirtyClearedPageTableEntries[VsmMaxSupportedClipmapCount] = {};
    uint32_t markResidentCleanHits[VsmMaxSupportedClipmapCount] = {};
    uint32_t markResidentDirtyHits[VsmMaxSupportedClipmapCount] = {};
    uint32_t preAllocateNonZeroPageTableEntries[VsmMaxSupportedClipmapCount] = {};
    uint32_t preAllocateDirtyPageTableEntries[VsmMaxSupportedClipmapCount] = {};
    uint32_t selectedPixels[VsmMaxSupportedClipmapCount] = {};
    uint32_t projectionRejectedPixels[VsmMaxSupportedClipmapCount] = {};
    uint32_t requestedPages[VsmMaxSupportedClipmapCount] = {};
    uint32_t nonZeroPageTableEntries[VsmMaxSupportedClipmapCount] = {};
    uint32_t allocatedPageTableEntries[VsmMaxSupportedClipmapCount] = {};
    uint32_t dirtyPageTableEntries[VsmMaxSupportedClipmapCount] = {};
    uint32_t clearedUnwrittenDirtyPages[VsmMaxSupportedClipmapCount] = {};
    uint32_t visitedPageTableEntries[VsmMaxSupportedClipmapCount] = {};
    uint32_t visitedDirtyPageTableEntries[VsmMaxSupportedClipmapCount] = {};
    uint32_t predictiveInvalidatedPageTableEntries[VsmMaxSupportedClipmapCount] = {};
    uint32_t invalidatedCurrentBoundsPageTableEntries[VsmMaxSupportedClipmapCount] = {};
    uint32_t invalidatedPreviousBoundsPageTableEntries[VsmMaxSupportedClipmapCount] = {};
    // Receiver-side outcome of the primary deferred pass's directional lookup,
    // counted per pixel (only while frame telemetry is enabled).
    uint32_t receiverLookupPixels = 0u;
    uint32_t receiverPreferredSampledPixels = 0u;
    uint32_t receiverFallbackOnePixels = 0u;
    uint32_t receiverFallbackTwoPixels = 0u;
    uint32_t receiverNoSamplePixels = 0u;
    uint32_t receiverPreferredUnallocatedPixels = 0u;
    uint32_t receiverPreferredNotVisitedPixels = 0u;
    uint32_t receiverPreferredNoContentPixels = 0u;
    uint32_t receiverPreferredTagMismatchPixels = 0u;
    uint32_t receiverPreferredDepthMissingPixels = 0u;
    uint32_t receiverTexelClearedPixels = 0u;
    uint32_t receiverShadowedPixels = 0u;
    // Reprojected against the previous frame (CLodReceiverHistory).
    uint32_t receiverHistoryValidPixels = 0u;
    uint32_t receiverFlipPixels = 0u;
    uint32_t receiverHardFlipPixels = 0u;
    uint32_t receiverFlipClipChangedPixels = 0u;
    uint32_t receiverFlipSamePagePixels = 0u;
    uint32_t receiverFlipPageChangedPixels = 0u;
    uint32_t receiverHardFlipSamePagePixels = 0u;
    uint32_t receiverSoftOnlyFlipPixels = 0u;
    uint32_t receiverFlipToLitPixels = 0u;
    uint32_t receiverFlipPageChangedByClip[VsmMaxSupportedClipmapCount] = {};
    // Screen-centre probe: current/previous packed outcome and physical page.
    uint32_t receiverProbe[4] = {};
    // The directional LOD bias the setup shader applied this frame: VsmFrameInfo::directionalLodBias, raised by the
    // automatic pressure bias when that is on.
    float effectiveDirectionalLodBias = 0.0f;
};

static_assert(
    sizeof(VsmStats) == (86u * sizeof(uint32_t)) + (19u * VsmMaxSupportedClipmapCount * sizeof(uint32_t)),
    "VsmStats size must match HLSL");

inline float VsmAutomaticDirectionalLodBiasFromBudget(uint32_t maxPhysicalPages, float autoLodBiasScale)
{
    const uint32_t sanitizedMaxPhysicalPages = VsmSanitizePhysicalPageCount(maxPhysicalPages);
    if (sanitizedMaxPhysicalPages == 0u) {
        return 0.0f;
    }

    const float pressureRatio =
        static_cast<float>(VsmDefaultPhysicalPageCount) /
        static_cast<float>(sanitizedMaxPhysicalPages);
    const float positiveScale = (std::max)(autoLodBiasScale, 0.0f);
    return pressureRatio > 1.0f ? (std::log2(pressureRatio) * positiveScale) : 0.0f;
}


// Indirect dispatch arguments the VSM builds for its own count-driven passes (VsmDispatchIndirectCommand in HLSL).
struct DispatchIndirectCommand {
    uint32_t dispatchX = 0u;
    uint32_t dispatchY = 1u;
    uint32_t dispatchZ = 1u;
};
static_assert(sizeof(DispatchIndirectCommand) == 12u, "vsm::DispatchIndirectCommand size must match HLSL");

// The settings the page table and atlas sizes and the sun's level-of-detail bias come from, as read (VsmSettingNames.h).
struct ResolutionSettings {
    uint32_t maxBackingResolution = VsmDefaultBackingResolution;
    uint32_t maxPhysicalPages = VsmDefaultPhysicalPageCount;
    float lodBias = VsmDefaultDirectionalLodBias;
    bool autoLodBias = false;
    float autoLodBiasScale = 1.0f;
};

inline uint32_t ConfiguredBackingResolution(const ResolutionSettings& settings)
{
    return VsmSanitizeBackingResolution(settings.maxBackingResolution);
}

inline uint32_t ConfiguredMaxPhysicalPageCapacity(const ResolutionSettings& settings)
{
    return VsmSanitizePhysicalPageCount(
        settings.maxPhysicalPages,
        VsmMaxPhysicalPageCountFromBackingResolution(ConfiguredBackingResolution(settings)));
}

// The resolution configuration the settings give: the fixed virtual resolution, the physical page budget within what the
// backing resolution holds, and the sun's bias (the manual one, plus the budget-driven one when automatic bias is on). The bias
// scales the clips, and receivers choose theirs by distance whatever it is: below 0 the clips would end short of their receivers.
inline VsmResolutionConfig ResolveResolutionConfig(const ResolutionSettings& settings)
{
    float directionalLodBias = settings.lodBias;
    if (settings.autoLodBias) {
        directionalLodBias += VsmAutomaticDirectionalLodBiasFromBudget(settings.maxPhysicalPages, settings.autoLodBiasScale);
    }
    return VsmBuildResolutionConfig(
        VsmFixedVirtualResolution,
        settings.maxPhysicalPages,
        (std::max)(directionalLodBias, 0.0f),
        ConfiguredBackingResolution(settings));
}

// How far from the camera a clip of the sun is read, per unit of its half extent, with the clips scaled by this bias: the distance at
// which VsmSelectClipmapIndex (vsmClipmap.hlsli) goes on to the next clip. Page pressure raises the bias on the GPU and brings it
// nearer still.
inline float VsmClipReadReach(float directionalLodBias)
{
    constexpr float kPages = static_cast<float>(VsmFixedVirtualPageCountPerAxis);
    return (kPages - 2.0f) / kPages * std::exp2(-directionalLodBias);
}


// The slices the page table uses with this many local light faces holding slices: the directional clipmaps' and the faces'.
// Slice passes dispatch over this rather than every slice the page table has room for.
inline constexpr uint32_t VsmActiveSliceCount(uint32_t activeLocalFaceCount) noexcept {
    return VsmFirstLocalSlice +
        (activeLocalFaceCount < VsmMaxLocalFaceCount ? activeLocalFaceCount : VsmMaxLocalFaceCount) *
            VsmLocalSlicesPerFace;
}

} // namespace org::vsm
