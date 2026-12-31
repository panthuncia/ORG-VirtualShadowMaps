// The virtual shadow map library's shaders: the page table, physical page and clipmap layout.
#ifndef VSM_CLIPMAP_HLSLI
#define VSM_CLIPMAP_HLSLI

static const uint kVsmClipmapValidFlag = 0x1u;
static const uint kVsmClipmapInvalidateFlag = 0x2u;
static const uint kVsmClipmapDynamicSkinnedFlag = 0x4u;
// The slice belongs to a spot or point light face (a perspective map), not the sun's clipmap.
static const uint kVsmClipmapLocalFlag = 0x8u;
// The local face is one of a cube's six (a point light, or a spot too wide for one face): +X, -X, +Y, -Y, +Z, -Z.
static const uint kVsmClipmapCubeFlag = 0x10u;
// Frame::deformationAtRest: a writer may draw the casters it speaks of into static pages, though the slice takes a dynamic layer.
static const uint kVsmClipmapDeformationAtRestFlag = 0x20u;
static const uint kVsmAllocatedMask = 0x80000000u;
static const uint kVsmDirtyMask = 0x40000000u;
static const uint kVsmContentValidMask = 0x20000000u;
static const uint kVsmVisitedMask = 0x10000000u;
static const uint kVsmRerenderedThisFrameMask = 0x08000000u;
static const uint kVsmAdmittedThisFrameMask = 0x04000000u;
static const uint kVsmUpgradePendingMask = 0x02000000u;
static const uint kVsmDynamicContentMask = 0x01000000u;
static const uint kVsmPhysicalPageIndexMask = 0x00FFFFFFu;
static const uint kVsmPhysicalPageResidentFlag = 0x1u;
static const uint kVsmPhysicalPageAllocationGenerationShift = 1u;
static const uint kVsmPhysicalPageAllocationGenerationMask = 0xFFFFFFFEu;
static const uint kVsmClearEpochPendingMask = 0x80000000u;

uint VsmPhysicalPageAllocationGeneration(uint metadataFlags)
{
    return metadataFlags >> kVsmPhysicalPageAllocationGenerationShift;
}

uint VsmPhysicalPageMetadataFlags(uint allocationGeneration, bool resident)
{
    return (allocationGeneration << kVsmPhysicalPageAllocationGenerationShift) |
        (resident ? kVsmPhysicalPageResidentFlag : 0u);
}
static const uint kVsmDefaultClipmapCount = 22u;
static const uint kVsmClipmapCount = 22u;
// Page-table slices. Each is a 16K canvas of 128x128 pages. The sun's clip i is slice i. Each spot or point light face
// owns two more after them: mip 0 fills the first, mips 1-7 are packed into the second
// (VsmLocalMipPageOrigin). Page bookkeeping (blocks, receiver masks, page metadata owners) works per
// slice: "clipmapIndex" there is a slice index.
static const uint kVsmMaxLocalFaceCount = 48u;
static const uint kVsmLocalSlicesPerFace = 2u;
static const uint kVsmLocalMipCount = 8u;
static const uint kVsmFirstLocalSlice = kVsmClipmapCount;
static const uint kVsmMaxSliceCount =
    kVsmClipmapCount + kVsmMaxLocalFaceCount * kVsmLocalSlicesPerFace;
// The view lookups' answer for a view that renders no slice.
static const uint kVsmInvalidSlice = kVsmMaxSliceCount;
// Vsm::ViewSlices holds, per camera buffer index, the first slice that camera renders (kVsmInvalidSlice for none)
// (VsmFindClipmapIndexForView). A shadow view with a camera buffer index at or past kVsmMaxViewRowCount renders nothing.
static const uint kVsmMaxViewRowCount = 512u;
#define VsmViewSlicesBuffer() ResourceDescriptorHeap[ResourceDescriptorIndex(Vsm::ViewSlices)]
// Vsm::ClipmapInfo: one VsmClipmapInfo row per slice. Vsm::SliceCameras: one VsmSliceCamera per slice.
#define VsmSlicesBuffer() ResourceDescriptorHeap[ResourceDescriptorIndex(Vsm::ClipmapInfo)]
#define VsmSliceCamerasBuffer() ResourceDescriptorHeap[ResourceDescriptorIndex(Vsm::SliceCameras)]
static const uint VsmDefaultClipmapCount = kVsmDefaultClipmapCount;
static const uint VsmMaxSupportedClipmapCount = kVsmClipmapCount;
static const uint kVsmPhysicalPageSize = 128u;
static const uint kVsmFixedVirtualPageCountPerAxis = 128u;
static const uint kVsmFixedVirtualResolution =
    kVsmFixedVirtualPageCountPerAxis * kVsmPhysicalPageSize;
static const uint kVsmDefaultVirtualResolution = kVsmFixedVirtualResolution;
static const uint kVsmMaxVirtualResolution = kVsmFixedVirtualResolution;
static const uint kVsmDefaultPageTableResolution =
    kVsmDefaultVirtualResolution / kVsmPhysicalPageSize;
static const uint kVsmMaxPageTableResolution =
    kVsmMaxVirtualResolution / kVsmPhysicalPageSize;
static const uint kVsmDefaultPhysicalAtlasPagesWide = kVsmMaxPageTableResolution;
static const uint kVsmDefaultPhysicalAtlasPagesHigh = kVsmMaxPageTableResolution;
static const uint kVsmMaxPhysicalAtlasPagesWide = kVsmMaxPageTableResolution;
static const uint kVsmMaxPhysicalAtlasPagesHigh = kVsmMaxPageTableResolution;
static const uint kVsmDefaultPhysicalPageCount =
    kVsmDefaultPhysicalAtlasPagesWide * kVsmDefaultPhysicalAtlasPagesHigh;
static const uint kVsmMaxPhysicalPageCount =
    kVsmMaxPhysicalAtlasPagesWide * kVsmMaxPhysicalAtlasPagesHigh;
static const float kVsmDefaultDirectionalLodBias = 0.0f;
static const uint kVsmMovedInstanceBitCapacity = 1u << 22;
static const uint kVsmMovedInstanceBitWordCount =
    (kVsmMovedInstanceBitCapacity + 31u) / 32u;
static const uint kVsmMarkTileSize = 16u;
// A mark tile's depth range is divided into this many bins, evenly in log2(depth).
static const uint kVsmMarkDepthBinCount = 32u;
static const uint kVsmBlockPagesPerAxis = 4u;
static const uint kVsmReceiverSubpagesPerAxis = 4u;
static const uint kVsmMaxReceiverPageCount =
    kVsmMaxPageTableResolution *
    kVsmMaxPageTableResolution *
    kVsmMaxSliceCount;
static const uint kVsmBlockPackedPhysicalPageIndexCount =
    (kVsmBlockPagesPerAxis * kVsmBlockPagesPerAxis) / 2u;
static const uint kVsmMaxBlocksPerAxis =
    (kVsmMaxPageTableResolution + kVsmBlockPagesPerAxis - 1u) / kVsmBlockPagesPerAxis;
static const uint kVsmMaxBlocksPerClipmap =
    kVsmMaxBlocksPerAxis * kVsmMaxBlocksPerAxis;
static const uint kVsmMaxMarkedBlockCount =
    kVsmMaxBlocksPerClipmap * kVsmMaxSliceCount;

// Vsm::ClipmapInfo, one row per page table slice (kVsmMaxSliceCount). The page table and virtual resolutions are fixed
// (kVsmMaxPageTableResolution, kVsmFixedVirtualResolution); the atlas width is the physical page texture's.
struct VsmClipmapInfo
{
    float worldOriginX;
    float worldOriginY;
    float worldOriginZ;
    float texelWorldSize;
    uint pageOffsetX;
    uint pageOffsetY;
    uint pageTableLayer;
    uint clipLevel;
    uint flags;
    int clearOffsetX;
    int clearOffsetY;
    float directionalLodBias;
    int unwrappedPageOffsetX;
    int unwrappedPageOffsetY;
    float depthNear;
    float depthRange;
};

struct VsmMainCameraInfo
{
    float4 positionWorldSpace;
    row_major matrix viewInverse;
    row_major matrix projectionInverse;
    // The camera that rendered the linear depth page marking reads. Marking runs
    // before this frame writes that depth, so these are the previous frame's.
    row_major matrix markDepthViewInverse;
    row_major matrix markDepthProjectionInverse;
    // For receivers: the view, the jittered view-projection, and the previous frame's view and jittered projection.
    row_major matrix view;
    row_major matrix viewProjection;
    row_major matrix prevView;
    row_major matrix prevJitteredProjection;
};

// Page marking reconstructs receivers from the primary linear depth, which still
// holds the previous frame when marking runs. Rays must come from the camera that
// rendered that depth; clip selection keeps the current camera position, as the
// receivers that sample this frame do.
VsmMainCameraInfo VsmMarkDepthCamera(VsmMainCameraInfo camera)
{
    VsmMainCameraInfo result = camera;
    result.viewInverse = camera.markDepthViewInverse;
    result.projectionInverse = camera.markDepthProjectionInverse;
    return result;
}

// Vsm::Frame (VsmFrameInfo in ORGVirtualShadowMaps/VsmLayout.h): the frame as the VSM sees it, a constant buffer the setup pass uploads.
struct VsmFrameInfo
{
    uint frameIndex;
    uint directionalClipmapCount;
    uint virtualResolution;
    uint pageTableResolution;
    uint physicalAtlasPagesWide;
    uint physicalAtlasPagesHigh;
    uint maxPhysicalPages;
    uint maxAllocationRequests;
    float directionalLodBias;
    uint renderWidth;  // the primary view's render size
    uint renderHeight;
    float primaryZNear;
    // The receiver's settings (ORGVirtualShadowMaps/VsmSettings.h): SMRT, then the adaptive receiver trace.
    uint smrtRayCount;
    uint smrtSamplesPerRay;
    float smrtMaxRayAngleFromLightDegrees;
    float smrtMaxLateralTexels;
    float smrtMaxTraceDistanceWorld;
    float smrtRayLengthScale;
    uint receiverTraceEnabled;
    uint receiverTraceSampleCount;
    float receiverTraceMaxDistanceWorld;
    float receiverTraceUncertaintyScale;
    float receiverTraceDepthSafetyScale;
    uint pad0;
    float3 directionalLightDirection;  // the direction the sun's pages are rendered from
    uint pad1;
    VsmMainCameraInfo primary;
};

// Read it as: ConstantBuffer<VsmFrameInfo> vsmFrame = VsmFrameBuffer();
#define VsmFrameBuffer() ResourceDescriptorHeap[ResourceDescriptorIndex(Vsm::Frame)]

// Vsm::SliceCameras, one per page table slice (VsmMaxSliceCount): the camera that renders the slice, which the setup pass
// uploads from the host's views. Both slices of a local face hold that face's camera; an unused slice is all zero. The
// projection is unjittered.
struct VsmSliceCamera
{
    row_major matrix view;
    row_major matrix projection;
    row_major matrix viewProjection;
    uint isOrtho;
    uint3 pad;
};

struct VsmMarkTileWorkItem
{
    uint tileCoordX;
    uint tileCoordY;
    uint minDepthBits;
    uint maxDepthBits;
    uint depthBins; // the bins of [min, max] that hold a pixel (VsmMarkDepthBin)
};

// Vsm::ReceiverRequests: mark tiles of the receivers the primary linear depth does not hold (transparent surfaces), which write them
// while they shade (vsmReceiverRequests.hlsli). The next frame's marking takes them with that depth, through the same camera
// (VsmMarkDepthCamera), and empties them. They hold depths, not pages: which clip, mip and page a receiver needs is decided when the
// tile is marked, so a clip that scrolled, a sun that turned or a face in another slice since then cannot make it another page.
// Words: the header, which says what frame and grid the tiles are of, then the tiles of the render size's grid, row by row. A tile no
// receiver wrote is zero.
static const uint kVsmReceiverRequestHeaderWords = 4u; // VsmReceiverRequestHeader
static const uint kVsmReceiverRequestTileWords = 3u;   // kVsmFarthestDepthBits less the nearest depth's bits, the farthest's bits, the bins
static const uint kVsmReceiverRequestMaxTileCount = 512u * 512u; // VsmMaxMarkTileCount
static const uint kVsmFarthestDepthBits = 0x7F7FFFFFu;

uint4 VsmReceiverRequestHeader(uint frameIndex, uint renderWidth, uint renderHeight, float zNear)
{
    return uint4(frameIndex, renderWidth, renderHeight, asuint(zNear));
}

uint VsmReceiverRequestTileIndex(uint2 tileCoord, uint renderWidth)
{
    return tileCoord.y * ((renderWidth + kVsmMarkTileSize - 1u) / kVsmMarkTileSize) + tileCoord.x;
}

// Receivers cannot know their tile's range while they write, so a request's bins are fixed: 32 of half an octave from the near plane,
// the last one open.
float VsmReceiverRequestBinPosition(float depth, float zNear)
{
    return clamp(2.0f * log2(depth / max(zNear, 1.0e-6f)), 0.0f, 31.0f);
}

bool VsmSliceCameraIsOrtho(VsmSliceCamera cameraInfo)
{
    return cameraInfo.isOrtho != 0u;
}

struct VsmStats
{
    uint activeClipmapCount;
    uint validClipmapCount;
    uint allocationRequestCount;
    uint allocationDispatchGroupCount;
    uint freePhysicalPageCount;
    uint reusablePhysicalPageCount;
    // Of the pages the frame's receivers need, resident or requested, those the automatic LOD bias cannot reduce: the local
    // faces', which it does not apply to, and those of the sun's coarsest active clip.
    uint localPageCount;
    uint coarsestClipPageCount;
    uint setupResetApplied;
    uint markRequestOverflowCount;
    uint setupResetForced;
    uint setupResetNoPreviousState;
    uint setupResetStructureMismatch;
    uint setupResetLightDirectionChanged;
    float currentAllocationPercentage;
    float targetPressureLodBias;
    float smoothedPressureLodBias;
    uint framesSinceOverBudget;
    uint configuredPageRenderBudget;
    uint configuredUpgradePageRenderBudget;
    uint normalEligiblePageCount;
    uint normalAdmittedPageCount;
    uint normalDeferredPageCount;
    uint upgradeEligiblePageCount;
    uint upgradeAdmittedPageCount;
    uint upgradeDeferredPageCount;
    uint invalidUpgradeDependencyCount;
    uint admittedPageCount;
    uint normalRenderedPageCount;
    uint upgradeRenderedPageCount;
    uint upgradeCandidateInputCount;
    uint upgradeRawPageCount;
    uint upgradeRawPageOverflowCount;
    uint readyUpgradePageCount;
    uint readyUpgradePageOverflowCount;
    uint upgradeCandidateAppendOverflowCount;
    uint cumulativeUpgradePageAdmittedCount;
    uint cumulativeUpgradePageRenderedCount;
    uint cumulativeUpgradeCandidateAppendOverflowCount;
    uint cumulativeUpgradeQueueOverflowCount;
    uint upgradeInvalidationInputCount;
    uint upgradeInvalidationRejectedInputCount;
    uint upgradeInvalidationAllocatedPageTouchCount;
    uint cumulativeUpgradeInvalidationInputCount;
    uint cumulativeUpgradeInvalidationAllocatedPageTouchCount;
    uint pageTableOwnerMismatchCount;
    uint contentValidOwnerMismatchCount;
    uint newlyAllocatedPageCount;
    uint physicalPageClearCount;
    uint dynamicPageClearCount;
    uint composedPageCount;
    uint markResidentTagMismatchCount;
    uint renderedWithoutMatchingClearCount;
    uint syntheticEmptyValidPageCount;
    uint blockExpandedRequestedRecordCount;
    uint blockExpandedCommittedRecordCount;
    uint blockExpandedDroppedRecordCount;
    // Raster work dropped this frame (a cluster or voxel page that failed to load): no empty completion this frame.
    uint rasterWorkDroppedCount;
    // Admitted pages that every caster reaching them left without depth, completed as empty
    // (VsmStampRenderedPageGenerationsCSMain).
    uint emptyAdmittedCompletedCount;
    // Upgrade pages waiting out VSM_ADMIT_UPGRADE_COOLDOWN_FRAMES; still pending.
    uint upgradeCooldownDeferredPageCount;
    uint setupWrappedClearedPageTableEntries[kVsmClipmapCount];
    uint setupStaleDirtyClearedPageTableEntries[kVsmClipmapCount];
    uint markResidentCleanHits[kVsmClipmapCount];
    uint markResidentDirtyHits[kVsmClipmapCount];
    uint preAllocateNonZeroPageTableEntries[kVsmClipmapCount];
    uint preAllocateDirtyPageTableEntries[kVsmClipmapCount];
    uint selectedPixels[kVsmClipmapCount];
    uint projectionRejectedPixels[kVsmClipmapCount];
    uint requestedPages[kVsmClipmapCount];
    uint nonZeroPageTableEntries[kVsmClipmapCount];
    uint allocatedPageTableEntries[kVsmClipmapCount];
    uint dirtyPageTableEntries[kVsmClipmapCount];
    uint clearedUnwrittenDirtyPages[kVsmClipmapCount];
    uint visitedPageTableEntries[kVsmClipmapCount];
    uint visitedDirtyPageTableEntries[kVsmClipmapCount];
    uint predictiveInvalidatedPageTableEntries[kVsmClipmapCount];
    uint invalidatedCurrentBoundsPageTableEntries[kVsmClipmapCount];
    uint invalidatedPreviousBoundsPageTableEntries[kVsmClipmapCount];
    // Receiver-side outcome of the primary deferred pass's directional lookup,
    // counted per pixel (only while frame telemetry is enabled).
    uint receiverLookupPixels;
    uint receiverPreferredSampledPixels;
    uint receiverFallbackOnePixels;
    uint receiverFallbackTwoPixels;
    uint receiverNoSamplePixels;
    uint receiverPreferredUnallocatedPixels;
    uint receiverPreferredNotVisitedPixels;
    uint receiverPreferredNoContentPixels;
    uint receiverPreferredTagMismatchPixels;
    uint receiverPreferredDepthMissingPixels;
    uint receiverTexelClearedPixels;
    uint receiverShadowedPixels;
    // Reprojected against the previous frame (CLodReceiverHistory).
    uint receiverHistoryValidPixels;
    uint receiverFlipPixels;
    uint receiverHardFlipPixels;
    uint receiverFlipClipChangedPixels;
    uint receiverFlipSamePagePixels;
    uint receiverFlipPageChangedPixels;
    uint receiverHardFlipSamePagePixels;
    uint receiverSoftOnlyFlipPixels;
    uint receiverFlipToLitPixels;
    uint receiverFlipPageChangedByClip[kVsmClipmapCount];
    // Screen-centre probe: current/previous packed outcome and physical page.
    uint receiverProbe[4];
    float effectiveDirectionalLodBias;
};

// Vsm::PhysicalPageInfo, one per physical page. meta: owner virtual address, last touched frame, flags, owner slice. view:
// for a directional page, the slice camera's view translation (xyz) and the absolute page tag (w, as float bits) its texels
// were rendered with.
struct VsmPhysicalPageInfo
{
    uint4 meta;
    float4 view;
};

struct VsmBlockMeta
{
    uint packedVirtualBlockOrigin;
    uint packedWrappedBlockOrigin;
    uint activePageMask;
    uint packedActiveRectAndFlags;
    uint packedPhysicalPageIndices[kVsmBlockPackedPhysicalPageIndexCount];
};

// The setup pass fills a slice's row whole, or leaves it zero.
bool VsmClipmapIsValid(VsmClipmapInfo clipmapInfo)
{
    return (clipmapInfo.flags & kVsmClipmapValidFlag) != 0u;
}

// The first slice viewID renders (a local face renders that one and the next), or kVsmInvalidSlice when it renders none.
// viewSlices is Vsm::ViewSlices (VsmViewSlicesBuffer()).
uint VsmFindClipmapIndexForView(uint viewID, StructuredBuffer<uint> viewSlices)
{
    if (viewID >= kVsmMaxViewRowCount)
    {
        return kVsmInvalidSlice;
    }
    const uint slice = viewSlices[viewID];
    return slice < kVsmMaxSliceCount ? slice : kVsmInvalidSlice;
}

bool VsmTryGetClipmapInfoForView(
    uint viewID,
    StructuredBuffer<uint> viewSlices,
    StructuredBuffer<VsmClipmapInfo> clipmapInfos,
    out VsmClipmapInfo clipmapInfo)
{
    const uint clipmapIndex = VsmFindClipmapIndexForView(viewID, viewSlices);
    if (clipmapIndex >= kVsmMaxSliceCount)
    {
        clipmapInfo = (VsmClipmapInfo)0;
        return false;
    }
    clipmapInfo = clipmapInfos[clipmapIndex];
    return true;
}

// Whether viewID renders slice, whose row is info: a local face's second slice (clipLevel 1) belongs to the view of
// the slice before it.
bool VsmViewRendersSlice(uint viewID, uint slice, VsmClipmapInfo info, StructuredBuffer<uint> viewSlices)
{
    const uint firstSlice = (info.flags & kVsmClipmapLocalFlag) != 0u ? slice - info.clipLevel : slice;
    return VsmFindClipmapIndexForView(viewID, viewSlices) == firstSlice;
}

bool VsmPageEntryCanRaster(uint pageEntry)
{
    const uint requiredMask =
        kVsmAllocatedMask |
        kVsmDirtyMask |
        kVsmAdmittedThisFrameMask;
    return (pageEntry & requiredMask) == requiredMask;
}

bool VsmPageEntryIsDynamicActive(uint pageEntry)
{
    const uint requiredMask =
        kVsmAllocatedMask |
        kVsmVisitedMask;
    return (pageEntry & requiredMask) == requiredMask;
}

bool VsmPageEntryHasSampleableContent(uint pageEntry)
{
    // Lookups sample the transient composite atlas, not the persistent static
    // atlas. A page therefore becomes sampleable only after this frame's mark
    // pass visited it and the clear pass initialized its transient copy. Static
    // ContentValid alone is not enough: an unvisited fallback page can retain
    // arbitrary dynamic texels from an earlier frame or physical-page owner.
    // Dynamic-only pages remain supported once their current-frame raster sets
    // DynamicContent.
    return VsmPageEntryIsDynamicActive(pageEntry) &&
        (pageEntry &
            (kVsmContentValidMask |
             kVsmDynamicContentMask)) != 0u;
}

// The page hierarchy carries both raster domains in one R32_UINT texture.
// Keeping the domains as independent bits lets rigid/static and animated
// casters share the hierarchy build and traversal machinery without making
// every rigid caster visit every cached page each frame.
static const uint kVsmHierarchyStaticMask = 1u;
static const uint kVsmHierarchyDynamicMask = 2u;

bool VsmPageEntryCanRasterLayer(
    uint pageEntry,
    bool dynamicLayer)
{
    return dynamicLayer
        ? VsmPageEntryIsDynamicActive(pageEntry)
        : VsmPageEntryCanRaster(pageEntry);
}

uint VsmPackAbsolutePageTag(
    uint2 logicalPageCoords,
    int unwrappedPageOffsetX,
    int unwrappedPageOffsetY)
{
    const int2 absolutePageCoords =
        int2(logicalPageCoords) -
        int2(unwrappedPageOffsetX, unwrappedPageOffsetY);
    return
        (uint(absolutePageCoords.x) & 0xFFFFu) |
        ((uint(absolutePageCoords.y) & 0xFFFFu) << 16u);
}

uint VsmWrapPageCoord(uint coord, uint offset, uint pageTableResolution)
{
    const uint wrappedOffset = pageTableResolution > 0u ? (offset % pageTableResolution) : 0u;
    return pageTableResolution > 0u
        ? ((coord + pageTableResolution - wrappedOffset) % pageTableResolution)
        : 0u;
}

uint2 VsmVirtualPageCoordsFromUv(float2 shadowUv, uint pageTableResolution)
{
    const float2 clampedUv = saturate(shadowUv);
    return min(
        (uint2)(clampedUv * pageTableResolution),
        max(pageTableResolution, 1u) - 1u);
}

uint2 VsmVirtualPageCoordsFromUv(float2 shadowUv, VsmClipmapInfo clipmapInfo)
{
    return VsmVirtualPageCoordsFromUv(shadowUv, kVsmMaxPageTableResolution);
}

bool VsmClipmapUsesDynamicSkinnedCasters(VsmClipmapInfo clipmapInfo)
{
    return (clipmapInfo.flags & kVsmClipmapDynamicSkinnedFlag) != 0u;
}

bool VsmClipmapDeformationIsAtRest(VsmClipmapInfo clipmapInfo)
{
    return (clipmapInfo.flags & kVsmClipmapDeformationAtRestFlag) != 0u;
}

bool VsmClipmapIsLocal(VsmClipmapInfo clipmapInfo)
{
    return (clipmapInfo.flags & kVsmClipmapLocalFlag) != 0u;
}

// A fallback candidate's shadowClipmapIndex: the slice in the low bits and, for a local face, the coarsest mip whose
// pages need the refined group, plus one, in the high byte. Coarser mips' LOD threshold already accepts the group the
// candidate stood in with, so upgrading their pages would redraw them for nothing. Zero there means every mip.
static const uint kVsmCandidateSliceMask = 0x00FFFFFFu;
static const uint kVsmCandidateMipShift = 24u;

uint VsmPackCandidateSlice(uint slice, uint coarsestMip)
{
    return (slice & kVsmCandidateSliceMask) | ((min(coarsestMip, 7u) + 1u) << kVsmCandidateMipShift);
}

uint VsmCandidateSlice(uint packed)
{
    return packed & kVsmCandidateSliceMask;
}

uint VsmCandidateCoarsestMip(uint packed)
{
    const uint encoded = packed >> kVsmCandidateMipShift;
    return encoded == 0u ? 7u : encoded - 1u;
}

// Where a local face's mip lives: which of the face's two slices (0 or 1), and its page rectangle there. Mips 1-7 are
// packed into the second slice at origins that are multiples of their own size, so no 4x4-page block, and no texel of
// a dirty-hierarchy mip up to a mip's own top level, mixes two mips.
uint VsmLocalMipSliceOffset(uint mip)
{
    return mip == 0u ? 0u : 1u;
}

uint VsmLocalMipPagesPerAxis(uint mip)
{
    return kVsmMaxPageTableResolution >> min(mip, kVsmLocalMipCount - 1u);
}

uint2 VsmLocalMipPageOrigin(uint mip)
{
    if (mip <= 1u)
    {
        return uint2(0u, 0u);
    }
    if (mip >= kVsmLocalMipCount - 1u)
    {
        // At (126, 0) the last mip's single page would share mip 6's block at (124, 0).
        return uint2(kVsmMaxPageTableResolution - 4u, 4u);
    }
    return uint2(kVsmMaxPageTableResolution - (kVsmMaxPageTableResolution >> (mip - 1u)), 0u);
}

// The mip a page of a local face's slice belongs to, or kVsmLocalMipCount for a page no mip uses.
uint VsmLocalMipForSlicePage(uint sliceOffset, uint2 pageCoord)
{
    if (sliceOffset == 0u)
    {
        return 0u;
    }
    [unroll]
    for (uint mip = 1u; mip < kVsmLocalMipCount; ++mip)
    {
        const uint2 origin = VsmLocalMipPageOrigin(mip);
        const uint size = VsmLocalMipPagesPerAxis(mip);
        if (all(pageCoord >= origin) && all(pageCoord < origin + size))
        {
            return mip;
        }
    }
    return kVsmLocalMipCount;
}

// The mip of a local light face whose texels best match a receiver's screen pixel: the finest whose texel is at least
// the pixel's size, so marking and lookup ask for the same pages. pixelWorldSize is the receiver pixel's width in the
// world; faceTexelWorldSize is the face's mip 0 texel at the receiver's depth.
float VsmLocalContinuousMip(float pixelWorldSize, float faceTexelWorldSize, float lodBias)
{
    return log2(max(pixelWorldSize, 1.0e-8f) / max(faceTexelWorldSize, 1.0e-8f)) + lodBias;
}

uint VsmLocalSelectMip(float continuousMip)
{
    return (uint)clamp(floor(continuousMip), 0.0f, (float)(kVsmLocalMipCount - 1u));
}

// A face uv (0..1 across the face) as a uv across the slice canvas that holds mip.
float2 VsmLocalMipCanvasUv(float2 faceUv, uint mip)
{
    const float pages = (float)kVsmMaxPageTableResolution;
    // Just short of 1, so a uv on the face's far edge stays on the mip's last page, not the next mip's first.
    const float2 clampedUv = min(saturate(faceUv), 0.99999f.xx);
    return ((float2)VsmLocalMipPageOrigin(mip) +
        clampedUv * (float)VsmLocalMipPagesPerAxis(mip)) / pages;
}

uint2 VsmReceiverSubpageCoordsFromUv(float2 shadowUv, uint pageTableResolution)
{
    const uint resolution = max(pageTableResolution, 1u) *
        kVsmReceiverSubpagesPerAxis;
    return min((uint2)(saturate(shadowUv) * resolution), resolution - 1u);
}

uint2 VsmReceiverSubpageCoordsFromUv(
    float2 shadowUv,
    uint pageTableResolution,
    uint subpagesPerAxis)
{
    const uint resolution = max(pageTableResolution, 1u) * max(subpagesPerAxis, 1u);
    return min((uint2)(saturate(shadowUv) * resolution), resolution - 1u);
}

uint2 VsmReceiverMaskForPageRect(
    uint2 globalSubpageMin,
    uint2 globalSubpageMax,
    uint2 pageCoord,
    uint subpagesPerAxis)
{
    const uint2 pageOrigin = pageCoord * subpagesPerAxis;
    if (any(globalSubpageMax < pageOrigin) ||
        any(globalSubpageMin >= pageOrigin + subpagesPerAxis))
    {
        return uint2(0u, 0u);
    }
    const uint2 localMin = max(globalSubpageMin, pageOrigin) - pageOrigin;
    const uint2 localMax = min(globalSubpageMax, pageOrigin + subpagesPerAxis - 1u) - pageOrigin;
    const uint width = localMax.x - localMin.x + 1u;
    const uint rowBits = ((1u << width) - 1u) << localMin.x;
    uint2 result = uint2(0u, 0u);
    [unroll]
    for (uint y = 0u; y < 8u; ++y)
    {
        if (y < subpagesPerAxis && y >= localMin.y && y <= localMax.y)
        {
            const uint bitOffset = y * subpagesPerAxis;
            if (bitOffset < 32u)
            {
                result.x |= rowBits << bitOffset;
            }
            else
            {
                result.y |= rowBits << (bitOffset - 32u);
            }
        }
    }
    return result;
}

uint VsmReceiverPageLinearIndex(uint2 pageCoord, uint clipmapIndex)
{
    return clipmapIndex *
            (kVsmMaxPageTableResolution *
                kVsmMaxPageTableResolution) +
        pageCoord.y * kVsmMaxPageTableResolution +
        pageCoord.x;
}

uint VsmBlockMaskForPageRect(
    uint2 logicalPageMin,
    uint2 logicalPageMax,
    uint2 blockOriginPage)
{
    uint activeMask = 0u;
    [unroll]
    for (uint localPageY = 0u;
         localPageY < kVsmBlockPagesPerAxis;
         ++localPageY)
    {
        [unroll]
        for (uint localPageX = 0u;
             localPageX < kVsmBlockPagesPerAxis;
             ++localPageX)
        {
            const uint2 logicalPageCoord =
                blockOriginPage + uint2(localPageX, localPageY);
            if (all(logicalPageCoord >= logicalPageMin) &&
                all(logicalPageCoord <= logicalPageMax))
            {
                activeMask |= 1u <<
                    (localPageY * kVsmBlockPagesPerAxis +
                        localPageX);
            }
        }
    }
    return activeMask;
}

uint2 VsmWrappedPageCoords(
    uint2 virtualPageCoords,
    VsmClipmapInfo clipmapInfo)
{
    return uint2(
        VsmWrapPageCoord(virtualPageCoords.x, clipmapInfo.pageOffsetX, kVsmMaxPageTableResolution),
        VsmWrapPageCoord(virtualPageCoords.y, clipmapInfo.pageOffsetY, kVsmMaxPageTableResolution));
}

uint2 VsmVirtualTexelCoordsFromUv(float2 shadowUv, uint virtualResolution)
{
    const float2 clampedUv = saturate(shadowUv);
    return min(
        (uint2)(clampedUv * virtualResolution),
        max(virtualResolution, 1u) - 1u);
}

uint2 VsmVirtualTexelCoordsFromUv(float2 shadowUv, VsmClipmapInfo clipmapInfo)
{
    return VsmVirtualTexelCoordsFromUv(shadowUv, kVsmFixedVirtualResolution);
}

uint2 VsmVirtualPageCoordsFromPixel(uint2 pixel, VsmClipmapInfo clipmapInfo)
{
    const uint clampedResolution = kVsmFixedVirtualResolution;
    const uint clampedPageTableResolution = kVsmMaxPageTableResolution;
    const uint2 clampedPixel = min(pixel, clampedResolution - 1u);
    return min(
        clampedPixel / kVsmPhysicalPageSize,
        clampedPageTableResolution - 1u);
}

uint2 VsmBlockCoordFromPageCoord(uint2 pageCoord)
{
    return pageCoord / kVsmBlockPagesPerAxis;
}

uint2 VsmBlockOriginFromBlockCoord(uint2 blockCoord)
{
    return blockCoord * kVsmBlockPagesPerAxis;
}

uint VsmBlockLinearIndex(uint2 blockCoord, uint clipmapIndex)
{
    return clipmapIndex * kVsmMaxBlocksPerClipmap +
        blockCoord.y * kVsmMaxBlocksPerAxis +
        blockCoord.x;
}

void VsmUnpackBlockLinearIndex(uint blockLinearIndex, out uint2 blockCoord, out uint clipmapIndex)
{
    clipmapIndex = blockLinearIndex / kVsmMaxBlocksPerClipmap;
    const uint blockIndexWithinClipmap = blockLinearIndex % kVsmMaxBlocksPerClipmap;
    blockCoord = uint2(
        blockIndexWithinClipmap % kVsmMaxBlocksPerAxis,
        blockIndexWithinClipmap / kVsmMaxBlocksPerAxis);
}

uint VsmBlockLocalPageIndex(uint2 localPageCoord)
{
    return localPageCoord.x + localPageCoord.y * kVsmBlockPagesPerAxis;
}

uint VsmPackBlockPageCoords(uint2 pageCoords)
{
    return (pageCoords.x & 0xFFFFu) | ((pageCoords.y & 0xFFFFu) << 16u);
}

uint2 VsmUnpackBlockPageCoords(uint packedPageCoords)
{
    return uint2(packedPageCoords & 0xFFFFu, (packedPageCoords >> 16u) & 0xFFFFu);
}

uint VsmPackBlockActiveRect(uint2 minLocalPageCoord, uint2 maxLocalPageCoord, bool overflowed)
{
    return
        ((minLocalPageCoord.x & 0x3u) << 0u) |
        ((minLocalPageCoord.y & 0x3u) << 2u) |
        ((maxLocalPageCoord.x & 0x3u) << 4u) |
        ((maxLocalPageCoord.y & 0x3u) << 6u) |
        ((overflowed ? 1u : 0u) << 8u);
}

uint2 VsmUnpackBlockActiveRectMin(uint packedActiveRect)
{
    return uint2((packedActiveRect >> 0u) & 0x3u, (packedActiveRect >> 2u) & 0x3u);
}

uint2 VsmUnpackBlockActiveRectMax(uint packedActiveRect)
{
    return uint2((packedActiveRect >> 4u) & 0x3u, (packedActiveRect >> 6u) & 0x3u);
}

bool VsmBlockActiveRectOverflowed(uint packedActiveRect)
{
    return ((packedActiveRect >> 8u) & 0x1u) != 0u;
}

// A block's active-block metadata also holds which of its pages are active, one bit per page (bit y * 4 + x) above
// bit 16: its active rect bounds them, but can hold inactive pages too.
static const uint kVsmBlockActivePageMaskShift = 16u;

uint VsmBlockActivePageMask(uint packedActiveBlock)
{
    return packedActiveBlock >> kVsmBlockActivePageMaskShift;
}

// The pages of a rect of a block's pages, as an active page mask.
uint VsmBlockPageRectMask(uint2 minLocalPageCoord, uint2 maxLocalPageCoord)
{
    const uint rowBits = ((1u << (maxLocalPageCoord.x + 1u)) - 1u) & ~((1u << minLocalPageCoord.x) - 1u);
    uint mask = 0u;
    [unroll]
    for (uint y = 0u; y < kVsmBlockPagesPerAxis; ++y)
    {
        if (y >= minLocalPageCoord.y && y <= maxLocalPageCoord.y)
        {
            mask |= rowBits << (y * kVsmBlockPagesPerAxis);
        }
    }
    return mask;
}

// The bounding rect of the pages in a non-empty page mask.
void VsmBlockPageMaskBounds(uint pageMask, out uint2 minLocalPageCoord, out uint2 maxLocalPageCoord)
{
    const uint columns = (pageMask | (pageMask >> 4u) | (pageMask >> 8u) | (pageMask >> 12u)) & 0xFu;
    const uint rows =
        ((pageMask & 0x000Fu) != 0u ? 1u : 0u) | ((pageMask & 0x00F0u) != 0u ? 2u : 0u) |
        ((pageMask & 0x0F00u) != 0u ? 4u : 0u) | ((pageMask & 0xF000u) != 0u ? 8u : 0u);
    minLocalPageCoord = uint2(firstbitlow(columns), firstbitlow(rows));
    maxLocalPageCoord = uint2(firstbithigh(columns), firstbithigh(rows));
}

bool VsmBlockActiveRectContainsPage(uint packedActiveRect, uint2 localPageCoord)
{
    const uint2 minLocalPageCoord = VsmUnpackBlockActiveRectMin(packedActiveRect);
    const uint2 maxLocalPageCoord = VsmUnpackBlockActiveRectMax(packedActiveRect);
    return all(localPageCoord >= minLocalPageCoord) && all(localPageCoord <= maxLocalPageCoord);
}

bool VsmAnyRenderablePageInPixelRect(
    uint2 minPixel,
    uint2 maxPixel,
    VsmClipmapInfo clipmapInfo,
    bool dynamicLayer,
    RWTexture2DArray<uint> pageTable)
{
    if (!VsmClipmapIsValid(clipmapInfo))
    {
        return false;
    }

    if (minPixel.x > maxPixel.x || minPixel.y > maxPixel.y)
    {
        return false;
    }

    const uint2 minPageCoords = VsmVirtualPageCoordsFromPixel(minPixel, clipmapInfo);
    const uint2 maxPageCoords = VsmVirtualPageCoordsFromPixel(maxPixel, clipmapInfo);

    [loop]
    for (uint pageY = minPageCoords.y; pageY <= maxPageCoords.y; ++pageY)
    {
        [loop]
        for (uint pageX = minPageCoords.x; pageX <= maxPageCoords.x; ++pageX)
        {
            const uint2 wrappedPageCoords = VsmWrappedPageCoords(uint2(pageX, pageY), clipmapInfo);
            const uint pageEntry = pageTable[uint3(wrappedPageCoords, clipmapInfo.pageTableLayer)];
            if (VsmPageEntryCanRasterLayer(pageEntry, dynamicLayer))
            {
                return true;
            }
        }
    }

    return false;
}

bool VsmAnyRenderablePageInPageRect(
    uint2 minPageCoords,
    uint2 maxPageCoords,
    VsmClipmapInfo clipmapInfo,
    bool dynamicLayer,
    RWTexture2DArray<uint> pageTable)
{
    if (!VsmClipmapIsValid(clipmapInfo))
    {
        return false;
    }

    if (minPageCoords.x > maxPageCoords.x || minPageCoords.y > maxPageCoords.y)
    {
        return false;
    }

    [loop]
    for (uint pageY = minPageCoords.y; pageY <= maxPageCoords.y; ++pageY)
    {
        [loop]
        for (uint pageX = minPageCoords.x; pageX <= maxPageCoords.x; ++pageX)
        {
            const uint2 wrappedPageCoords = VsmWrappedPageCoords(uint2(pageX, pageY), clipmapInfo);
            const uint pageEntry = pageTable[uint3(wrappedPageCoords, clipmapInfo.pageTableLayer)];
            if (VsmPageEntryCanRasterLayer(pageEntry, dynamicLayer))
            {
                return true;
            }
        }
    }

    return false;
}

uint2 VsmPhysicalAtlasPixel(uint physicalPageIndex, uint2 virtualTexelCoords, uint physicalAtlasPagesWide)
{
    const uint atlasPageX = physicalAtlasPagesWide > 0u ? (physicalPageIndex % physicalAtlasPagesWide) : 0u;
    const uint atlasPageY = physicalAtlasPagesWide > 0u ? (physicalPageIndex / physicalAtlasPagesWide) : 0u;
    return uint2(
        atlasPageX * kVsmPhysicalPageSize + (virtualTexelCoords.x % kVsmPhysicalPageSize),
        atlasPageY * kVsmPhysicalPageSize + (virtualTexelCoords.y % kVsmPhysicalPageSize));
}

// The atlas is kVsmPhysicalPageSize texels per page: its width in pages is the physical page texture's width over that.
uint2 VsmPhysicalAtlasPixel(uint physicalPageIndex, uint2 virtualTexelCoords, RWTexture2D<uint> physicalPages)
{
    uint width, height;
    physicalPages.GetDimensions(width, height);
    return VsmPhysicalAtlasPixel(physicalPageIndex, virtualTexelCoords, width / kVsmPhysicalPageSize);
}

uint2 VsmPhysicalAtlasPixel(uint physicalPageIndex, uint2 virtualTexelCoords, Texture2D<uint> physicalPages)
{
    uint width, height;
    physicalPages.GetDimensions(width, height);
    return VsmPhysicalAtlasPixel(physicalPageIndex, virtualTexelCoords, width / kVsmPhysicalPageSize);
}

// Only keeps a texel size out of a division or a logarithm. It must stay far below real ones: a ladder fitted to a scene of a few
// units has clip 0 texels under 1e-6, and a larger size here picks clips that do not reach the receiver.
static const float kVsmMinTexelWorldSize = 1.0e-12f;

// How far from the camera clip 0 holds a receiver in every direction: its half extent less a page, since clips scroll in whole pages.
// Clip i holds one up to 2^i times that, and is read up to 2^(i - bias) times it (VsmClipReadReach in ORGVirtualShadowMaps/VsmLayout.h
// is the C++ side).
float VsmClipmapBaseDistance(float clip0TexelWorldSize)
{
    const float pageCount = (float)kVsmFixedVirtualPageCountPerAxis;
    const float clip0HalfExtent = 0.5f * max(clip0TexelWorldSize, kVsmMinTexelWorldSize) * (float)kVsmFixedVirtualResolution;
    return max(clip0HalfExtent * ((pageCount - 2.0f) / pageCount), kVsmMinTexelWorldSize);
}

float VsmContinuousClipmapLevel(
    float3 positionWS,
    float3 cameraPositionWS,
    float clip0TexelWorldSize,
    float directionalLodBias,
    uint activeClipmapCount)
{
    if (activeClipmapCount == 0u)
    {
        return 0.0f;
    }

    const float baseScale = VsmClipmapBaseDistance(clip0TexelWorldSize);
    const float distanceFromCamera = length(positionWS - cameraPositionWS);
    // The configured bias is baked into clip0TexelWorldSize. Keeping the same
    // full (fractional) term here cancels that physical scale for clip ownership
    // while the selected clip's texel/page footprint changes continuously.
    const float clipLevel =
        log2(max(distanceFromCamera / baseScale, 1.0f)) +
        directionalLodBias;
    return clamp(
        clipLevel,
        0.0f,
        (float)(activeClipmapCount - 1u));
}

float VsmContinuousTexelWorldSize(
    float3 positionWS,
    float3 cameraPositionWS,
    float clip0TexelWorldSize,
    float directionalLodBias,
    uint activeClipmapCount)
{
    return max(clip0TexelWorldSize, kVsmMinTexelWorldSize) * exp2(
        VsmContinuousClipmapLevel(
            positionWS,
            cameraPositionWS,
            clip0TexelWorldSize,
            directionalLodBias,
            activeClipmapCount));
}

uint VsmSelectClipmapIndex(
    float3 positionWS,
    float3 cameraPositionWS,
    float clip0TexelWorldSize,
    float directionalLodBias,
    uint activeClipmapCount)
{
    if (activeClipmapCount == 0u)
    {
        return 0u;
    }

    const float clipLevel = ceil(
        VsmContinuousClipmapLevel(
            positionWS,
            cameraPositionWS,
            clip0TexelWorldSize,
            directionalLodBias,
            activeClipmapCount));
    return min((uint)clipLevel, activeClipmapCount - 1u);
}

#endif
