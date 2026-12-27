// The virtual shadow map's page management: setup, marking, allocation, admission, clearing, invalidation, fallback
// pages, dirty tracking and compose (VirtualShadows/PageManagement/RenderPasses).
#include "VsmShaders/VSM/RootConstants/vsmAllocateRootConstants.h"
#include "VsmShaders/VSM/RootConstants/vsmAdmitPagesRootConstants.h"
#include "VsmShaders/VSM/RootConstants/vsmBuildPageListsRootConstants.h"
#include "VsmShaders/VSM/RootConstants/vsmClearDirtyBitsRootConstants.h"
#include "VsmShaders/VSM/RootConstants/vsmBuildActiveBlocksRootConstants.h"
#include "VsmShaders/VSM/RootConstants/vsmApplyUpgradesRootConstants.h"
#include "VsmShaders/VSM/RootConstants/vsmClearRootConstants.h"
#include "VsmShaders/VSM/RootConstants/vsmComposeRootConstants.h"
#include "VsmShaders/VSM/RootConstants/vsmFreeWrappedRootConstants.h"
#include "VsmShaders/VSM/RootConstants/vsmGatherStatsRootConstants.h"
#include "VsmShaders/VSM/RootConstants/vsmDirtyHierarchyRootConstants.h"
#include "VsmShaders/VSM/RootConstants/vsmDeduplicatePredictedPagesRootConstants.h"
#include "VsmShaders/VSM/RootConstants/vsmExpandPredictedPagesRootConstants.h"
#include "VsmShaders/VSM/RootConstants/vsmInvalidateRootConstants.h"
#include "VsmShaders/VSM/RootConstants/vsmMarkBlocksRootConstants.h"
#include "VsmShaders/VSM/RootConstants/vsmBuildMarkTilesRootConstants.h"
#include "VsmShaders/VSM/RootConstants/vsmResolveMarkedBlocksRootConstants.h"
#include "VsmShaders/VSM/RootConstants/vsmSetupRootConstants.h"
#include "VsmShaders/VSM/RootConstants/vsmClearUintBufferRootConstants.h"
#include "VsmShaders/VSM/RootConstants/vsmBuildDispatchArgsRootConstants.h"
// The host's views and frame (VsmIn::View::*), through the VSM host view interface.
#include "VsmHost/vsm_view.hlsli"
#include "VsmShaders/vsmPageManagement.hlsli"

[shader("compute")]
[numthreads(8, 8, 1)]
void VsmClearPhysicalPagesCSMain(
    uint3 groupId : SV_GroupID,
    uint3 groupThreadId : SV_GroupThreadID)
{
    if (groupId.x >= VSM_CLEAR_PHYSICAL_PAGE_COUNT)
    {
        return;
    }

    RWTexture2D<uint> staticPages = ResourceDescriptorHeap[VSM_CLEAR_STATIC_PAGES_DESCRIPTOR_INDEX];
    RWTexture2D<uint> dynamicPages = ResourceDescriptorHeap[VSM_CLEAR_DYNAMIC_PAGES_DESCRIPTOR_INDEX];
    RWStructuredBuffer<uint> dirtyFlags = ResourceDescriptorHeap[VSM_CLEAR_DIRTY_FLAGS_DESCRIPTOR_INDEX];
    RWTexture2DArray<uint> pageTable = ResourceDescriptorHeap[VSM_CLEAR_PAGE_TABLE_DESCRIPTOR_INDEX];
    RWStructuredBuffer<VsmPhysicalPageInfo> pageMetadata = ResourceDescriptorHeap[VSM_CLEAR_PAGE_METADATA_DESCRIPTOR_INDEX];
    RWStructuredBuffer<VsmStats> statsBuffer =
        ResourceDescriptorHeap[VSM_CLEAR_STATS_DESCRIPTOR_INDEX];
    ConstantBuffer<VsmFrameInfo> vsmFrame = VsmFrameBuffer();

    if (groupThreadId.x == 0u && groupThreadId.y == 0u)
    {
        const uint physicalPageIndex = groupId.x;
        const uint dirtyWordIndex = physicalPageIndex >> 5u;
        const uint dirtyBitMask = 1u << (physicalPageIndex & 31u);
        const uint dirtyWord = dirtyFlags[dirtyWordIndex];
        gVsmShouldClearPage = (dirtyWord & dirtyBitMask) != 0u ? 1u : 0u;
        gVsmShouldClearDynamicPage = 0u;
        gVsmInitializeDynamicFromStatic = 0u;
        gVsmDynamicClipmapIndex = 0u;
        gVsmCachedViewTranslationZ = 0.0f;
        gVsmCurrentViewTranslationZ = 0.0f;
        const uint4 dynamicMeta = pageMetadata[physicalPageIndex].meta;
        if ((dynamicMeta.z & kVsmPhysicalPageResidentFlag) != 0u &&
            dynamicMeta.w < kVsmMaxSliceCount &&
            dynamicMeta.x < VSM_CLEAR_PAGE_TABLE_RESOLUTION *
                VSM_CLEAR_PAGE_TABLE_RESOLUTION)
        {
            const uint2 ownerCoords = uint2(
                dynamicMeta.x % VSM_CLEAR_PAGE_TABLE_RESOLUTION,
                dynamicMeta.x / VSM_CLEAR_PAGE_TABLE_RESOLUTION);
            const uint ownerEntry = pageTable[uint3(ownerCoords, dynamicMeta.w)];
            gVsmShouldClearDynamicPage =
                VsmPageEntryIsDynamicActive(ownerEntry) &&
                (ownerEntry & kVsmPhysicalPageIndexMask) == physicalPageIndex
                    ? 1u
                    : 0u;
            if (gVsmShouldClearDynamicPage != 0u)
            {
                InterlockedAdd(statsBuffer[0].dynamicPageClearCount, 1u);
                uint ignoredDynamicContent = 0u;
                InterlockedAnd(
                    pageTable[uint3(ownerCoords, dynamicMeta.w)],
                    ~kVsmDynamicContentMask,
                    ignoredDynamicContent);
                // Initialize every clean active page with its persistent static
                // contents before skinned raster. Dirty pages are cleared below
                // and picked up by the post-raster compose after static validity
                // is finalized.
                gVsmInitializeDynamicFromStatic =
                    gVsmShouldClearPage == 0u &&
                    (ownerEntry & kVsmContentValidMask) != 0u
                        ? 1u
                        : 0u;
                if (gVsmInitializeDynamicFromStatic != 0u)
                {
                    StructuredBuffer<VsmClipmapInfo> clipmapInfos =
                        ResourceDescriptorHeap[
                            VSM_CLEAR_CLIPMAP_INFO_DESCRIPTOR_INDEX];
                    StructuredBuffer<VsmSliceCamera> sliceCameras =
                        ResourceDescriptorHeap[ResourceDescriptorIndex(Vsm::SliceCameras)];
                    RWStructuredBuffer<VsmPhysicalPageInfo> physicalPageInfo =
                        ResourceDescriptorHeap[
                            VSM_CLEAR_PAGE_METADATA_DESCRIPTOR_INDEX];
                    const VsmClipmapInfo dynamicClipmapInfo =
                        clipmapInfos[dynamicMeta.w];
                    gVsmDynamicClipmapIndex = dynamicMeta.w;
                    gVsmCachedViewTranslationZ =
                        physicalPageInfo[physicalPageIndex].view.z;
                    gVsmCurrentViewTranslationZ =
                        sliceCameras[dynamicMeta.w].view[3].z;
                    InterlockedAdd(statsBuffer[0].composedPageCount, 1u);
                }
            }
        }
        if (gVsmShouldClearPage != 0u)
        {
            InterlockedAdd(statsBuffer[0].physicalPageClearCount, 1u);
            uint ignored = 0u;
            InterlockedAnd(dirtyFlags[dirtyWordIndex], ~dirtyBitMask, ignored);

            // Clearing the physical page invalidates the cached depth contents.
            // Keep Dirty so the page can be rerendered, but drop ContentValid so
            // lookups never sample a cleared atlas page as if it were still valid.
            const uint4 meta = pageMetadata[physicalPageIndex].meta;
            if ((meta.z & kVsmPhysicalPageResidentFlag) != 0u)
            {
                uint4 clearedMeta = meta;
                clearedMeta.y =
                    kVsmClearEpochPendingMask |
                    (vsmFrame.frameIndex &
                        ~kVsmClearEpochPendingMask);
                pageMetadata[physicalPageIndex].meta = clearedMeta;
                const uint virtualAddress = meta.x;
                const uint clipmapIndex = meta.w;
                const uint pageX = virtualAddress % VSM_CLEAR_PAGE_TABLE_RESOLUTION;
                const uint pageY = virtualAddress / VSM_CLEAR_PAGE_TABLE_RESOLUTION;
                StructuredBuffer<VsmClipmapInfo> clipmapInfos =
                    ResourceDescriptorHeap[
                        VSM_CLEAR_CLIPMAP_INFO_DESCRIPTOR_INDEX];
                const VsmClipmapInfo clipmapInfo =
                    clipmapInfos[clipmapIndex];
                const uint2 logicalPageCoords =
                    VsmUnwrappedPageCoords(
                        uint2(pageX, pageY),
                        clipmapInfo);
                const uint pageTag =
                    VsmPackAbsolutePageTag(
                        logicalPageCoords,
                        clipmapInfo.unwrappedPageOffsetX,
                        clipmapInfo.unwrappedPageOffsetY);
                StructuredBuffer<VsmSliceCamera> sliceCameras =
                    ResourceDescriptorHeap[ResourceDescriptorIndex(Vsm::SliceCameras)];
                RWStructuredBuffer<VsmPhysicalPageInfo> physicalPageInfo =
                    ResourceDescriptorHeap[
                        VSM_CLEAR_PAGE_METADATA_DESCRIPTOR_INDEX];
                physicalPageInfo[physicalPageIndex].view =
                    float4(
                        sliceCameras[clipmapIndex].view[3].xyz,
                        asfloat(pageTag));
                uint ignoredAnd = 0u;
                InterlockedAnd(
                    pageTable[uint3(pageX, pageY, clipmapIndex)],
                    ~(kVsmContentValidMask | kVsmRerenderedThisFrameMask),
                    ignoredAnd);

                uint ignoredOr = 0u;
                InterlockedOr(pageTable[uint3(pageX, pageY, clipmapIndex)], kVsmDirtyMask, ignoredOr);
            }
        }
    }
    GroupMemoryBarrierWithGroupSync();

    if (gVsmShouldClearPage == 0u &&
        gVsmShouldClearDynamicPage == 0u)
    {
        return;
    }

    const uint atlasPageX = groupId.x % VSM_CLEAR_PHYSICAL_ATLAS_PAGES_WIDE;
    const uint atlasPageY = groupId.x / VSM_CLEAR_PHYSICAL_ATLAS_PAGES_WIDE;
    const uint2 atlasBasePixel = uint2(
        atlasPageX * kVsmPhysicalPageSize,
        atlasPageY * kVsmPhysicalPageSize);

    for (uint localY = groupThreadId.y; localY < kVsmPhysicalPageSize; localY += 8u)
    {
        for (uint localX = groupThreadId.x; localX < kVsmPhysicalPageSize; localX += 8u)
        {
            const uint2 atlasPixel = atlasBasePixel + uint2(localX, localY);
            if (gVsmShouldClearPage != 0u)
            {
                staticPages[atlasPixel] = kVsmClearedDepth;
            }
            if (gVsmShouldClearDynamicPage != 0u)
            {
                uint dynamicDepthBits = kVsmClearedDepth;
                if (gVsmInitializeDynamicFromStatic != 0u)
                {
                    StructuredBuffer<VsmClipmapInfo> clipmapInfos =
                        ResourceDescriptorHeap[
                            VSM_CLEAR_CLIPMAP_INFO_DESCRIPTOR_INDEX];
                    dynamicDepthBits =
                        VsmRebaseCachedDepthToCurrentPageSpace(
                            staticPages[atlasPixel],
                            clipmapInfos[gVsmDynamicClipmapIndex],
                            gVsmCachedViewTranslationZ,
                            gVsmCurrentViewTranslationZ);
                }
                dynamicPages[atlasPixel] = dynamicDepthBits;
            }
        }
    }
}

[shader("compute")]
[numthreads(8, 8, 1)]
void VsmComposePhysicalPagesCSMain(
    uint3 groupId : SV_GroupID,
    uint3 groupThreadId : SV_GroupThreadID)
{
    if (groupId.x >= VSM_COMPOSE_PHYSICAL_PAGE_COUNT)
    {
        return;
    }

    Texture2D<uint> staticPages =
        ResourceDescriptorHeap[VSM_COMPOSE_STATIC_PAGES_DESCRIPTOR_INDEX];
    RWTexture2D<uint> dynamicPages =
        ResourceDescriptorHeap[VSM_COMPOSE_DYNAMIC_PAGES_DESCRIPTOR_INDEX];
    Texture2DArray<uint> pageTable =
        ResourceDescriptorHeap[VSM_COMPOSE_PAGE_TABLE_DESCRIPTOR_INDEX];
    StructuredBuffer<VsmPhysicalPageInfo> pageMetadata =
        ResourceDescriptorHeap[VSM_COMPOSE_PAGE_METADATA_DESCRIPTOR_INDEX];
    RWStructuredBuffer<VsmStats> statsBuffer =
        ResourceDescriptorHeap[VSM_COMPOSE_STATS_DESCRIPTOR_INDEX];

    if (groupThreadId.x == 0u && groupThreadId.y == 0u)
    {
        gVsmShouldComposePage = 0u;
        const uint physicalPageIndex = groupId.x;
        const uint4 meta = pageMetadata[physicalPageIndex].meta;
        if ((meta.z & kVsmPhysicalPageResidentFlag) != 0u &&
            meta.w < kVsmMaxSliceCount &&
            meta.x < VSM_COMPOSE_PAGE_TABLE_RESOLUTION *
                VSM_COMPOSE_PAGE_TABLE_RESOLUTION)
        {
            const uint2 ownerCoords = uint2(
                meta.x % VSM_COMPOSE_PAGE_TABLE_RESOLUTION,
                meta.x / VSM_COMPOSE_PAGE_TABLE_RESOLUTION);
            const uint ownerEntry = pageTable.Load(int4(ownerCoords, meta.w, 0));
            const bool compositeActive =
                VsmPageEntryIsDynamicActive(ownerEntry) &&
                (ownerEntry & kVsmContentValidMask) != 0u &&
                (ownerEntry & kVsmPhysicalPageIndexMask) ==
                    physicalPageIndex;
            gVsmShouldComposePage =
                compositeActive &&
                (ownerEntry & kVsmRerenderedThisFrameMask) != 0u
                    ? 1u
                    : 0u;
            if (gVsmShouldComposePage != 0u)
            {
                InterlockedAdd(statsBuffer[0].composedPageCount, 1u);
            }
        }
    }
    GroupMemoryBarrierWithGroupSync();
    if (gVsmShouldComposePage == 0u)
    {
        return;
    }

    const uint atlasPageX =
        groupId.x % VSM_COMPOSE_PHYSICAL_ATLAS_PAGES_WIDE;
    const uint atlasPageY =
        groupId.x / VSM_COMPOSE_PHYSICAL_ATLAS_PAGES_WIDE;
    const uint2 atlasBasePixel = uint2(
        atlasPageX * kVsmPhysicalPageSize,
        atlasPageY * kVsmPhysicalPageSize);
    for (uint localY = groupThreadId.y;
         localY < kVsmPhysicalPageSize; localY += 8u)
    {
        for (uint localX = groupThreadId.x;
             localX < kVsmPhysicalPageSize; localX += 8u)
        {
            const uint2 atlasPixel =
                atlasBasePixel + uint2(localX, localY);
            dynamicPages[atlasPixel] =
                min(dynamicPages[atlasPixel], staticPages.Load(int3(atlasPixel, 0)));
        }
    }
}

[shader("compute")]
[numthreads(8, 8, 1)]
void VsmFreeWrappedPagesCSMain(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    if (dispatchThreadId.z >= VSM_FREE_WRAPPED_CLIPMAP_COUNT ||
        dispatchThreadId.x >= VSM_FREE_WRAPPED_PAGE_TABLE_RESOLUTION ||
        dispatchThreadId.y >= VSM_FREE_WRAPPED_PAGE_TABLE_RESOLUTION)
    {
        return;
    }

    StructuredBuffer<VsmClipmapInfo> clipmapInfos =
        ResourceDescriptorHeap[VSM_FREE_WRAPPED_CLIPMAP_INFO_DESCRIPTOR_INDEX];
    RWTexture2DArray<uint> pageTable =
        ResourceDescriptorHeap[VSM_FREE_WRAPPED_PAGE_TABLE_DESCRIPTOR_INDEX];
    RWStructuredBuffer<VsmPhysicalPageInfo> pageMetadata =
        ResourceDescriptorHeap[VSM_FREE_WRAPPED_PAGE_METADATA_DESCRIPTOR_INDEX];
    RWStructuredBuffer<VsmStats> statsBuffer =
        ResourceDescriptorHeap[VSM_FREE_WRAPPED_STATS_DESCRIPTOR_INDEX];

    const VsmClipmapInfo clipmapInfo = clipmapInfos[dispatchThreadId.z];
    if (!VsmClipmapIsValid(clipmapInfo))
    {
        return;
    }

    const uint2 logicalPageCoords = dispatchThreadId.xy;
    if (!VsmShouldClearWrappedPage(
            int2(logicalPageCoords),
            clipmapInfo.clearOffsetX,
            clipmapInfo.clearOffsetY,
            VSM_FREE_WRAPPED_PAGE_TABLE_RESOLUTION))
    {
        return;
    }

    VsmStatsIncrementSetupWrappedClear(statsBuffer, dispatchThreadId.z);

    const uint2 wrappedPageCoords = VsmWrappedPageCoords(logicalPageCoords, clipmapInfo);
    const uint3 pageCoords = uint3(wrappedPageCoords, clipmapInfo.pageTableLayer);
    const uint pageEntry = pageTable[pageCoords];
    if ((pageEntry & kVsmAllocatedMask) != 0u)
    {
        const uint physicalPageIndex = pageEntry & kVsmPhysicalPageIndexMask;
        if (physicalPageIndex < VSM_FREE_WRAPPED_PHYSICAL_PAGE_COUNT)
        {
            const uint allocationGeneration =
                VsmPhysicalPageAllocationGeneration(pageMetadata[physicalPageIndex].meta.z);
            pageMetadata[physicalPageIndex].meta = uint4(
                0u,
                0u,
                VsmPhysicalPageMetadataFlags(allocationGeneration, false),
                0u);
        }
    }

    pageTable[pageCoords] = 0u;
}

[shader("compute")]
[numthreads(8, 8, 1)]
void VsmSetupCSMain(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    if (dispatchThreadId.z >= VSM_SETUP_CLIPMAP_COUNT ||
        dispatchThreadId.x >= VSM_SETUP_PAGE_TABLE_RESOLUTION ||
        dispatchThreadId.y >= VSM_SETUP_PAGE_TABLE_RESOLUTION)
    {
        return;
    }

    RWTexture2DArray<uint> pageTable = ResourceDescriptorHeap[VSM_SETUP_PAGE_TABLE_DESCRIPTOR_INDEX];
    RWStructuredBuffer<VsmPhysicalPageInfo> pageMetadata = ResourceDescriptorHeap[VSM_SETUP_PAGE_METADATA_DESCRIPTOR_INDEX];
    RWStructuredBuffer<uint> allocationCount = ResourceDescriptorHeap[VSM_SETUP_ALLOCATION_COUNT_DESCRIPTOR_INDEX];
    RWStructuredBuffer<uint> dirtyFlags = ResourceDescriptorHeap[VSM_SETUP_DIRTY_FLAGS_DESCRIPTOR_INDEX];
    RWStructuredBuffer<VsmStats> statsBuffer = ResourceDescriptorHeap[VSM_SETUP_STATS_DESCRIPTOR_INDEX];
    RWStructuredBuffer<VsmClipmapInfo> clipmapInfos = ResourceDescriptorHeap[VSM_SETUP_CLIPMAP_INFO_DESCRIPTOR_INDEX];
    RWStructuredBuffer<uint> fallbackCandidateCount =
        ResourceDescriptorHeap[VSM_SETUP_FALLBACK_CANDIDATE_COUNT_DESCRIPTOR_INDEX];

    const uint existingPageEntry = pageTable[dispatchThreadId];

    const bool invalidateClipmap =
        (clipmapInfos[dispatchThreadId.z].flags & kVsmClipmapInvalidateFlag) != 0u;
    if (VSM_SETUP_RESET_RESOURCES != 0u || invalidateClipmap)
    {
        pageTable[dispatchThreadId] = 0u;
    }
    else
    {
        const bool staleDirtyPage =
            (existingPageEntry & kVsmDirtyMask) != 0u &&
            (((existingPageEntry & kVsmAllocatedMask) == 0u) ||
                (existingPageEntry & kVsmAdmittedThisFrameMask) != 0u) &&
            (existingPageEntry & kVsmRerenderedThisFrameMask) == 0u;
        if (staleDirtyPage)
        {
            uint updatedPageEntry = existingPageEntry & ~(
                kVsmVisitedMask |
                kVsmRerenderedThisFrameMask |
                kVsmAdmittedThisFrameMask);

            if ((existingPageEntry & kVsmAllocatedMask) != 0u)
            {
                // The physical page was cleared but never rewritten. Keep the page
                // dirty so a later mark can rerender it, and drop ContentValid so
                // shadow lookups cannot treat cleared depth as usable data.
                updatedPageEntry &= ~kVsmContentValidMask;
            }
            else
            {
                // Unallocated dirty pages were requested but never assigned a
                // physical page. Clear Dirty so a future mark pass can enqueue a
                // fresh allocation request once depth becomes valid again.
                updatedPageEntry &= ~kVsmDirtyMask;
            }

            pageTable[dispatchThreadId] = updatedPageEntry;
            VsmStatsIncrementSetupStaleDirtyClear(statsBuffer, dispatchThreadId.z);
            if ((existingPageEntry & kVsmContentValidMask) == 0u)
            {
                VsmStatsIncrementClearedUnwrittenDirty(statsBuffer, dispatchThreadId.z);
            }
        }
        else if ((existingPageEntry & (
                kVsmVisitedMask |
                kVsmRerenderedThisFrameMask |
                kVsmAdmittedThisFrameMask)) != 0u)
        {
            pageTable[dispatchThreadId] =
                existingPageEntry & ~(
                    kVsmVisitedMask |
                    kVsmRerenderedThisFrameMask |
                    kVsmAdmittedThisFrameMask);
        }
    }

    if (dispatchThreadId.z != 0u)
    {
        return;
    }

    const uint linearIndex = dispatchThreadId.y * VSM_SETUP_PAGE_TABLE_RESOLUTION + dispatchThreadId.x;
    if (linearIndex == 0u)
    {
        const VsmStats previousStats = statsBuffer[0];
        const float baseDirectionalLodBias = clipmapInfos[0].directionalLodBias;
        const float currentAllocationPercentage = VsmAllocationPercentage(
            previousStats,
            VSM_SETUP_PHYSICAL_PAGE_COUNT);
        const float previousSmoothedPressureLodBias = VSM_SETUP_RESET_RESOURCES != 0u
            ? 0.0f
            : previousStats.smoothedPressureLodBias;
        const float pressureLodBias = VSM_SETUP_AUTO_BIAS_ENABLED != 0u
            ? VsmPressureFeedbackLodBias(
                VsmBiasableAllocationPercentage(previousStats, VSM_SETUP_PHYSICAL_PAGE_COUNT),
                asfloat(VSM_SETUP_AUTO_BIAS_SCALE_AS_UINT))
            : 0.0f;
        // The load was measured with the previous bias, so what is still missing goes on top of it.
        const float targetPressureLodBias = pressureLodBias > 0.0f
            ? min(previousSmoothedPressureLodBias + pressureLodBias, 8.0f)
            : 0.0f;
        const uint previousFramesSinceOverBudget = VSM_SETUP_RESET_RESOURCES != 0u
            ? 0u
            : previousStats.framesSinceOverBudget;
        const bool recoverySafe =
            currentAllocationPercentage <= 0.5f &&
            previousStats.markRequestOverflowCount == 0u;
        const uint framesSinceOverBudget = recoverySafe
            ? min(previousFramesSinceOverBudget + 1u, 0xFFFFFFFFu)
            : 0u;
        const float smoothedPressureLodBias = VSM_SETUP_AUTO_BIAS_ENABLED != 0u
            ? VsmSmoothPressureLodBias(
                previousSmoothedPressureLodBias,
                targetPressureLodBias,
                currentAllocationPercentage,
                previousStats.markRequestOverflowCount,
                framesSinceOverBudget)
            : 0.0f;
        const float effectiveDirectionalLodBias = baseDirectionalLodBias + smoothedPressureLodBias;

        // The sun's clips only: local faces' slices have no mark data and their own bias.
        const uint directionalClipCount = min(VSM_SETUP_CLIPMAP_COUNT, kVsmClipmapCount);
        [unroll]
        for (uint clipmapIndex = 0u; clipmapIndex < kVsmClipmapCount; ++clipmapIndex)
        {
            if (clipmapIndex >= directionalClipCount)
            {
                break;
            }
            VsmClipmapInfo clipmapInfo = clipmapInfos[clipmapIndex];
            clipmapInfo.directionalLodBias = effectiveDirectionalLodBias;
            clipmapInfos[clipmapIndex] = clipmapInfo;

        }

        statsBuffer[0] = (VsmStats)0;
        if (VSM_SETUP_RESET_RESOURCES == 0u)
        {
            statsBuffer[0].cumulativeUpgradePageAdmittedCount =
                previousStats.cumulativeUpgradePageAdmittedCount;
            statsBuffer[0].cumulativeUpgradePageRenderedCount =
                previousStats.cumulativeUpgradePageRenderedCount;
            statsBuffer[0].cumulativeUpgradeInvalidationInputCount =
                previousStats.cumulativeUpgradeInvalidationInputCount;
            statsBuffer[0].cumulativeUpgradeInvalidationAllocatedPageTouchCount =
                previousStats.cumulativeUpgradeInvalidationAllocatedPageTouchCount;
            statsBuffer[0].cumulativeUpgradeCandidateAppendOverflowCount =
                previousStats.cumulativeUpgradeCandidateAppendOverflowCount;
            statsBuffer[0].cumulativeUpgradeQueueOverflowCount =
                previousStats.cumulativeUpgradeQueueOverflowCount;
        }
        if (VSM_SETUP_RESET_RESOURCES != 0u)
        {
            statsBuffer[0].setupResetApplied = 1u;
        }
        statsBuffer[0].setupResetForced = VSM_SETUP_RESET_REASON_FORCED;
        statsBuffer[0].setupResetNoPreviousState = VSM_SETUP_RESET_REASON_NO_PREVIOUS_STATE;
        statsBuffer[0].setupResetStructureMismatch = VSM_SETUP_RESET_REASON_STRUCTURE_MISMATCH;
        statsBuffer[0].setupResetLightDirectionChanged = VSM_SETUP_RESET_REASON_LIGHT_DIRECTION_CHANGED;
        statsBuffer[0].currentAllocationPercentage = currentAllocationPercentage;
        statsBuffer[0].targetPressureLodBias = targetPressureLodBias;
        statsBuffer[0].smoothedPressureLodBias = smoothedPressureLodBias;
        statsBuffer[0].framesSinceOverBudget = framesSinceOverBudget;
        statsBuffer[0].effectiveDirectionalLodBias = effectiveDirectionalLodBias;
    }
    if (linearIndex < VSM_SETUP_PHYSICAL_PAGE_COUNT)
    {
        const uint4 existingMeta = pageMetadata[linearIndex].meta;
        const bool invalidateOwnerClipmap =
            (existingMeta.z & kVsmPhysicalPageResidentFlag) != 0u &&
            existingMeta.w < VSM_SETUP_CLIPMAP_COUNT &&
            (clipmapInfos[existingMeta.w].flags & kVsmClipmapInvalidateFlag) != 0u;
        if (VSM_SETUP_RESET_RESOURCES != 0u || invalidateOwnerClipmap)
        {
            pageMetadata[linearIndex].meta = uint4(0u, 0u, 0u, 0u);
        }
        else
        {
            const uint4 meta = pageMetadata[linearIndex].meta;
            if ((meta.z & kVsmPhysicalPageResidentFlag) != 0u &&
                meta.w < VSM_SETUP_CLIPMAP_COUNT)
            {
                const VsmClipmapInfo ownerClipmapInfo = clipmapInfos[meta.w];
                const uint ownerVirtualAddress = meta.x;
                const uint2 ownerWrappedPageCoords = uint2(
                    ownerVirtualAddress % VSM_SETUP_PAGE_TABLE_RESOLUTION,
                    ownerVirtualAddress / VSM_SETUP_PAGE_TABLE_RESOLUTION);
                const uint2 ownerLogicalPageCoords = VsmUnwrappedPageCoords(
                    ownerWrappedPageCoords,
                    ownerClipmapInfo);
                if (VSM_SETUP_FEEDBACK_RECOVERY_REFRESH != 0u)
                {
                    uint ignored = 0u;
                    InterlockedOr(
                        pageTable[uint3(ownerWrappedPageCoords, meta.w)],
                        kVsmDirtyMask,
                        ignored);
                }
                if (VsmShouldClearWrappedPage(
                        int2(ownerLogicalPageCoords),
                        ownerClipmapInfo.clearOffsetX,
                        ownerClipmapInfo.clearOffsetY,
                        VSM_SETUP_PAGE_TABLE_RESOLUTION))
                {
                    const uint allocationGeneration =
                        VsmPhysicalPageAllocationGeneration(meta.z);
                    pageMetadata[linearIndex].meta = uint4(
                        0u,
                        0u,
                        VsmPhysicalPageMetadataFlags(allocationGeneration, false),
                        0u);
                }
            }
        }
    }

    if (linearIndex < VSM_SETUP_DIRTY_WORD_COUNT)
    {
        dirtyFlags[linearIndex] = 0u;
    }

    if (linearIndex == 0u)
    {
        allocationCount[0] = 0u;
        // Every frame, not with a reset alone: a new graph has a new buffer, and it continues the cache without a reset.
        fallbackCandidateCount[0] = 0u;
    }
}

[shader("compute")]
[numthreads(64, 1, 1)]
void VsmClearPredictedPageDedupStateCSMain(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    RWStructuredBuffer<uint64_t> scratchBitset =
        ResourceDescriptorHeap[VSM_DEDUPLICATE_SCRATCH_BITSET_DESCRIPTOR_INDEX];
    const uint wordIndex = dispatchThreadId.x;
    if (wordIndex < kVsmFallbackDependencyHashCapacity)
    {
        scratchBitset[wordIndex] = 0xFFFFFFFFFFFFFFFFull;
    }
    if (wordIndex == 0u)
    {
        RWStructuredBuffer<uint> outputPageCount =
            ResourceDescriptorHeap[VSM_DEDUPLICATE_OUTPUT_PAGE_COUNT_DESCRIPTOR_INDEX];
        outputPageCount[0] = 0u;
    }
}

[shader("compute")]
[numthreads(64, 1, 1)]
void VsmDeduplicatePredictedPagesCSMain(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    StructuredBuffer<VsmPredictedRawPage> rawPages =
        ResourceDescriptorHeap[VSM_DEDUPLICATE_RAW_PAGES_DESCRIPTOR_INDEX];
    StructuredBuffer<uint> rawPageCountBuffer =
        ResourceDescriptorHeap[VSM_DEDUPLICATE_RAW_PAGE_COUNT_DESCRIPTOR_INDEX];
    RWStructuredBuffer<uint64_t> scratchBitset =
        ResourceDescriptorHeap[VSM_DEDUPLICATE_SCRATCH_BITSET_DESCRIPTOR_INDEX];
    RWStructuredBuffer<VsmPredictedPage> outputPages =
        ResourceDescriptorHeap[VSM_DEDUPLICATE_OUTPUT_PAGES_DESCRIPTOR_INDEX];
    RWStructuredBuffer<uint> outputPageCount =
        ResourceDescriptorHeap[VSM_DEDUPLICATE_OUTPUT_PAGE_COUNT_DESCRIPTOR_INDEX];
    RWStructuredBuffer<VsmStats> statsBuffer =
        ResourceDescriptorHeap[VSM_DEDUPLICATE_STATS_DESCRIPTOR_INDEX];
    RWTexture2DArray<uint> pageTable =
        ResourceDescriptorHeap[VSM_DEDUPLICATE_PAGE_TABLE_DESCRIPTOR_INDEX];
    RWStructuredBuffer<VsmPhysicalPageInfo> pageMetadata =
        ResourceDescriptorHeap[VSM_DEDUPLICATE_PAGE_METADATA_DESCRIPTOR_INDEX];
    RWStructuredBuffer<uint> dirtyFlags =
        ResourceDescriptorHeap[VSM_DEDUPLICATE_DIRTY_FLAGS_DESCRIPTOR_INDEX];

    const uint reportedRawPageCount = rawPageCountBuffer[0];
    const uint rawPageCount = reportedRawPageCount < kVsmPredictiveRawPageCapacity
        ? reportedRawPageCount : kVsmPredictiveRawPageCapacity;
    const uint rawPageIndex = dispatchThreadId.x;
    if (rawPageIndex >= rawPageCount)
    {
        return;
    }

    const VsmPredictedRawPage rawPage = rawPages[rawPageIndex];
    const uint rawPhysicalPageIndex =
        VsmPredictedPhysicalPageIndex(rawPage);
    if (VsmPredictedClipmapIndex(rawPage) >=
            kVsmMaxSliceCount ||
        VsmPredictedVirtualAddress(rawPage) >=
            kVsmPredictedPageEntriesPerClipmap)
    {
        return;
    }

    const uint64_t dependencyKey =
        (uint64_t(rawPage.dependencyKey) << 32u) |
        uint64_t(rawPhysicalPageIndex);
    // Collisions are resolved against the full 64-bit key, so the slot hash
    // only needs good avalanche behavior.  Mix the two dense 32-bit fields in
    // native integer arithmetic instead of emulating two 64-bit multiplies.
    uint mixedDependencyKey =
        rawPage.dependencyKey * 0x9E3779B9u +
        rawPhysicalPageIndex * 0x85EBCA6Bu;
    mixedDependencyKey ^= mixedDependencyKey >> 16u;
    mixedDependencyKey *= 0x7FEB352Du;
    mixedDependencyKey ^= mixedDependencyKey >> 15u;
    mixedDependencyKey *= 0x846CA68Bu;
    mixedDependencyKey ^= mixedDependencyKey >> 16u;
    uint hashSlot = mixedDependencyKey &
        (kVsmFallbackDependencyHashCapacity - 1u);
    bool inserted = false;
    [loop]
    for (uint probe = 0u; probe < 64u; ++probe)
    {
        uint64_t previousKey = 0u;
        InterlockedCompareExchange(
            scratchBitset[hashSlot],
            0xFFFFFFFFFFFFFFFFull,
            dependencyKey,
            previousKey);
        if (previousKey == 0xFFFFFFFFFFFFFFFFull)
        {
            inserted = true;
            break;
        }
        if (previousKey == dependencyKey)
        {
            return;
        }
        hashSlot = (hashSlot + 1u) &
            (kVsmFallbackDependencyHashCapacity - 1u);
    }
    if (!inserted)
    {
        InterlockedAdd(statsBuffer[0].readyUpgradePageOverflowCount, 1u);
        VsmQueueFallbackDependencyRetry(
            rawPage,
            pageTable,
            pageMetadata,
            dirtyFlags,
            statsBuffer);
        return;
    }

    uint outputPageIndex = 0u;
    InterlockedAdd(outputPageCount[0], 1u, outputPageIndex);
    if (outputPageIndex >= kVsmPredictedPageListCapacity)
    {
        InterlockedAdd(statsBuffer[0].readyUpgradePageOverflowCount, 1u);
        InterlockedAdd(statsBuffer[0].cumulativeUpgradeQueueOverflowCount, 1u);
        VsmQueueFallbackDependencyRetry(
            rawPage,
            pageTable,
            pageMetadata,
            dirtyFlags,
            statsBuffer);
        return;
    }

    VsmPredictedPage outputPage;
    outputPage.dependencyKey = rawPage.dependencyKey;
    outputPage.physicalClipmapVirtualLow =
        rawPage.physicalClipmapVirtualLow;
    outputPage.virtualHighAndInstance = rawPage.virtualHighAndInstance;
    outputPage.allocationGeneration = rawPage.allocationGeneration;
    outputPage.contentGeneration = rawPage.contentGeneration;
    outputPages[outputPageIndex] = outputPage;
    InterlockedAdd(statsBuffer[0].readyUpgradePageCount, 1u);
}

[shader("compute")]
[numthreads(64, 1, 1)]
void VsmStampRenderedPageGenerationsCSMain(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    RWTexture2DArray<uint> pageTable =
        ResourceDescriptorHeap[VSM_EXPAND_PREDICTED_PAGES_PAGE_TABLE_DESCRIPTOR_INDEX];
    RWStructuredBuffer<VsmPhysicalPageInfo> pageMetadata =
        ResourceDescriptorHeap[VSM_EXPAND_PREDICTED_PAGES_PAGE_METADATA_DESCRIPTOR_INDEX];
    ConstantBuffer<VsmFrameInfo> vsmFrame = VsmFrameBuffer();

    const uint physicalPageIndex = dispatchThreadId.x;
    if (physicalPageIndex == 0u)
    {
        RWStructuredBuffer<uint> rawPageCount =
            ResourceDescriptorHeap[VSM_EXPAND_PREDICTED_PAGES_RAW_PAGE_COUNT_DESCRIPTOR_INDEX];
        rawPageCount[0] = 0u;
    }
    if (physicalPageIndex >= VSM_EXPAND_PREDICTED_PAGES_PHYSICAL_PAGE_COUNT)
    {
        return;
    }

    uint4 meta = pageMetadata[physicalPageIndex].meta;
    if ((meta.z & kVsmPhysicalPageResidentFlag) == 0u ||
        meta.w >= VSM_EXPAND_PREDICTED_PAGES_CLIPMAP_COUNT)
    {
        return;
    }

    const uint resolution = kVsmMaxPageTableResolution;
    const uint2 wrappedPageCoords = uint2(meta.x % resolution, meta.x / resolution);
    uint pageEntry = pageTable[uint3(wrappedPageCoords, meta.w)];

    // A page is rendered when the frame rasterized every caster that could reach it, not when one wrote a texel: a
    // page that casters' bounds reach but none of their triangles do (sky past a roof, beyond a light's range) would
    // otherwise be admitted and rasterized every frame. Completed here, before this pass's fallback-dependency capture,
    // so an empty page rendered while a coarser group stood in for a finer one is rerendered when the finer one
    // arrives, as a written page is.
    // A page with depth from some casters is shown as it is, but in a frame that could not rasterize every caster it is
    // rendered again: another caster may be missing from it (a floor's geometry loaded before that of the objects on it).
    if ((pageEntry & (kVsmAllocatedMask | kVsmAdmittedThisFrameMask)) ==
            (kVsmAllocatedMask | kVsmAdmittedThisFrameMask) &&
        (pageEntry & kVsmPhysicalPageIndexMask) == physicalPageIndex)
    {
        RWStructuredBuffer<VsmStats> completionStats =
            ResourceDescriptorHeap[VSM_EXPAND_PREDICTED_PAGES_STATS_DESCRIPTOR_INDEX];
        const bool written = (pageEntry & kVsmRerenderedThisFrameMask) != 0u;
        const bool complete = VsmFrameShadowWorkComplete(completionStats[0]);
        if (written && !complete)
        {
            RWStructuredBuffer<uint> dirtyFlags =
                ResourceDescriptorHeap[VSM_EXPAND_PREDICTED_PAGES_DIRTY_FLAGS_DESCRIPTOR_INDEX];
            InterlockedOr(dirtyFlags[physicalPageIndex >> 5u], 1u << (physicalPageIndex & 31u));
        }
        if (!written && complete)
        {
            pageEntry |= kVsmContentValidMask | kVsmRerenderedThisFrameMask;
            pageTable[uint3(wrappedPageCoords, meta.w)] = pageEntry;
            InterlockedAdd(completionStats[0].emptyAdmittedCompletedCount, 1u);
        }
    }

    if ((pageEntry & (kVsmAllocatedMask |
            kVsmContentValidMask |
            kVsmRerenderedThisFrameMask)) !=
        (kVsmAllocatedMask |
            kVsmContentValidMask |
            kVsmRerenderedThisFrameMask) ||
        (pageEntry & kVsmPhysicalPageIndexMask) != physicalPageIndex)
    {
        return;
    }

    const uint expectedClearEpoch =
        kVsmClearEpochPendingMask |
        (vsmFrame.frameIndex &
            ~kVsmClearEpochPendingMask);
    if (meta.y != expectedClearEpoch)
    {
        pageTable[uint3(wrappedPageCoords, meta.w)] =
            (pageEntry | kVsmDirtyMask) &
            ~(kVsmContentValidMask |
                kVsmRerenderedThisFrameMask);
        RWStructuredBuffer<VsmStats> statsBuffer =
            ResourceDescriptorHeap[VSM_EXPAND_PREDICTED_PAGES_STATS_DESCRIPTOR_INDEX];
        InterlockedAdd(
            statsBuffer[0].renderedWithoutMatchingClearCount,
            1u);
        return;
    }

    meta.y = vsmFrame.frameIndex;
    pageMetadata[physicalPageIndex].meta = meta;

    StructuredBuffer<VsmClipmapInfo> clipmapInfos =
        ResourceDescriptorHeap[
            VSM_EXPAND_PREDICTED_PAGES_CLIPMAP_INFO_DESCRIPTOR_INDEX];
    const VsmClipmapInfo clipmapInfo =
        clipmapInfos[meta.w];
    StructuredBuffer<VsmSliceCamera> sliceCameras =
        ResourceDescriptorHeap[ResourceDescriptorIndex(Vsm::SliceCameras)];
    const uint2 logicalPageCoords =
        VsmUnwrappedPageCoords(
            wrappedPageCoords,
            clipmapInfo);
    const uint pageTag =
        VsmPackAbsolutePageTag(
            logicalPageCoords,
            clipmapInfo.unwrappedPageOffsetX,
            clipmapInfo.unwrappedPageOffsetY);
    RWStructuredBuffer<VsmPhysicalPageInfo> physicalPageInfo =
        ResourceDescriptorHeap[
            VSM_EXPAND_PREDICTED_PAGES_PAGE_METADATA_DESCRIPTOR_INDEX];
    physicalPageInfo[physicalPageIndex].view =
        float4(sliceCameras[meta.w].view[3].xyz, asfloat(pageTag));
}

[shader("compute")]
[numthreads(64, 1, 1)]
void VsmExpandPredictedPagesCSMain(
    uint3 groupId : SV_GroupID,
    uint groupThreadId : SV_GroupIndex)
{
    RWStructuredBuffer<VsmPredictiveInvalidationCandidate> candidates =
        ResourceDescriptorHeap[VSM_EXPAND_PREDICTED_PAGES_CANDIDATES_DESCRIPTOR_INDEX];
    RWStructuredBuffer<uint> candidateCountBuffer =
        ResourceDescriptorHeap[VSM_EXPAND_PREDICTED_PAGES_CANDIDATE_COUNT_DESCRIPTOR_INDEX];
    RWStructuredBuffer<VsmPredictedRawPage> rawPages =
        ResourceDescriptorHeap[VSM_EXPAND_PREDICTED_PAGES_RAW_PAGES_DESCRIPTOR_INDEX];
    RWStructuredBuffer<uint> rawPageCount =
        ResourceDescriptorHeap[VSM_EXPAND_PREDICTED_PAGES_RAW_PAGE_COUNT_DESCRIPTOR_INDEX];
    StructuredBuffer<VsmClipmapInfo> clipmapInfos =
        ResourceDescriptorHeap[VSM_EXPAND_PREDICTED_PAGES_CLIPMAP_INFO_DESCRIPTOR_INDEX];
    RWStructuredBuffer<uint> scratchBitset =
        ResourceDescriptorHeap[VSM_EXPAND_PREDICTED_PAGES_SCRATCH_BITSET_DESCRIPTOR_INDEX];
    RWStructuredBuffer<VsmStats> statsBuffer =
        ResourceDescriptorHeap[VSM_EXPAND_PREDICTED_PAGES_STATS_DESCRIPTOR_INDEX];
    RWTexture2DArray<uint> pageTable =
        ResourceDescriptorHeap[VSM_EXPAND_PREDICTED_PAGES_PAGE_TABLE_DESCRIPTOR_INDEX];
    RWStructuredBuffer<VsmPhysicalPageInfo> pageMetadata =
        ResourceDescriptorHeap[VSM_EXPAND_PREDICTED_PAGES_PAGE_METADATA_DESCRIPTOR_INDEX];
    StructuredBuffer<VsmSliceCamera> shadowCameras =
        ResourceDescriptorHeap[ResourceDescriptorIndex(Vsm::SliceCameras)];
    (void)scratchBitset;

    const uint candidateCount = min(
        candidateCountBuffer[0],
        kVsmPredictiveCandidateCapacity);
    const uint dispatchGroupCount = min(
        candidateCount,
        (kVsmPredictiveCandidateCapacity + 63u) / 64u);

    for (uint candidateIndex = groupId.x;
         candidateIndex < candidateCount;
         candidateIndex += dispatchGroupCount)
    {
        if (groupThreadId == 0u)
        {
            gVsmExpansionValid = 0u;
            const VsmPredictiveInvalidationCandidate candidate =
                candidates[candidateIndex];
            const uint clipmapIndex = VsmCandidateSlice(candidate.shadowClipmapIndex);
            if (clipmapIndex < kVsmMaxSliceCount)
            {
                const VsmClipmapInfo clipmapInfo =
                    clipmapInfos[clipmapIndex];
                float2 uvMin;
                float2 uvMax;
                if (VsmClipmapIsLocal(clipmapInfo))
                {
                    if (VsmClipmapIsValid(clipmapInfo) &&
                        VsmProjectSphereToLocalFaceUvBounds(
                            candidate.worldCenterAndRadius.xyz,
                            candidate.worldCenterAndRadius.w,
                            shadowCameras[clipmapIndex],
                            uvMin,
                            uvMax))
                    {
                        gVsmExpansionCandidate = candidate;
                        gVsmExpansionLocalUv = float4(saturate(uvMin), saturate(uvMax));
                        gVsmExpansionValid = 2u;
                    }
                }
                else if (VsmClipmapIsValid(clipmapInfo) &&
                    VsmProjectSphereToShadowUvBounds(
                        candidate.worldCenterAndRadius.xyz,
                        candidate.worldCenterAndRadius.w,
                        shadowCameras[clipmapIndex],
                        uvMin,
                        uvMax))
                {
                    const uint2 logicalPageMin =
                        VsmVirtualPageCoordsFromUv(
                            uvMin,
                            clipmapInfo);
                    const uint2 logicalPageMax =
                        VsmVirtualPageCoordsFromUv(
                            uvMax,
                            clipmapInfo);
                    gVsmExpansionCandidate = candidate;
                    gVsmExpansionClipmapInfo = clipmapInfo;
                    gVsmExpansionPageMin =
                        VsmWrappedPageCoords(
                            logicalPageMin,
                            clipmapInfo);
                    gVsmExpansionPageExtent =
                        logicalPageMax - logicalPageMin + 1u;
                    gVsmExpansionValid = 1u;
                }
            }
        }
        GroupMemoryBarrierWithGroupSync();

        if (gVsmExpansionValid == 1u)
        {
            VsmExpandCandidatePageRect(
                gVsmExpansionCandidate,
                gVsmExpansionClipmapInfo,
                gVsmExpansionPageMin,
                gVsmExpansionPageExtent,
                groupThreadId,
                pageTable,
                pageMetadata,
                rawPages,
                rawPageCount);
        }
        else if (gVsmExpansionValid == 2u)
        {
            // A local light face: the group stood in for its finer ones in the mips whose threshold wants them.
            const uint firstSlice = VsmCandidateSlice(gVsmExpansionCandidate.shadowClipmapIndex);
            const uint coarsestMip = VsmCandidateCoarsestMip(gVsmExpansionCandidate.shadowClipmapIndex);
            const float4 faceUv = gVsmExpansionLocalUv;
            [loop]
            for (uint mip = 0u; mip <= coarsestMip; ++mip)
            {
                const uint pages = VsmLocalMipPagesPerAxis(mip);
                const uint2 origin = VsmLocalMipPageOrigin(mip);
                const uint2 pageMin = origin + min((uint2)(faceUv.xy * (float)pages), (pages - 1u).xx);
                const uint2 pageMax = origin + min((uint2)(faceUv.zw * (float)pages), (pages - 1u).xx);
                VsmExpandCandidatePageRect(
                    gVsmExpansionCandidate,
                    clipmapInfos[firstSlice + VsmLocalMipSliceOffset(mip)],
                    pageMin,
                    pageMax - pageMin + 1u,
                    groupThreadId,
                    pageTable,
                    pageMetadata,
                    rawPages,
                    rawPageCount);
            }
        }
        GroupMemoryBarrierWithGroupSync();
    }
}

[shader("compute")]
[numthreads(1, 1, 1)]
void VsmResetFallbackCandidateCountCSMain()
{
    RWStructuredBuffer<uint> candidateCountBuffer =
        ResourceDescriptorHeap[VSM_EXPAND_PREDICTED_PAGES_CANDIDATE_COUNT_DESCRIPTOR_INDEX];
    RWStructuredBuffer<uint> rawPageCount =
        ResourceDescriptorHeap[VSM_EXPAND_PREDICTED_PAGES_RAW_PAGE_COUNT_DESCRIPTOR_INDEX];
    RWStructuredBuffer<VsmStats> statsBuffer =
        ResourceDescriptorHeap[VSM_EXPAND_PREDICTED_PAGES_STATS_DESCRIPTOR_INDEX];
    const uint appendedCandidateCount = candidateCountBuffer[0];
    const uint emittedRawPageCount = rawPageCount[0];
    statsBuffer[0].upgradeCandidateInputCount = min(
        appendedCandidateCount,
        kVsmPredictiveCandidateCapacity);
    statsBuffer[0].upgradeCandidateAppendOverflowCount =
        appendedCandidateCount > kVsmPredictiveCandidateCapacity
        ? appendedCandidateCount - kVsmPredictiveCandidateCapacity
        : 0u;
    statsBuffer[0].upgradeRawPageCount = min(
        emittedRawPageCount,
        kVsmPredictiveRawPageCapacity);
    statsBuffer[0].upgradeRawPageOverflowCount =
        emittedRawPageCount > kVsmPredictiveRawPageCapacity
        ? emittedRawPageCount - kVsmPredictiveRawPageCapacity
        : 0u;
    statsBuffer[0].cumulativeUpgradeCandidateAppendOverflowCount +=
        statsBuffer[0].upgradeCandidateAppendOverflowCount;
    statsBuffer[0].cumulativeUpgradeQueueOverflowCount +=
        statsBuffer[0].upgradeRawPageOverflowCount;
    candidateCountBuffer[0] = 0u;
}

// Takes what the last frame's transparent receivers left in a tile (Vsm::ReceiverRequests) as a mark tile of its own, beside the one of
// the opaque depth: one tile over both would lose the depth bins' precision between them. Requests of an older frame or another grid
// have no camera to be read through and are dropped.
void VsmTakeRequestedMarkTile(uint2 tileCoord)
{
    ConstantBuffer<VsmFrameInfo> vsmFrame = VsmFrameBuffer();
    RWStructuredBuffer<uint> requests =
        ResourceDescriptorHeap[VSM_BUILD_MARK_TILES_RECEIVER_REQUESTS_DESCRIPTOR_INDEX];
    const uint requestTileIndex = VsmReceiverRequestTileIndex(tileCoord, VSM_BUILD_MARK_TILES_SCREEN_WIDTH);
    if (requestTileIndex >= kVsmReceiverRequestMaxTileCount)
    {
        return;
    }
    const uint tileWord = kVsmReceiverRequestHeaderWords + requestTileIndex * kVsmReceiverRequestTileWords;
    const uint maxDepthBits = requests[tileWord + 1u];
    if (maxDepthBits == 0u)
    {
        return;
    }
    const uint minDepthBits = kVsmFarthestDepthBits - requests[tileWord];
    const uint requestBins = requests[tileWord + 2u];
    requests[tileWord] = 0u;
    requests[tileWord + 1u] = 0u;
    requests[tileWord + 2u] = 0u;

    const uint4 header = uint4(requests[0], requests[1], requests[2], requests[3]);
    if (any(header != VsmReceiverRequestHeader(
            vsmFrame.frameIndex - 1u,
            VSM_BUILD_MARK_TILES_SCREEN_WIDTH,
            VSM_BUILD_MARK_TILES_SCREEN_HEIGHT,
            vsmFrame.primaryZNear)))
    {
        return;
    }

    // The bins of [min, max] (VsmMarkDepthBin) that touch a requested one.
    const float firstPosition = VsmReceiverRequestBinPosition(asfloat(minDepthBits), vsmFrame.primaryZNear);
    const float octaves = log2(asfloat(maxDepthBits) / asfloat(minDepthBits));
    uint depthBins = 0u;
    [loop]
    for (uint bin = 0u; bin < kVsmMarkDepthBinCount; ++bin)
    {
        // The slack covers rounding at the edges.
        const float2 edges = firstPosition +
            2.0f * octaves * float2(bin, bin + 1u) / (float)kVsmMarkDepthBinCount + float2(-1.0e-3f, 1.0e-3f);
        const uint2 touched = (uint2)clamp(edges, 0.0f, 31.0f);
        if ((requestBins & (0xFFFFFFFFu << touched.x) & (0xFFFFFFFFu >> (31u - touched.y))) != 0u)
        {
            depthBins |= 1u << bin;
        }
    }

    RWStructuredBuffer<VsmMarkTileWorkItem> tileWorkBuffer =
        ResourceDescriptorHeap[VSM_BUILD_MARK_TILES_TILE_WORK_DESCRIPTOR_INDEX];
    RWStructuredBuffer<uint> tileCountBuffer =
        ResourceDescriptorHeap[VSM_BUILD_MARK_TILES_TILE_COUNT_DESCRIPTOR_INDEX];
    uint tileIndex = 0u;
    InterlockedAdd(tileCountBuffer[0], 1u, tileIndex);
    if (tileIndex < VSM_BUILD_MARK_TILES_MAX_TILE_COUNT)
    {
        VsmMarkTileWorkItem tileWorkItem;
        tileWorkItem.tileCoordX = tileCoord.x;
        tileWorkItem.tileCoordY = tileCoord.y;
        tileWorkItem.minDepthBits = minDepthBits;
        tileWorkItem.maxDepthBits = maxDepthBits;
        tileWorkItem.depthBins = depthBins;
        tileWorkBuffer[tileIndex] = tileWorkItem;
    }
}

[shader("compute")]
[numthreads(kVsmMarkTileSize, kVsmMarkTileSize, 1)]
void VsmBuildMarkTilesCSMain(
    uint3 groupId : SV_GroupID,
    uint3 groupThreadId : SV_GroupThreadID,
    uint groupIndex : SV_GroupIndex)
{
    if (groupIndex == 0u)
    {
        gVsmMarkTileHasGeometry = 0u;
        gVsmMarkTileMinDepthBits = 0x7F7FFFFFu;
        gVsmMarkTileMaxDepthBits = 0u;
        gVsmMarkTileDepthBins = 0u;
    }
    GroupMemoryBarrierWithGroupSync();

    const uint2 pixel = groupId.xy * kVsmMarkTileSize + groupThreadId.xy;
    uint depthBits = 0x7F7FFFFFu;
    if (pixel.x < VSM_BUILD_MARK_TILES_SCREEN_WIDTH &&
        pixel.y < VSM_BUILD_MARK_TILES_SCREEN_HEIGHT)
    {
        Texture2D<float> depthTexture = VsmHostPrimaryLinearDepth();
        depthBits = asuint(depthTexture[pixel]);
        if (depthBits != 0x7F7FFFFFu)
        {
            InterlockedOr(gVsmMarkTileHasGeometry, 1u);
            InterlockedMin(gVsmMarkTileMinDepthBits, depthBits);
            InterlockedMax(gVsmMarkTileMaxDepthBits, depthBits);
        }
    }
    GroupMemoryBarrierWithGroupSync();
    if (depthBits != 0x7F7FFFFFu)
    {
        InterlockedOr(gVsmMarkTileDepthBins, 1u << VsmMarkDepthBin(
            asfloat(depthBits), asfloat(gVsmMarkTileMinDepthBits), asfloat(gVsmMarkTileMaxDepthBits)));
    }
    GroupMemoryBarrierWithGroupSync();

    if (groupIndex == 0u)
    {
        VsmTakeRequestedMarkTile(groupId.xy);
    }

    if (groupIndex == 0u && gVsmMarkTileHasGeometry != 0u)
    {
        RWStructuredBuffer<VsmMarkTileWorkItem> tileWorkBuffer =
            ResourceDescriptorHeap[VSM_BUILD_MARK_TILES_TILE_WORK_DESCRIPTOR_INDEX];
        RWStructuredBuffer<uint> tileCountBuffer =
            ResourceDescriptorHeap[VSM_BUILD_MARK_TILES_TILE_COUNT_DESCRIPTOR_INDEX];

        uint tileIndex = 0u;
        InterlockedAdd(tileCountBuffer[0], 1u, tileIndex);
        if (tileIndex < VSM_BUILD_MARK_TILES_MAX_TILE_COUNT)
        {
            VsmMarkTileWorkItem tileWorkItem;
            tileWorkItem.tileCoordX = groupId.x;
            tileWorkItem.tileCoordY = groupId.y;
            tileWorkItem.minDepthBits = gVsmMarkTileMinDepthBits;
            tileWorkItem.maxDepthBits = gVsmMarkTileMaxDepthBits;
            tileWorkItem.depthBins = gVsmMarkTileDepthBins;
            tileWorkBuffer[tileIndex] = tileWorkItem;
        }
    }
}

[shader("compute")]
[numthreads(128, 1, 1)]
void VsmMarkBlocksCSMain(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    StructuredBuffer<uint> tileCountBuffer = ResourceDescriptorHeap[VSM_MARK_BLOCKS_TILE_COUNT_DESCRIPTOR_INDEX];
    const uint tileCount = tileCountBuffer.Load(0);
    const uint tileIndex = dispatchThreadId.x;
    if (tileIndex >= tileCount)
    {
        return;
    }

    StructuredBuffer<VsmMarkTileWorkItem> tileWorkBuffer = ResourceDescriptorHeap[VSM_MARK_BLOCKS_TILE_WORK_DESCRIPTOR_INDEX];
    ConstantBuffer<VsmFrameInfo> vsmFrame = VsmFrameBuffer();
    // The sun's slice rows (the first kVsmClipmapCount) and their cameras.
    StructuredBuffer<VsmClipmapInfo> markClipmapDataBuffer = ResourceDescriptorHeap[VSM_MARK_BLOCKS_CLIPMAP_INFO_DESCRIPTOR_INDEX];
    StructuredBuffer<VsmSliceCamera> markSliceCameras = ResourceDescriptorHeap[ResourceDescriptorIndex(Vsm::SliceCameras)];
    RWStructuredBuffer<uint> markedBlockMasks = ResourceDescriptorHeap[VSM_MARK_BLOCKS_MASK_DESCRIPTOR_INDEX];
    RWStructuredBuffer<uint> markedBlockList = ResourceDescriptorHeap[VSM_MARK_BLOCKS_LIST_DESCRIPTOR_INDEX];
    RWStructuredBuffer<uint> markedBlockCountBuffer = ResourceDescriptorHeap[VSM_MARK_BLOCKS_COUNT_DESCRIPTOR_INDEX];

    const VsmMarkTileWorkItem tileWork = tileWorkBuffer[tileIndex];
    const float minDepth = asfloat(tileWork.minDepthBits);
    const float maxDepth = asfloat(tileWork.maxDepthBits);
    if (tileWork.minDepthBits == 0x7F7FFFFFu)
    {
        return;
    }

    const uint activeClipmapCount = VSM_MARK_BLOCKS_ACTIVE_CLIPMAP_COUNT;

    const float2 screenSize = float2(VSM_MARK_BLOCKS_SCREEN_WIDTH, VSM_MARK_BLOCKS_SCREEN_HEIGHT);
    const uint2 tilePixelMin = uint2(tileWork.tileCoordX, tileWork.tileCoordY) * kVsmMarkTileSize;
    const uint2 tilePixelMax = min(
        tilePixelMin + kVsmMarkTileSize,
        uint2(VSM_MARK_BLOCKS_SCREEN_WIDTH, VSM_MARK_BLOCKS_SCREEN_HEIGHT));

    const float2 tileUvMin = float2(tilePixelMin) / screenSize;
    const float2 tileUvMax = float2(tilePixelMax) / screenSize;
    const float2 tileUvCenter = 0.5f * (tileUvMin + tileUvMax);

    const VsmMainCameraInfo mainCamera =
        VsmMarkDepthCamera(vsmFrame.primary);

    VsmMarkLocalFaceBlocks(
        tileUvMin,
        tileUvMax,
        tileUvCenter,
        minDepth,
        maxDepth,
        tileWork.depthBins,
        mainCamera,
        screenSize.y,
        markedBlockMasks,
        markedBlockList,
        markedBlockCountBuffer);
    if (activeClipmapCount == 0u)
    {
        return;
    }

    // One rectangle per clip and per span of depths that hold pixels: a tile over a long stretch of ground reaches several clips,
    // and each needs the pages under its own part of the stretch, but none under the empty depths of a tile across an edge.
    const float2 sampleUvs[5] = { tileUvMin, float2(tileUvMax.x, tileUvMin.y), float2(tileUvMin.x, tileUvMax.y), tileUvMax, tileUvCenter };
    const float clip0TexelWorldSize = markClipmapDataBuffer[0].texelWorldSize;
    const float directionalLodBias = markClipmapDataBuffer[0].directionalLodBias;
    const uint binsPerSpan = VsmMarkSunBinsPerSpan(minDepth, maxDepth);
    uint nextBin = 0u;
    float spanMinDepth;
    float spanMaxDepth;
    [loop]
    while (VsmNextMarkDepthSpan(tileWork.depthBins, binsPerSpan, minDepth, maxDepth, nextBin, spanMinDepth, spanMaxDepth))
    {
        uint minClipmapIndex = activeClipmapCount - 1u;
        uint maxClipmapIndex = 0u;
        [unroll]
        for (uint rangeSample = 0u; rangeSample < 10u; ++rangeSample)
        {
            VsmAccumulateTileClipmapRange(
                sampleUvs[rangeSample % 5u],
                rangeSample < 5u ? spanMinDepth : spanMaxDepth,
                mainCamera,
                clip0TexelWorldSize,
                directionalLodBias,
                activeClipmapCount,
                minClipmapIndex,
                maxClipmapIndex);
        }

        [loop]
        for (uint clipmapIndex = minClipmapIndex; clipmapIndex <= maxClipmapIndex; ++clipmapIndex)
        {
            const VsmClipmapInfo clipmapData = markClipmapDataBuffer[clipmapIndex];
            if (!VsmClipmapIsValid(clipmapData))
            {
                continue;
            }

            float2 shadowUvMin = float2(1.0e30f, 1.0e30f);
            float2 shadowUvMax = float2(-1.0e30f, -1.0e30f);
            float minProjectedZ = 1.0e30f;
            float maxProjectedZ = -1.0e30f;
            bool hasClipmapSample = false;
            [unroll]
            for (uint boundsSample = 0u; boundsSample < 5u; ++boundsSample)
            {
                VsmAccumulateTileSpanBoundsForClipmap(
                    sampleUvs[boundsSample],
                    spanMinDepth,
                    spanMaxDepth,
                    clipmapIndex,
                    mainCamera,
                    clip0TexelWorldSize,
                    directionalLodBias,
                    activeClipmapCount,
                    markSliceCameras[clipmapIndex].viewProjection,
                    shadowUvMin,
                    shadowUvMax,
                    minProjectedZ,
                    maxProjectedZ,
                    hasClipmapSample);
            }

            if (!hasClipmapSample)
            {
                continue;
            }

            if (maxProjectedZ < 0.0f || minProjectedZ > 1.0f)
            {
                continue;
            }

            const float2 pagePaddingUv = 0.5f / max((float)kVsmMaxPageTableResolution, 1.0f);
            shadowUvMin = saturate(shadowUvMin - pagePaddingUv);
            shadowUvMax = saturate(shadowUvMax + pagePaddingUv);

            const uint2 logicalPageMin = VsmVirtualPageCoordsFromUv(shadowUvMin, clipmapData);
            const uint2 logicalPageMax = VsmVirtualPageCoordsFromUv(shadowUvMax, clipmapData);

            if (VSM_MARK_BLOCKS_RECEIVER_MASK_ENABLED != 0u)
            {
                const uint receiverSubpagesPerAxis =
                    VSM_MARK_BLOCKS_RECEIVER_MASK_ENABLED;
                const uint receiverResolution =
                    kVsmMaxPageTableResolution * receiverSubpagesPerAxis;
                uint2 receiverSubpageMin =
                    VsmReceiverSubpageCoordsFromUv(
                        shadowUvMin, kVsmMaxPageTableResolution, receiverSubpagesPerAxis);
                uint2 receiverSubpageMax =
                    VsmReceiverSubpageCoordsFromUv(
                        shadowUvMax, kVsmMaxPageTableResolution, receiverSubpagesPerAxis);
                // One-subcell conservative dilation protects thin receivers and
                // fractional-page projection boundaries.
                receiverSubpageMin = uint2(
                    receiverSubpageMin.x > 0u ? receiverSubpageMin.x - 1u : 0u,
                    receiverSubpageMin.y > 0u ? receiverSubpageMin.y - 1u : 0u);
                receiverSubpageMax = min(receiverSubpageMax + 1u, receiverResolution - 1u);
                const uint2 receiverPageMin = receiverSubpageMin / receiverSubpagesPerAxis;
                const uint2 receiverPageMax = receiverSubpageMax / receiverSubpagesPerAxis;

                [loop]
                for (uint pageY = receiverPageMin.y; pageY <= receiverPageMax.y; ++pageY)
                {
                    [loop]
                    for (uint pageX = receiverPageMin.x; pageX <= receiverPageMax.x; ++pageX)
                    {
                        const uint2 pageCoord = uint2(pageX, pageY);
                        const uint2 receiverMask = VsmReceiverMaskForPageRect(
                            receiverSubpageMin,
                            receiverSubpageMax,
                            pageCoord,
                            receiverSubpagesPerAxis);
                        if (any(receiverMask != 0u))
                        {
                            const uint maskIndex = VsmReceiverPageLinearIndex(
                                pageCoord, clipmapIndex);
                            uint ignoredPreviousMask = 0u;
                            if (receiverSubpagesPerAxis == 8u)
                            {
                                RWStructuredBuffer<uint2> receiverSubpageMasks =
                                    ResourceDescriptorHeap[
                                        VSM_MARK_BLOCKS_RECEIVER_MASK_DESCRIPTOR_INDEX];
                                InterlockedOr(receiverSubpageMasks[maskIndex].x, receiverMask.x, ignoredPreviousMask);
                                InterlockedOr(receiverSubpageMasks[maskIndex].y, receiverMask.y, ignoredPreviousMask);
                            }
                            else
                            {
                                RWStructuredBuffer<uint> receiverSubpageMasks =
                                    ResourceDescriptorHeap[
                                        VSM_MARK_BLOCKS_RECEIVER_MASK_DESCRIPTOR_INDEX];
                                InterlockedOr(receiverSubpageMasks[maskIndex], receiverMask.x, ignoredPreviousMask);
                            }
                        }
                    }
                }
            }

            const uint2 logicalBlockMin = VsmBlockCoordFromPageCoord(logicalPageMin);
            const uint2 logicalBlockMax = VsmBlockCoordFromPageCoord(logicalPageMax);

            [loop]
            for (uint blockY = logicalBlockMin.y; blockY <= logicalBlockMax.y; ++blockY)
            {
                [loop]
                for (uint blockX = logicalBlockMin.x; blockX <= logicalBlockMax.x; ++blockX)
                {
                    const uint2 blockCoord = uint2(blockX, blockY);
                    const uint2 blockOriginPage = VsmBlockOriginFromBlockCoord(blockCoord);
                    const uint activeMask = VsmBlockMaskForPageRect(
                        logicalPageMin,
                        logicalPageMax,
                        blockOriginPage);
                    if (activeMask == 0u)
                    {
                        continue;
                    }

                    const uint blockLinearIndex = VsmBlockLinearIndex(blockCoord, clipmapIndex);
                    uint previousMask = 0u;
                    InterlockedOr(markedBlockMasks[blockLinearIndex], activeMask, previousMask);
                    if (previousMask == 0u)
                    {
                        uint blockListIndex = 0u;
                        InterlockedAdd(markedBlockCountBuffer[0], 1u, blockListIndex);
                        if (blockListIndex < kVsmMaxMarkedBlockCount)
                        {
                            markedBlockList[blockListIndex] = blockLinearIndex;
                        }
                    }
                }
            }
        }
    }
}

[shader("compute")]
[numthreads(64, 1, 1)]
void VsmResolveMarkedBlocksCSMain(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    StructuredBuffer<uint> markedBlockMasks = ResourceDescriptorHeap[VSM_RESOLVE_MARKED_BLOCKS_MASK_DESCRIPTOR_INDEX];
    StructuredBuffer<uint> markedBlockList = ResourceDescriptorHeap[VSM_RESOLVE_MARKED_BLOCKS_LIST_DESCRIPTOR_INDEX];
    StructuredBuffer<uint> markedBlockCountBuffer = ResourceDescriptorHeap[VSM_RESOLVE_MARKED_BLOCKS_COUNT_DESCRIPTOR_INDEX];
    RWStructuredBuffer<uint4> allocationRequests = ResourceDescriptorHeap[VSM_RESOLVE_MARKED_BLOCKS_REQUESTS_DESCRIPTOR_INDEX];
    RWStructuredBuffer<uint> allocationCountBuffer = ResourceDescriptorHeap[VSM_RESOLVE_MARKED_BLOCKS_REQUEST_COUNT_DESCRIPTOR_INDEX];
    RWTexture2DArray<uint> pageTable = ResourceDescriptorHeap[VSM_RESOLVE_MARKED_BLOCKS_PAGE_TABLE_DESCRIPTOR_INDEX];
    RWStructuredBuffer<uint> dirtyFlags = ResourceDescriptorHeap[VSM_RESOLVE_MARKED_BLOCKS_DIRTY_FLAGS_DESCRIPTOR_INDEX];
    RWStructuredBuffer<VsmPhysicalPageInfo> physicalPageInfo = ResourceDescriptorHeap[VSM_RESOLVE_MARKED_BLOCKS_PAGE_METADATA_DESCRIPTOR_INDEX];
    RWStructuredBuffer<VsmStats> statsBuffer = ResourceDescriptorHeap[VSM_RESOLVE_MARKED_BLOCKS_STATS_DESCRIPTOR_INDEX];
    StructuredBuffer<VsmClipmapInfo> markClipmapDataBuffer =
        ResourceDescriptorHeap[VSM_RESOLVE_MARKED_BLOCKS_CLIPMAP_INFO_DESCRIPTOR_INDEX];

    const uint reportedMarkedBlockCount = markedBlockCountBuffer.Load(0u);
    const uint markedBlockCount = reportedMarkedBlockCount < kVsmMaxMarkedBlockCount
        ? reportedMarkedBlockCount : kVsmMaxMarkedBlockCount;
    const uint markedBlockIndex = dispatchThreadId.x;
    if (markedBlockIndex >= markedBlockCount)
    {
        return;
    }

    const uint blockLinearIndex = markedBlockList[markedBlockIndex];
    uint2 blockCoord = uint2(0u, 0u);
    uint clipmapIndex = 0u;
    VsmUnpackBlockLinearIndex(blockLinearIndex, blockCoord, clipmapIndex);
    VsmClipmapInfo clipmapData = (VsmClipmapInfo)0;
    uint requestPriorityBase = VSM_RESOLVE_MARKED_BLOCKS_ACTIVE_CLIPMAP_COUNT;
    if (clipmapIndex >= kVsmFirstLocalSlice)
    {
        // A local light face's slice: its pages never scroll, so page table coordinates are the page's own.
        if (clipmapIndex >= kVsmMaxSliceCount)
        {
            return;
        }
        clipmapData.pageTableLayer = clipmapIndex;
        requestPriorityBase = clipmapIndex + 1u;
    }
    else
    {
        if (clipmapIndex >= VSM_RESOLVE_MARKED_BLOCKS_ACTIVE_CLIPMAP_COUNT)
        {
            return;
        }
        clipmapData = markClipmapDataBuffer[clipmapIndex];
        if (!VsmClipmapIsValid(clipmapData))
        {
            return;
        }
    }

    const uint activeMask = markedBlockMasks[blockLinearIndex];
    if (activeMask == 0u)
    {
        return;
    }

    const uint2 blockOriginPage = VsmBlockOriginFromBlockCoord(blockCoord);
    [unroll]
    for (uint localPageY = 0u; localPageY < kVsmBlockPagesPerAxis; ++localPageY)
    {
        [unroll]
        for (uint localPageX = 0u; localPageX < kVsmBlockPagesPerAxis; ++localPageX)
        {
            const uint2 localPageCoord = uint2(localPageX, localPageY);
            const uint localPageBit = 1u << VsmBlockLocalPageIndex(localPageCoord);
            if ((activeMask & localPageBit) == 0u)
            {
                continue;
            }

            const uint2 logicalPageCoord = blockOriginPage + localPageCoord;
            if (logicalPageCoord.x >= kVsmMaxPageTableResolution || logicalPageCoord.y >= kVsmMaxPageTableResolution)
            {
                continue;
            }

            VsmMarkVirtualShadowWrappedPage(
                VsmWrappedPageCoords(logicalPageCoord, clipmapData),
                clipmapData.pageTableLayer,
                kVsmMaxPageTableResolution,
                VSM_RESOLVE_MARKED_BLOCKS_MAX_REQUEST_COUNT,
                requestPriorityBase,
                VsmPackAbsolutePageTag(
                    logicalPageCoord,
                    clipmapData.unwrappedPageOffsetX,
                    clipmapData.unwrappedPageOffsetY),
                allocationRequests,
                allocationCountBuffer,
                pageTable,
                dirtyFlags,
                physicalPageInfo,
                statsBuffer);
        }
    }
}

[shader("compute")]
[numthreads(64, 1, 1)]
void VsmInvalidateBoundsCSMain(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    ConstantBuffer<VsmFrameInfo> vsmFrame = VsmFrameBuffer();
    StructuredBuffer<VsmSliceCamera> shadowCameras =
        ResourceDescriptorHeap[ResourceDescriptorIndex(Vsm::SliceCameras)];
    StructuredBuffer<VsmClipmapInfo> clipmapInfos =
        ResourceDescriptorHeap[VSM_INVALIDATE_CLIPMAP_INFO_DESCRIPTOR_INDEX];
    RWTexture2DArray<uint> pageTable = ResourceDescriptorHeap[VSM_INVALIDATE_PAGE_TABLE_DESCRIPTOR_INDEX];
    RWStructuredBuffer<uint> dirtyFlags = ResourceDescriptorHeap[VSM_INVALIDATE_DIRTY_FLAGS_DESCRIPTOR_INDEX];
    RWStructuredBuffer<VsmPhysicalPageInfo> pageMetadata = ResourceDescriptorHeap[VSM_INVALIDATE_PAGE_METADATA_DESCRIPTOR_INDEX];
    RWStructuredBuffer<VsmStats> statsBuffer = ResourceDescriptorHeap[VSM_INVALIDATE_STATS_DESCRIPTOR_INDEX];

    const uint inputIndex = dispatchThreadId.x;
    const uint clipmapCount = min(VSM_INVALIDATE_CLIPMAP_COUNT, kVsmClipmapCount);
    if (VSM_INVALIDATE_ALL_ACTIVE_CLIPMAPS != 0u)
    {
        const uint pagesPerClip = VSM_INVALIDATE_PAGE_TABLE_RESOLUTION * VSM_INVALIDATE_PAGE_TABLE_RESOLUTION;
        const uint slice = inputIndex / pagesPerClip;
        // A local light face has pages in each of its slices, and its info in the first one's row.
        const bool isLocalFace = slice >= kVsmFirstLocalSlice;
        const uint localFace = isLocalFace ? (slice - kVsmFirstLocalSlice) / kVsmLocalSlicesPerFace : 0u;
        if (isLocalFace ? localFace >= min(VSM_INVALIDATE_LOCAL_FACE_COUNT, kVsmMaxLocalFaceCount) : slice >= clipmapCount)
        {
            return;
        }
        const uint clipmapIndex = isLocalFace ? kVsmFirstLocalSlice + localFace * kVsmLocalSlicesPerFace : slice;
        const VsmClipmapInfo clipmapInfo = clipmapInfos[clipmapIndex];
        if (!VsmClipmapIsValid(clipmapInfo) || (isLocalFace && !VsmClipmapIsLocal(clipmapInfo)))
        {
            return;
        }
        const uint localPageIndex = inputIndex % pagesPerClip;
        const uint2 pageCoords = uint2(
            localPageIndex % VSM_INVALIDATE_PAGE_TABLE_RESOLUTION,
            localPageIndex / VSM_INVALIDATE_PAGE_TABLE_RESOLUTION);
        VsmInvalidateVirtualShadowWrappedPage(
            pageCoords,
            isLocalFace ? slice : clipmapInfo.pageTableLayer,
            kVsmMaxPageTableResolution,
            vsmFrame.frameIndex,
            0.0f.xxxx,
            pageTable,
            dirtyFlags,
            pageMetadata,
            statsBuffer,
            kVsmInvalidationStatsReasonCurrentBounds);
        return;
    }

    if (inputIndex >= VSM_INVALIDATE_BOUNDS_COUNT)
    {
        return;
    }
    StructuredBuffer<VsmBoundsInvalidationInput> boundsInputs =
        ResourceDescriptorHeap[VSM_INVALIDATE_BOUNDS_DESCRIPTOR_INDEX];
    const VsmBoundsInvalidationInput input = boundsInputs[inputIndex];
    VsmInvalidateVirtualShadowSphere(
        input.centerRadius.xyz,
        input.centerRadius.w,
        input.mobility,
        clipmapCount,
        input.clipmapMask,
        vsmFrame.frameIndex,
        kVsmInvalidationStatsReasonCurrentBounds,
        shadowCameras,
        clipmapInfos,
        pageTable,
        dirtyFlags,
        pageMetadata,
        statsBuffer);
}

[shader("compute")]
[numthreads(64, 1, 1)]
void VsmBuildPageListsCSMain(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    Texture2DArray<uint> pageTable = ResourceDescriptorHeap[VSM_BUILD_PAGE_LISTS_PAGE_TABLE_DESCRIPTOR_INDEX];
    StructuredBuffer<VsmPhysicalPageInfo> pageMetadata = ResourceDescriptorHeap[VSM_BUILD_PAGE_LISTS_PAGE_METADATA_DESCRIPTOR_INDEX];
    RWStructuredBuffer<uint> freePhysicalPages = ResourceDescriptorHeap[VSM_BUILD_PAGE_LISTS_FREE_PAGES_DESCRIPTOR_INDEX];
    RWStructuredBuffer<uint> reusablePhysicalPages = ResourceDescriptorHeap[VSM_BUILD_PAGE_LISTS_REUSABLE_PAGES_DESCRIPTOR_INDEX];
    RWStructuredBuffer<uint4> pageListHeader = ResourceDescriptorHeap[VSM_BUILD_PAGE_LISTS_HEADER_DESCRIPTOR_INDEX];

    if (dispatchThreadId.x == 0u)
    {
        pageListHeader[0] = uint4(0u, 0u, 0u, 0u);
    }
    DeviceMemoryBarrierWithGroupSync();

    // Without a request too: the next frame's automatic bias reads how many pages were left (VsmAllocationPercentage).
    for (uint physicalPageIndex = dispatchThreadId.x;
        physicalPageIndex < VSM_BUILD_PAGE_LISTS_PHYSICAL_PAGE_COUNT;
        physicalPageIndex += 64u)
    {
        const uint4 meta = pageMetadata[physicalPageIndex].meta;
        const uint metaFlags = meta.z;
        const bool appendFree = (metaFlags & kVsmPhysicalPageResidentFlag) == 0u;
        if (appendFree)
        {
            uint freeIndex = 0u;
            bool freeIndexValid = false;
            VsmWaveReservePageListSlot(
                pageListHeader,
                0u,
                VSM_BUILD_PAGE_LISTS_PHYSICAL_PAGE_COUNT,
                true,
                freeIndex,
                freeIndexValid);
            if (freeIndexValid)
            {
                freePhysicalPages[freeIndex] = physicalPageIndex;
            }

            continue;
        }

        const uint ownerVirtualAddress = meta.x;
        const uint ownerClipmapIndex = meta.w;
        const uint ownerPageX = ownerVirtualAddress % VSM_BUILD_PAGE_LISTS_PAGE_TABLE_RESOLUTION;
        const uint ownerPageY = ownerVirtualAddress / VSM_BUILD_PAGE_LISTS_PAGE_TABLE_RESOLUTION;
        bool visitedThisFrame = false;
        if (ownerClipmapIndex < kVsmMaxSliceCount &&
            ownerPageY < VSM_BUILD_PAGE_LISTS_PAGE_TABLE_RESOLUTION)
        {
            const uint pageEntry = pageTable.Load(int4(ownerPageX, ownerPageY, ownerClipmapIndex, 0));
            visitedThisFrame =
                (pageEntry & (kVsmAllocatedMask | kVsmVisitedMask)) ==
                    (kVsmAllocatedMask | kVsmVisitedMask) &&
                (pageEntry & kVsmPhysicalPageIndexMask) == physicalPageIndex;
        }

        const bool appendReusable = !visitedThisFrame;
        if (appendReusable)
        {
            uint reusableIndex = 0u;
            bool reusableIndexValid = false;
            VsmWaveReservePageListSlot(
                pageListHeader,
                1u,
                VSM_BUILD_PAGE_LISTS_PHYSICAL_PAGE_COUNT,
                true,
                reusableIndex,
                reusableIndexValid);
            if (reusableIndexValid)
            {
                reusablePhysicalPages[reusableIndex] = physicalPageIndex;
            }
        }
    }
}

[shader("compute")]
[numthreads(64, 1, 1)]
void VsmAllocatePagesCSMain(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    ConstantBuffer<VsmFrameInfo> vsmFrame = VsmFrameBuffer();
    StructuredBuffer<uint4> allocationRequests = ResourceDescriptorHeap[VSM_ALLOCATE_REQUESTS_DESCRIPTOR_INDEX];
    StructuredBuffer<uint> allocationCountBuffer = ResourceDescriptorHeap[VSM_ALLOCATE_REQUEST_COUNT_DESCRIPTOR_INDEX];
    RWTexture2DArray<uint> pageTable = ResourceDescriptorHeap[VSM_ALLOCATE_PAGE_TABLE_DESCRIPTOR_INDEX];
    RWStructuredBuffer<VsmPhysicalPageInfo> pageMetadata = ResourceDescriptorHeap[VSM_ALLOCATE_PAGE_METADATA_DESCRIPTOR_INDEX];
    RWStructuredBuffer<uint> dirtyFlags = ResourceDescriptorHeap[VSM_ALLOCATE_DIRTY_FLAGS_DESCRIPTOR_INDEX];
    StructuredBuffer<uint> freePhysicalPages = ResourceDescriptorHeap[VSM_ALLOCATE_FREE_PAGES_DESCRIPTOR_INDEX];
    StructuredBuffer<uint> reusablePhysicalPages = ResourceDescriptorHeap[VSM_ALLOCATE_REUSABLE_PAGES_DESCRIPTOR_INDEX];
    StructuredBuffer<uint4> pageListHeader = ResourceDescriptorHeap[VSM_ALLOCATE_PAGE_LIST_HEADER_DESCRIPTOR_INDEX];
    StructuredBuffer<VsmClipmapInfo> clipmapInfos = ResourceDescriptorHeap[VSM_ALLOCATE_CLIPMAP_INFO_DESCRIPTOR_INDEX];
    RWStructuredBuffer<VsmStats> statsBuffer =
        ResourceDescriptorHeap[VSM_ALLOCATE_STATS_DESCRIPTOR_INDEX];

    const uint requestIndex = dispatchThreadId.x;
    const uint requestCount = allocationCountBuffer.Load(0);
    const uint totalBudget = VSM_ALLOCATE_PAGE_RENDER_BUDGET;
    if (requestIndex == 0u)
    {
        statsBuffer[0].configuredPageRenderBudget = totalBudget;
    }
    if (requestIndex >= requestCount)
    {
        return;
    }
    const uint reportedFreePageCount = pageListHeader[0].x;
    const uint reportedReusablePageCount = pageListHeader[0].y;
    const uint freePageCount = reportedFreePageCount < VSM_ALLOCATE_PHYSICAL_PAGE_COUNT
        ? reportedFreePageCount : VSM_ALLOCATE_PHYSICAL_PAGE_COUNT;
    const uint reusablePageCount = reportedReusablePageCount < VSM_ALLOCATE_PHYSICAL_PAGE_COUNT
        ? reportedReusablePageCount : VSM_ALLOCATE_PHYSICAL_PAGE_COUNT;

    uint selectedPhysicalPageIndex = VSM_ALLOCATE_PHYSICAL_PAGE_COUNT;
    if (requestIndex < freePageCount)
    {
        selectedPhysicalPageIndex = freePhysicalPages[requestIndex];
    }
    else if ((requestIndex - freePageCount) < reusablePageCount)
    {
        selectedPhysicalPageIndex = reusablePhysicalPages[requestIndex - freePageCount];
    }
    else
    {
        return;
    }

    const uint4 request = allocationRequests[requestIndex];
    const uint virtualAddress = request.x;
    const uint clipmapIndex = request.y;
    if (clipmapIndex >= VSM_ALLOCATE_CLIPMAP_COUNT)
    {
        return;
    }

    const uint pageX = virtualAddress % VSM_ALLOCATE_PAGE_TABLE_RESOLUTION;
    const uint pageY = virtualAddress / VSM_ALLOCATE_PAGE_TABLE_RESOLUTION;
    if (pageY >= VSM_ALLOCATE_PAGE_TABLE_RESOLUTION ||
        selectedPhysicalPageIndex >= VSM_ALLOCATE_PHYSICAL_PAGE_COUNT)
    {
        return;
    }

    // A new mapping has no valid contents. Reserve its normal admission ticket
    // before changing either owner so every allocated page is guaranteed to be
    // cleared and rasterized in this frame. This also makes allocation and
    // retry admission share one normal budget instead of allowing allocation
    // to create deferred mappings whose physical contents belong to an old
    // virtual page.
    uint normalTicket = 0u;
    InterlockedAdd(statsBuffer[0].normalEligiblePageCount, 1u, normalTicket);
    if (totalBudget != 0u && normalTicket >= totalBudget)
    {
        InterlockedAdd(statsBuffer[0].normalDeferredPageCount, 1u);
        return;
    }

    const uint4 previousMeta = pageMetadata[selectedPhysicalPageIndex].meta;
    if ((previousMeta.z & kVsmPhysicalPageResidentFlag) != 0u &&
        (previousMeta.x != virtualAddress || previousMeta.w != clipmapIndex))
    {
        const uint previousVirtualAddress = previousMeta.x;
        const uint previousClipmapIndex = previousMeta.w;
        const uint previousPageX = previousVirtualAddress % VSM_ALLOCATE_PAGE_TABLE_RESOLUTION;
        const uint previousPageY = previousVirtualAddress / VSM_ALLOCATE_PAGE_TABLE_RESOLUTION;
        if (previousPageY < VSM_ALLOCATE_PAGE_TABLE_RESOLUTION &&
            previousClipmapIndex < VSM_ALLOCATE_CLIPMAP_COUNT)
        {
            pageTable[uint3(previousPageX, previousPageY, previousClipmapIndex)] = 0u;
        }
    }

    const uint pageEntry = selectedPhysicalPageIndex |
        kVsmAllocatedMask |
        kVsmDirtyMask |
        kVsmVisitedMask |
        kVsmAdmittedThisFrameMask;
    pageTable[uint3(pageX, pageY, clipmapIndex)] = pageEntry;
    const uint nextAllocationGeneration =
        VsmPhysicalPageAllocationGeneration(previousMeta.z) + 1u;
    pageMetadata[selectedPhysicalPageIndex].meta = uint4(
        virtualAddress,
        0u,
        VsmPhysicalPageMetadataFlags(nextAllocationGeneration, true),
        clipmapIndex);
    InterlockedOr(dirtyFlags[selectedPhysicalPageIndex >> 5u], 1u << (selectedPhysicalPageIndex & 31u));
    InterlockedAdd(statsBuffer[0].admittedPageCount, 1u);
    InterlockedAdd(statsBuffer[0].normalAdmittedPageCount, 1u);
    InterlockedAdd(statsBuffer[0].newlyAllocatedPageCount, 1u);
}

[shader("compute")]
[numthreads(64, 1, 1)]
void VsmApplyExactUpgradesCSMain(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    StructuredBuffer<VsmUpgradeInvalidationInput> inputs =
        ResourceDescriptorHeap[VSM_APPLY_UPGRADES_INPUTS_DESCRIPTOR_INDEX];
    RWTexture2DArray<uint> pageTable =
        ResourceDescriptorHeap[VSM_APPLY_UPGRADES_PAGE_TABLE_DESCRIPTOR_INDEX];
    RWStructuredBuffer<VsmPhysicalPageInfo> pageMetadata =
        ResourceDescriptorHeap[VSM_APPLY_UPGRADES_PAGE_METADATA_DESCRIPTOR_INDEX];
    RWStructuredBuffer<uint> dirtyFlags =
        ResourceDescriptorHeap[VSM_APPLY_UPGRADES_DIRTY_FLAGS_DESCRIPTOR_INDEX];
    RWStructuredBuffer<VsmStats> statsBuffer =
        ResourceDescriptorHeap[VSM_APPLY_UPGRADES_STATS_DESCRIPTOR_INDEX];
    const uint inputIndex = dispatchThreadId.x;
    const uint inputCount = VSM_APPLY_UPGRADES_INPUT_COUNT;
    if (inputIndex == 0u)
    {
        InterlockedAdd(
            statsBuffer[0].upgradeInvalidationInputCount,
            inputCount);
        InterlockedAdd(
            statsBuffer[0].cumulativeUpgradeInvalidationInputCount,
            inputCount);
    }
    if (inputIndex >= inputCount)
    {
        return;
    }

    const VsmUpgradeInvalidationInput input = inputs[inputIndex];
    if (input.physicalPageIndex >= kVsmMaxPhysicalPageCount ||
        input.ownerClipmapIndex >= VSM_APPLY_UPGRADES_CLIPMAP_COUNT ||
        input.ownerVirtualAddress >=
            kVsmMaxPageTableResolution *
            kVsmMaxPageTableResolution)
    {
        InterlockedAdd(statsBuffer[0].upgradeInvalidationRejectedInputCount, 1u);
        return;
    }

    const uint4 meta = pageMetadata[input.physicalPageIndex].meta;
    if ((meta.z & kVsmPhysicalPageResidentFlag) == 0u ||
        meta.x != input.ownerVirtualAddress ||
        meta.w != input.ownerClipmapIndex)
    {
        InterlockedAdd(statsBuffer[0].upgradeInvalidationRejectedInputCount, 1u);
        return;
    }
    if (VsmPhysicalPageAllocationGeneration(meta.z) !=
        input.allocationGeneration)
    {
        InterlockedAdd(statsBuffer[0].upgradeInvalidationRejectedInputCount, 1u);
        return;
    }
    const uint2 wrappedPageCoords = uint2(
        input.ownerVirtualAddress % kVsmMaxPageTableResolution,
        input.ownerVirtualAddress / kVsmMaxPageTableResolution);
    const uint3 pageCoords = uint3(wrappedPageCoords, input.ownerClipmapIndex);
    uint previousEntry = 0u;
    InterlockedOr(
        pageTable[pageCoords],
        kVsmDirtyMask | kVsmUpgradePendingMask,
        previousEntry);
    if ((previousEntry & (kVsmAllocatedMask |
            kVsmContentValidMask)) !=
        (kVsmAllocatedMask |
            kVsmContentValidMask) ||
        (previousEntry & kVsmPhysicalPageIndexMask) !=
            input.physicalPageIndex)
    {
        InterlockedAdd(statsBuffer[0].upgradeInvalidationRejectedInputCount, 1u);
        return;
    }
    InterlockedOr(
        dirtyFlags[input.physicalPageIndex >> 5u],
        1u << (input.physicalPageIndex & 31u));
    InterlockedAdd(statsBuffer[0].upgradeInvalidationAllocatedPageTouchCount, 1u);
    InterlockedAdd(
        statsBuffer[0].cumulativeUpgradeInvalidationAllocatedPageTouchCount,
        1u);
}

[shader("compute")]
[numthreads(64, 1, 1)]
void VsmAdmitPagesCSMain(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    const uint resolution = VSM_ADMIT_PAGE_TABLE_RESOLUTION;
    const uint virtualAddress = dispatchThreadId.x;
    if (virtualAddress >= resolution * resolution)
    {
        return;
    }

    RWTexture2DArray<uint> pageTable =
        ResourceDescriptorHeap[VSM_ADMIT_PAGE_TABLE_DESCRIPTOR_INDEX];
    RWStructuredBuffer<uint> dirtyFlags =
        ResourceDescriptorHeap[VSM_ADMIT_DIRTY_FLAGS_DESCRIPTOR_INDEX];
    RWStructuredBuffer<VsmStats> statsBuffer =
        ResourceDescriptorHeap[VSM_ADMIT_STATS_DESCRIPTOR_INDEX];

    const uint2 pageCoords = uint2(virtualAddress % resolution, virtualAddress / resolution);
    const uint3 tableCoords = uint3(pageCoords, VSM_ADMIT_CLIPMAP_INDEX);
    if (virtualAddress == 0u &&
        VSM_ADMIT_CLIPMAP_INDEX == 0u &&
        VSM_ADMIT_UPGRADE_PHASE != 0u)
    {
        // Admission always dispatches, unlike indirect allocation.  Publish
        // configured budgets here so idle frames do not misleadingly report
        // them as unlimited after the per-frame stats reset.
        statsBuffer[0].configuredPageRenderBudget =
            VSM_ADMIT_NORMAL_BUDGET;
        statsBuffer[0].configuredUpgradePageRenderBudget =
            VSM_ADMIT_UPGRADE_BUDGET;
    }
    const uint pageEntry = pageTable[tableCoords];
    if ((pageEntry & (kVsmAllocatedMask | kVsmDirtyMask)) !=
        (kVsmAllocatedMask | kVsmDirtyMask))
    {
        return;
    }
    // A wrapped table coordinate is only meaningful after the current mark
    // traversal has visited it and refreshed its absolute page tag/view row.
    // Admitting an old, unvisited dirty entry lets current-camera raster data
    // overwrite a cached page that still advertises its previous semantic tag.
    if ((pageEntry & kVsmVisitedMask) == 0u)
    {
        const uint physicalPageIndex =
            pageEntry & kVsmPhysicalPageIndexMask;
        InterlockedAnd(
            dirtyFlags[physicalPageIndex >> 5u],
            ~(1u << (physicalPageIndex & 31u)));
        return;
    }
    // Fresh mappings reserve their normal admission ticket during allocation.
    // Do not count or admit them a second time during the page-table scan.
    if ((pageEntry & kVsmAdmittedThisFrameMask) != 0u)
    {
        return;
    }

    const bool upgrade = (pageEntry & kVsmUpgradePendingMask) != 0u;
    if (upgrade != (VSM_ADMIT_UPGRADE_PHASE != 0u))
    {
        return;
    }

    uint classTicket = 0u;
    if (upgrade)
    {
        // A page rendered within the cooldown waits, still pending, without taking a ticket: the refinements that
        // stream in meanwhile share its next render instead of each rendering it again.
        const uint cooldownFrames = VSM_ADMIT_UPGRADE_COOLDOWN_FRAMES;
        if (cooldownFrames != 0u)
        {
            RWStructuredBuffer<VsmPhysicalPageInfo> pageMetadata =
                ResourceDescriptorHeap[VSM_ADMIT_PAGE_METADATA_DESCRIPTOR_INDEX];
            ConstantBuffer<VsmFrameInfo> vsmFrame = VsmFrameBuffer();
            const uint physicalPageIndex = pageEntry & kVsmPhysicalPageIndexMask;
            // The frame the page was last cleared or rendered (VsmClearPhysicalPagesCSMain, the stamp).
            const uint lastRenderFrame = pageMetadata[physicalPageIndex].meta.y & ~kVsmClearEpochPendingMask;
            const uint currentFrame = vsmFrame.frameIndex & ~kVsmClearEpochPendingMask;
            if (((currentFrame - lastRenderFrame) & ~kVsmClearEpochPendingMask) < cooldownFrames)
            {
                InterlockedAdd(statsBuffer[0].upgradeCooldownDeferredPageCount, 1u);
                InterlockedAnd(dirtyFlags[physicalPageIndex >> 5u], ~(1u << (physicalPageIndex & 31u)));
                return;
            }
        }
        InterlockedAdd(statsBuffer[0].upgradeEligiblePageCount, 1u, classTicket);
        if (VSM_ADMIT_UPGRADE_BUDGET != 0u &&
            classTicket >= VSM_ADMIT_UPGRADE_BUDGET)
        {
            InterlockedAdd(statsBuffer[0].upgradeDeferredPageCount, 1u);
            const uint physicalPageIndex = pageEntry & kVsmPhysicalPageIndexMask;
            InterlockedAnd(dirtyFlags[physicalPageIndex >> 5u], ~(1u << (physicalPageIndex & 31u)));
            return;
        }
    }
    else
    {
        InterlockedAdd(statsBuffer[0].normalEligiblePageCount, 1u, classTicket);
        if (VSM_ADMIT_NORMAL_BUDGET != 0u &&
            classTicket >= VSM_ADMIT_NORMAL_BUDGET)
        {
            InterlockedAdd(statsBuffer[0].normalDeferredPageCount, 1u);
            const uint physicalPageIndex = pageEntry & kVsmPhysicalPageIndexMask;
            InterlockedAnd(dirtyFlags[physicalPageIndex >> 5u], ~(1u << (physicalPageIndex & 31u)));
            return;
        }
    }

    uint ignored = 0u;
    InterlockedOr(pageTable[tableCoords], kVsmAdmittedThisFrameMask, ignored);
    // Budget deferral deliberately removes this bit so the clear pass preserves
    // the page's cached contents. Restore it whenever the page is admitted on a
    // later frame; otherwise rasterization depth-mins into those old contents.
    const uint admittedPhysicalPageIndex =
        pageEntry & kVsmPhysicalPageIndexMask;
    InterlockedOr(
        dirtyFlags[admittedPhysicalPageIndex >> 5u],
        1u << (admittedPhysicalPageIndex & 31u));
    InterlockedAdd(statsBuffer[0].admittedPageCount, 1u);
    if (upgrade)
    {
        InterlockedAdd(statsBuffer[0].upgradeAdmittedPageCount, 1u);
        InterlockedAdd(statsBuffer[0].cumulativeUpgradePageAdmittedCount, 1u);
    }
    else
    {
        InterlockedAdd(statsBuffer[0].normalAdmittedPageCount, 1u);
    }
}

[shader("compute")]
[numthreads(8, 8, 1)]
void VsmBuildDirtyHierarchyCSMain(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    if (dispatchThreadId.z >= VSM_DIRTY_HIERARCHY_CLIPMAP_COUNT)
    {
        return;
    }

    const uint dstResolution = (VSM_DIRTY_HIERARCHY_SOURCE_IS_PAGE_TABLE != 0u)
        ? VSM_DIRTY_HIERARCHY_SOURCE_RESOLUTION
        : max(VSM_DIRTY_HIERARCHY_SOURCE_RESOLUTION >> 1u, 1u);
    if (dispatchThreadId.x >= dstResolution || dispatchThreadId.y >= dstResolution)
    {
        return;
    }

    RWTexture2DArray<uint> destTexture = ResourceDescriptorHeap[VSM_DIRTY_HIERARCHY_DEST_DESCRIPTOR_INDEX];
    uint dirtyValue = 0u;

    if (VSM_DIRTY_HIERARCHY_SOURCE_IS_PAGE_TABLE != 0u)
    {
        // The page table is stored in wrapped (toroidal) coordinate space, but the
        // dirty hierarchy must be in logical (camera-projected) space so that the
        // sphere-vs-hierarchy culling query, which uses camera-derived UVs, samples
        // the correct texels.  Map the logical thread position to wrapped page coords
        // before reading the page table (matching Timberdoodle's gen_dirty_bit_hiz).
        Texture2DArray<uint> sourceTexture = ResourceDescriptorHeap[VSM_DIRTY_HIERARCHY_SOURCE_DESCRIPTOR_INDEX];
        StructuredBuffer<VsmClipmapInfo> clipmapInfos =
            ResourceDescriptorHeap[VSM_DIRTY_HIERARCHY_CLIPMAP_INFO_DESCRIPTOR_INDEX];
        const VsmClipmapInfo clipmapInfo = clipmapInfos[dispatchThreadId.z];
        const uint2 wrappedCoords = VsmWrappedPageCoords(dispatchThreadId.xy, clipmapInfo);
        const uint srcValue = sourceTexture.Load(int4(wrappedCoords, dispatchThreadId.z, 0));
        dirtyValue =
            (VsmPageEntryCanRaster(srcValue)
                ? kVsmHierarchyStaticMask : 0u) |
            (VsmPageEntryIsDynamicActive(srcValue)
                ? kVsmHierarchyDynamicMask : 0u);
    }
    else
    {
        RWTexture2DArray<uint> sourceTexture = ResourceDescriptorHeap[VSM_DIRTY_HIERARCHY_SOURCE_DESCRIPTOR_INDEX];
        const uint2 srcBase = dispatchThreadId.xy * 2u;
        [unroll]
        for (uint offsetY = 0u; offsetY < 2u; ++offsetY)
        {
            [unroll]
            for (uint offsetX = 0u; offsetX < 2u; ++offsetX)
            {
                const uint srcX = min(srcBase.x + offsetX, VSM_DIRTY_HIERARCHY_SOURCE_RESOLUTION - 1u);
                const uint srcY = min(srcBase.y + offsetY, VSM_DIRTY_HIERARCHY_SOURCE_RESOLUTION - 1u);
                const uint srcValue = sourceTexture[uint3(srcX, srcY, dispatchThreadId.z)];
                dirtyValue |= srcValue;
            }
        }
    }

    destTexture[dispatchThreadId] = dirtyValue;
}

[shader("compute")]
[numthreads(8, 8, 1)]
void VsmClearDirtyBitsCSMain(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    if (dispatchThreadId.z >= kVsmMaxSliceCount ||
        dispatchThreadId.x >= VSM_CLEAR_DIRTY_BITS_PAGE_TABLE_RESOLUTION ||
        dispatchThreadId.y >= VSM_CLEAR_DIRTY_BITS_PAGE_TABLE_RESOLUTION)
    {
        return;
    }

    RWTexture2DArray<uint> pageTable = ResourceDescriptorHeap[VSM_CLEAR_DIRTY_BITS_PAGE_TABLE_DESCRIPTOR_INDEX];
    RWStructuredBuffer<uint> dirtyFlags =
        ResourceDescriptorHeap[
            VSM_CLEAR_DIRTY_BITS_DIRTY_FLAGS_DESCRIPTOR_INDEX];
    const uint3 pageCoords = dispatchThreadId;
    uint pageEntry = pageTable[pageCoords];
    if ((pageEntry & kVsmAllocatedMask) == 0u)
    {
        return;
    }

    uint ignoredPrev = 0u;
    if ((pageEntry & kVsmRerenderedThisFrameMask) == 0u)
    {
        // Admission is a one-frame raster permission.  A page that emitted no
        // depth remains dirty for retry, but must compete for the next frame's
        // budget instead of rasterizing indefinitely outside the scheduler.
        if ((pageEntry & kVsmAdmittedThisFrameMask) != 0u)
        {
            InterlockedAnd(
                pageTable[pageCoords],
                ~(kVsmAdmittedThisFrameMask |
                    kVsmContentValidMask),
                ignoredPrev);
        }
        return;
    }

    RWStructuredBuffer<VsmStats> statsBuffer =
        ResourceDescriptorHeap[VSM_CLEAR_DIRTY_BITS_STATS_DESCRIPTOR_INDEX];
    const uint physicalPageIndex =
        pageEntry & kVsmPhysicalPageIndexMask;
    const uint retryBit =
        1u << (physicalPageIndex & 31u);
    const bool dependencyCaptureRetry =
        (dirtyFlags[physicalPageIndex >> 5u] & retryBit) != 0u;
    if ((pageEntry & kVsmUpgradePendingMask) != 0u)
    {
        InterlockedAdd(statsBuffer[0].upgradeRenderedPageCount, 1u);
        InterlockedAdd(statsBuffer[0].cumulativeUpgradePageRenderedCount, 1u);
    }
    else
    {
        InterlockedAdd(statsBuffer[0].normalRenderedPageCount, 1u);
    }
    const uint completedClearMask =
        kVsmAdmittedThisFrameMask |
        kVsmUpgradePendingMask |
        (dependencyCaptureRetry ? 0u : kVsmDirtyMask);
    InterlockedAnd(pageTable[pageCoords], ~completedClearMask, ignoredPrev);
}

[shader("compute")]
[numthreads(64, 1, 1)]
void VsmBuildActiveBlocksCSMain(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    const uint blockLinearIndex = dispatchThreadId.x;
    if (blockLinearIndex >= VSM_BUILD_ACTIVE_BLOCKS_COUNT)
    {
        return;
    }

    uint2 blockCoord;
    uint clipmapIndex;
    VsmUnpackBlockLinearIndex(blockLinearIndex, blockCoord, clipmapIndex);

    RWStructuredBuffer<uint> output =
        ResourceDescriptorHeap[VSM_BUILD_ACTIVE_BLOCKS_OUTPUT_DESCRIPTOR_INDEX];
    StructuredBuffer<VsmClipmapInfo> clipmapInfos =
        ResourceDescriptorHeap[VSM_BUILD_ACTIVE_BLOCKS_CLIPMAP_INFO_DESCRIPTOR_INDEX];
    const VsmClipmapInfo clipmapInfo = clipmapInfos[clipmapIndex];
    const uint blocksPerAxis =
        (kVsmMaxPageTableResolution + kVsmBlockPagesPerAxis - 1u) /
        kVsmBlockPagesPerAxis;
    if (!VsmClipmapIsValid(clipmapInfo) ||
        blockCoord.x >= blocksPerAxis ||
        blockCoord.y >= blocksPerAxis)
    {
        output[blockLinearIndex] = 0xFFFFFFFFu;
        return;
    }

    Texture2DArray<uint> pageTable =
        ResourceDescriptorHeap[VSM_BUILD_ACTIVE_BLOCKS_PAGE_TABLE_DESCRIPTOR_INDEX];
    const uint2 blockOriginPageCoord =
        VsmBlockOriginFromBlockCoord(blockCoord);
    uint2 minLocalPageCoord = uint2(3u, 3u);
    uint2 maxLocalPageCoord = uint2(0u, 0u);
    bool anyActive = false;
    uint activePageMask = 0u;
    [unroll]
    for (uint localY = 0u; localY < kVsmBlockPagesPerAxis; ++localY)
    {
        [unroll]
        for (uint localX = 0u; localX < kVsmBlockPagesPerAxis; ++localX)
        {
            const uint2 localPageCoord = uint2(localX, localY);
            const uint2 pageCoord = blockOriginPageCoord + localPageCoord;
            if (pageCoord.x >= kVsmMaxPageTableResolution ||
                pageCoord.y >= kVsmMaxPageTableResolution)
            {
                continue;
            }
            const uint2 wrappedPageCoord =
                VsmWrappedPageCoords(pageCoord, clipmapInfo);
            const uint pageEntry =
                pageTable[uint3(wrappedPageCoord, clipmapInfo.pageTableLayer)];
            const bool pageActive = VSM_BUILD_ACTIVE_BLOCKS_DYNAMIC != 0u
                ? VsmPageEntryIsDynamicActive(pageEntry)
                : VsmPageEntryCanRaster(pageEntry);
            if (pageActive)
            {
                anyActive = true;
                activePageMask |= 1u << (localY * kVsmBlockPagesPerAxis + localX);
                minLocalPageCoord = min(minLocalPageCoord, localPageCoord);
                maxLocalPageCoord = max(maxLocalPageCoord, localPageCoord);
            }
        }
    }
    output[blockLinearIndex] = anyActive
        ? (VsmPackBlockActiveRect(minLocalPageCoord, maxLocalPageCoord, false) |
            (activePageMask << kVsmBlockActivePageMaskShift))
        : 0xFFFFFFFFu;
}

[shader("compute")]
[numthreads(8, 8, 1)]
void VsmGatherStatsCSMain(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    ConstantBuffer<VsmFrameInfo> vsmFrame = VsmFrameBuffer();
    Texture2DArray<uint> pageTable = ResourceDescriptorHeap[VSM_GATHER_STATS_PAGE_TABLE_DESCRIPTOR_INDEX];
    StructuredBuffer<uint> allocationCountBuffer = ResourceDescriptorHeap[VSM_GATHER_STATS_ALLOCATION_COUNT_DESCRIPTOR_INDEX];
    StructuredBuffer<VsmDispatchIndirectCommand> allocationIndirectArgsBuffer = ResourceDescriptorHeap[VSM_GATHER_STATS_ALLOCATION_INDIRECT_ARGS_DESCRIPTOR_INDEX];
    StructuredBuffer<uint4> pageListHeaderBuffer = ResourceDescriptorHeap[VSM_GATHER_STATS_PAGE_LIST_HEADER_DESCRIPTOR_INDEX];
    StructuredBuffer<VsmPhysicalPageInfo> pageMetadata = ResourceDescriptorHeap[VSM_GATHER_STATS_PAGE_METADATA_DESCRIPTOR_INDEX];
    StructuredBuffer<VsmClipmapInfo> clipmapInfos = ResourceDescriptorHeap[VSM_GATHER_STATS_CLIPMAP_INFO_DESCRIPTOR_INDEX];
    RWStructuredBuffer<VsmStats> statsBuffer = ResourceDescriptorHeap[VSM_GATHER_STATS_STATS_DESCRIPTOR_INDEX];
    const bool capturePreAllocateState = VSM_GATHER_STATS_CAPTURE_PRE_ALLOCATE_STATE != 0u;

    if (dispatchThreadId.x == 0u && dispatchThreadId.y == 0u && dispatchThreadId.z == 0u)
    {
        if (capturePreAllocateState)
        {
            statsBuffer[0].activeClipmapCount = vsmFrame.directionalClipmapCount < VSM_GATHER_STATS_CLIPMAP_COUNT
                ? vsmFrame.directionalClipmapCount : VSM_GATHER_STATS_CLIPMAP_COUNT;
            statsBuffer[0].allocationRequestCount = allocationCountBuffer.Load(0);
            statsBuffer[0].allocationDispatchGroupCount = allocationIndirectArgsBuffer[0].dispatchX;

            const uint4 pageListHeader = pageListHeaderBuffer[0];
            statsBuffer[0].freePhysicalPageCount = pageListHeader.x;
            statsBuffer[0].reusablePhysicalPageCount = pageListHeader.y;

            uint validClipmapCount = 0u;
            [unroll]
            for (uint clipmapIndex = 0u; clipmapIndex < kVsmClipmapCount; ++clipmapIndex)
            {
                if (VsmClipmapIsValid(clipmapInfos[clipmapIndex]))
                {
                    validClipmapCount += 1u;
                }
            }
            statsBuffer[0].validClipmapCount = validClipmapCount;
        }
    }

    if (dispatchThreadId.z >= VSM_GATHER_STATS_CLIPMAP_COUNT ||
        dispatchThreadId.x >= VSM_GATHER_STATS_PAGE_TABLE_RESOLUTION ||
        dispatchThreadId.y >= VSM_GATHER_STATS_PAGE_TABLE_RESOLUTION)
    {
        return;
    }

    const uint pageEntry = pageTable.Load(int4(dispatchThreadId, 0));
    if (pageEntry == 0u)
    {
        return;
    }

    const uint virtualAddress = dispatchThreadId.y * VSM_GATHER_STATS_PAGE_TABLE_RESOLUTION + dispatchThreadId.x;
    const bool isAllocated = (pageEntry & kVsmAllocatedMask) != 0u;
    const bool isDirty = (pageEntry & kVsmDirtyMask) != 0u;
    const bool wasVisited = (pageEntry & kVsmVisitedMask) != 0u;
    if (isAllocated)
    {
        const uint physicalPageIndex =
            pageEntry & kVsmPhysicalPageIndexMask;
        bool ownerMatches = physicalPageIndex <
            kVsmMaxPhysicalPageCount;
        if (ownerMatches)
        {
            const uint4 meta = pageMetadata[physicalPageIndex].meta;
            ownerMatches =
                (meta.z & kVsmPhysicalPageResidentFlag) != 0u &&
                meta.x == virtualAddress &&
                meta.w == dispatchThreadId.z;
        }
        if (!ownerMatches)
        {
            InterlockedAdd(statsBuffer[0].pageTableOwnerMismatchCount, 1u);
            if ((pageEntry & kVsmContentValidMask) != 0u)
            {
                InterlockedAdd(
                    statsBuffer[0].contentValidOwnerMismatchCount,
                    1u);
            }
        }
        else if (!capturePreAllocateState &&
            (pageEntry & kVsmContentValidMask) != 0u &&
            (pageMetadata[physicalPageIndex].meta.y &
                kVsmClearEpochPendingMask) != 0u)
        {
            InterlockedAdd(
                statsBuffer[0].syntheticEmptyValidPageCount,
                1u);
        }
    }

    if (capturePreAllocateState)
    {
        VsmStatsIncrementPreAllocateNonZero(statsBuffer, dispatchThreadId.z);
        if (isDirty)
        {
            VsmStatsIncrementPreAllocateDirty(statsBuffer, dispatchThreadId.z);
        }
    }
    else
    {
        VsmStatsIncrementNonZero(statsBuffer, dispatchThreadId.z);
        if (wasVisited)
        {
            VsmStatsIncrementVisited(statsBuffer, dispatchThreadId.z);
            if (isDirty)
            {
                VsmStatsIncrementVisitedDirty(statsBuffer, dispatchThreadId.z);
            }
        }
        if (isAllocated)
        {
            VsmStatsIncrementAllocated(statsBuffer, dispatchThreadId.z);
        }
        if (isDirty)
        {
            VsmStatsIncrementDirty(statsBuffer, dispatchThreadId.z);
        }
    }
}

// The VSM's own small utilities: a buffer fill and indirect dispatch arguments from a counter.
[shader("compute")]
[numthreads(64, 1, 1)]
void VsmClearUintBufferCSMain(uint3 dtid : SV_DispatchThreadID)
{
    if (dtid.x >= VSM_CLEAR_UINT_BUFFER_COUNT)
    {
        return;
    }

    RWStructuredBuffer<uint> outBuffer = ResourceDescriptorHeap[VSM_CLEAR_UINT_BUFFER_DESCRIPTOR_INDEX];
    outBuffer[dtid.x] = VSM_CLEAR_UINT_BUFFER_VALUE;
}

[shader("compute")]
[numthreads(1, 1, 1)]
void VsmBuildDispatchArgsCSMain()
{
    StructuredBuffer<uint> sourceCounterBuffer = ResourceDescriptorHeap[VSM_BUILD_DISPATCH_ARGS_SOURCE_COUNTER_DESCRIPTOR_INDEX];
    RWStructuredBuffer<VsmDispatchIndirectCommand> indirectArgsBuffer = ResourceDescriptorHeap[VSM_BUILD_DISPATCH_ARGS_OUTPUT_DESCRIPTOR_INDEX];

    const uint threadsPerGroup = max(VSM_BUILD_DISPATCH_ARGS_THREADS_PER_GROUP, 1u);
    const uint workItemCount = min(sourceCounterBuffer[0], VSM_BUILD_DISPATCH_ARGS_MAX_WORK_ITEM_COUNT);
    indirectArgsBuffer[0].dispatchX = (workItemCount + threadsPerGroup - 1u) / threadsPerGroup;
    indirectArgsBuffer[0].dispatchY = 1u;
    indirectArgsBuffer[0].dispatchZ = 1u;
}

[shader("compute")]
[numthreads(64, 1, 1)]
void VsmClearUint2BufferCSMain(uint3 dtid : SV_DispatchThreadID)
{
    if (dtid.x >= VSM_CLEAR_UINT_BUFFER_COUNT)
    {
        return;
    }
    RWStructuredBuffer<uint2> outBuffer = ResourceDescriptorHeap[VSM_CLEAR_UINT_BUFFER_DESCRIPTOR_INDEX];
    outBuffer[dtid.x] = uint2(VSM_CLEAR_UINT_BUFFER_VALUE, VSM_CLEAR_UINT_BUFFER_VALUE);
}
