#ifndef VSM_PAGE_MANAGEMENT_HLSLI
#define VSM_PAGE_MANAGEMENT_HLSLI

// The virtual shadow map's page-management helpers and buffer layouts: shared by its kernels (vsmPageManagement.hlsl)
// and by the writers that feed page invalidation and completion (ClusterLOD/clodVsmWriter.hlsl).

#include "ORGModuleServices/Modules/orgModuleAbi.hlsli"
#include "VsmShaders/vsmClipmap.hlsli"
#include "VsmShaders/vsmDepth.hlsli"
#include "VsmShaders/vsmWave.hlsli"

// An indirect dispatch's arguments (vsm::DispatchIndirectCommand).
struct VsmDispatchIndirectCommand
{
    uint dispatchX;
    uint dispatchY;
    uint dispatchZ;
};
#include "VsmShaders/VSM/RootConstants/vsmDeduplicatePredictedPagesRootConstants.h"
#include "VsmShaders/VSM/RootConstants/vsmExpandPredictedPagesRootConstants.h"
#include "VsmShaders/VSM/RootConstants/vsmInvalidateRootConstants.h"
#include "VsmShaders/VSM/RootConstants/vsmMarkBlocksRootConstants.h"

struct VsmBoundsInvalidationInput
{
    float4 centerRadius;
    uint clipmapMask;
    uint providerLabel;
    // CasterMobility in VsmTypes.h.
    uint mobility;
    uint pad;
};

static const uint kVsmBoundsMobilitySkinnedOrDeformable = 1u;

// Writer keys: dependencyKey and casterKey are chosen by the writer; the VSM only hashes, compares and returns them.
// dependencyKey names what a page's content depends on (a page is reported back per key when it may be upgraded);
// casterKey names the caster, and only its low 28 bits are kept.
struct VsmPredictiveInvalidationCandidate
{
    float4 worldCenterAndRadius;
    uint shadowClipmapIndex;
    uint dependencyKey;
    uint casterKey;
    uint observedFrameIndex;
};

struct VsmPredictedRawPage
{
    uint dependencyKey;
    uint physicalClipmapVirtualLow;
    uint virtualHighAndInstance;
    uint allocationGeneration;
    uint contentGeneration;
};

struct VsmPredictedPage
{
    uint dependencyKey;
    uint physicalClipmapVirtualLow;
    uint virtualHighAndInstance;
    uint allocationGeneration;
    uint contentGeneration;
};

uint VsmPredictedPhysicalPageIndex(VsmPredictedRawPage page)
{
    return page.physicalClipmapVirtualLow & 0x3fffu;
}

// The slice: 5 bits here, the high 3 in virtualHighAndInstance bits 1-3 (the instance starts at bit 4).
uint VsmPredictedClipmapIndex(VsmPredictedRawPage page)
{
    return ((page.physicalClipmapVirtualLow >> 14u) & 0x1fu) |
        (((page.virtualHighAndInstance >> 1u) & 0x7u) << 5u);
}

uint VsmPredictedVirtualAddress(VsmPredictedRawPage page)
{
    return ((page.physicalClipmapVirtualLow >> 19u) & 0x1fffu) |
        ((page.virtualHighAndInstance & 1u) << 13u);
}

struct VsmUpgradeInvalidationInput
{
    uint physicalPageIndex;
    uint allocationGeneration;
    uint contentGeneration;
    uint ownerClipmapIndex;
    uint ownerVirtualAddress;
    uint dependencyKey;
    uint residencyGeneration;
    uint pad0;
};

static const uint kVsmInvalidationFlagUsePreviousBounds = 0x1u;

static const uint kVsmInvalidationFlagUseCurrentBounds = 0x2u;

static const uint kVsmInvalidationStatsReasonPredictive = 0x1u;

static const uint kVsmInvalidationStatsReasonCurrentBounds = 0x2u;

static const uint kVsmInvalidationStatsReasonPreviousBounds = 0x4u;

static const uint kVsmPredictiveCandidateCapacity = (1u << 16);

static const uint kVsmPredictiveRawPageCapacity = (1u << 20);

static const uint kVsmFallbackDependencyHashCapacity = (1u << 17);

static const uint kVsmPredictedPageEntriesPerClipmap =
    kVsmMaxPageTableResolution * kVsmMaxPageTableResolution;

static const uint kVsmPredictedPageListCapacity =
    (1u << 16);

static const uint kVsmPredictedPageBitsetWordCount =
    (kVsmPredictedPageListCapacity + 31u) / 32u;

groupshared uint gVsmShouldClearPage;

groupshared uint gVsmShouldClearDynamicPage;

groupshared uint gVsmInitializeDynamicFromStatic;

groupshared uint gVsmDynamicClipmapIndex;

groupshared float gVsmCachedViewTranslationZ;

groupshared float gVsmCurrentViewTranslationZ;

groupshared uint gVsmShouldComposePage;

groupshared uint gVsmMarkTileHasGeometry;

groupshared uint gVsmMarkTileMinDepthBits;

groupshared uint gVsmMarkTileMaxDepthBits;

groupshared uint gVsmMarkTileDepthBins;

float VsmMaxAxisScale_RowVector(float4x4 M)
{
    float3 ax = float3(M[0][0], M[0][1], M[0][2]);
    float3 ay = float3(M[1][0], M[1][1], M[1][2]);
    float3 az = float3(M[2][0], M[2][1], M[2][2]);
    return max(length(ax), max(length(ay), length(az)));
}

bool VsmShouldClearWrappedPage(int2 wrappedPageCoords, int clearOffsetX, int clearOffsetY, uint pageTableResolution)
{
    const int resolution = (int)pageTableResolution;
    if (resolution <= 0)
    {
        return false;
    }

    return
        ((clearOffsetX > 0) && (wrappedPageCoords.x < clearOffsetX)) ||
        ((clearOffsetX < 0) && (wrappedPageCoords.x > resolution + (clearOffsetX - 1))) ||
        ((clearOffsetY > 0) && (wrappedPageCoords.y < clearOffsetY)) ||
        ((clearOffsetY < 0) && (wrappedPageCoords.y > resolution + (clearOffsetY - 1)));
}

uint VsmUnwrapPageCoord(uint wrappedCoord, uint offset, uint pageTableResolution)
{
    const uint wrappedOffset = pageTableResolution > 0u ? (offset % pageTableResolution) : 0u;
    return pageTableResolution > 0u
        ? ((wrappedCoord + wrappedOffset) % pageTableResolution)
        : 0u;
}

uint2 VsmUnwrappedPageCoords(
    uint2 wrappedPageCoords,
    VsmClipmapInfo clipmapInfo)
{
    return uint2(
        VsmUnwrapPageCoord(wrappedPageCoords.x, clipmapInfo.pageOffsetX, kVsmMaxPageTableResolution),
        VsmUnwrapPageCoord(wrappedPageCoords.y, clipmapInfo.pageOffsetY, kVsmMaxPageTableResolution));
}

#define VSM_STATS_INCREMENT(field, clipmapIndex) \
    switch (clipmapIndex) \
    { \
    case 0u: InterlockedAdd(statsBuffer[0].field[0], 1u); break; \
    case 1u: InterlockedAdd(statsBuffer[0].field[1], 1u); break; \
    case 2u: InterlockedAdd(statsBuffer[0].field[2], 1u); break; \
    case 3u: InterlockedAdd(statsBuffer[0].field[3], 1u); break; \
    case 4u: InterlockedAdd(statsBuffer[0].field[4], 1u); break; \
    case 5u: InterlockedAdd(statsBuffer[0].field[5], 1u); break; \
    case 6u: InterlockedAdd(statsBuffer[0].field[6], 1u); break; \
    case 7u: InterlockedAdd(statsBuffer[0].field[7], 1u); break; \
    case 8u: InterlockedAdd(statsBuffer[0].field[8], 1u); break; \
    case 9u: InterlockedAdd(statsBuffer[0].field[9], 1u); break; \
    case 10u: InterlockedAdd(statsBuffer[0].field[10], 1u); break; \
    case 11u: InterlockedAdd(statsBuffer[0].field[11], 1u); break; \
    case 12u: InterlockedAdd(statsBuffer[0].field[12], 1u); break; \
    case 13u: InterlockedAdd(statsBuffer[0].field[13], 1u); break; \
    case 14u: InterlockedAdd(statsBuffer[0].field[14], 1u); break; \
    case 15u: InterlockedAdd(statsBuffer[0].field[15], 1u); break; \
    default: break; \
    }

void VsmStatsIncrementSelected(RWStructuredBuffer<VsmStats> statsBuffer, uint clipmapIndex)
{
    VSM_STATS_INCREMENT(selectedPixels, clipmapIndex);
}

void VsmStatsIncrementProjectionRejected(RWStructuredBuffer<VsmStats> statsBuffer, uint clipmapIndex)
{
    VSM_STATS_INCREMENT(projectionRejectedPixels, clipmapIndex);
}

void VsmStatsIncrementRequestedPages(RWStructuredBuffer<VsmStats> statsBuffer, uint clipmapIndex)
{
    VSM_STATS_INCREMENT(requestedPages, clipmapIndex);
}

void VsmStatsIncrementNonZero(RWStructuredBuffer<VsmStats> statsBuffer, uint clipmapIndex)
{
    VSM_STATS_INCREMENT(nonZeroPageTableEntries, clipmapIndex);
}

void VsmStatsIncrementPreAllocateNonZero(RWStructuredBuffer<VsmStats> statsBuffer, uint clipmapIndex)
{
    VSM_STATS_INCREMENT(preAllocateNonZeroPageTableEntries, clipmapIndex);
}

void VsmStatsIncrementAllocated(RWStructuredBuffer<VsmStats> statsBuffer, uint clipmapIndex)
{
    switch (clipmapIndex)
    {
    case 0u: InterlockedAdd(statsBuffer[0].allocatedPageTableEntries[0], 1u); break;
    case 1u: InterlockedAdd(statsBuffer[0].allocatedPageTableEntries[1], 1u); break;
    case 2u: InterlockedAdd(statsBuffer[0].allocatedPageTableEntries[2], 1u); break;
    case 3u: InterlockedAdd(statsBuffer[0].allocatedPageTableEntries[3], 1u); break;
    case 4u: InterlockedAdd(statsBuffer[0].allocatedPageTableEntries[4], 1u); break;
    case 5u: InterlockedAdd(statsBuffer[0].allocatedPageTableEntries[5], 1u); break;
    }
}

void VsmWaveReserveRequestSlot(
    RWStructuredBuffer<uint> allocationCountBuffer,
    uint capacity,
    bool contributes,
    out uint slot,
    out bool valid)
{
    slot = 0u;
    valid = false;

    const uint4 mask = WaveActiveBallot(contributes);
    const uint count = VsmCountBits128(mask);
    if (count == 0u || !contributes)
    {
        return;
    }

    const uint leaderLane = VsmFirstLaneFromMask(mask);
    const uint laneRank = VsmLaneRankInGroup(mask, WaveGetLaneIndex());

    uint baseSlot = 0u;
    if (WaveGetLaneIndex() == leaderLane)
    {
        InterlockedAdd(allocationCountBuffer[0], count, baseSlot);
    }
    baseSlot = WaveReadLaneAt(baseSlot, leaderLane);

    slot = baseSlot + laneRank;
    valid = slot < capacity;
}

void VsmWaveReservePageListSlot(
    RWStructuredBuffer<uint4> pageListHeader,
    uint componentIndex,
    uint capacity,
    bool contributes,
    out uint slot,
    out bool valid)
{
    slot = 0u;
    valid = false;

    const uint4 mask = WaveActiveBallot(contributes);
    const uint count = VsmCountBits128(mask);
    if (count == 0u || !contributes)
    {
        return;
    }

    const uint leaderLane = VsmFirstLaneFromMask(mask);
    const uint laneRank = VsmLaneRankInGroup(mask, WaveGetLaneIndex());

    uint baseSlot = 0u;
    if (WaveGetLaneIndex() == leaderLane)
    {
        switch (componentIndex)
        {
        case 0u:
            InterlockedAdd(pageListHeader[0].x, count, baseSlot);
            break;
        case 1u:
            InterlockedAdd(pageListHeader[0].y, count, baseSlot);
            break;
        default:
            break;
        }
    }
    baseSlot = WaveReadLaneAt(baseSlot, leaderLane);

    slot = baseSlot + laneRank;
    valid = slot < capacity;
}

void VsmStatsIncrementDirty(RWStructuredBuffer<VsmStats> statsBuffer, uint clipmapIndex)
{
    VSM_STATS_INCREMENT(dirtyPageTableEntries, clipmapIndex);
}

void VsmStatsIncrementPreAllocateDirty(RWStructuredBuffer<VsmStats> statsBuffer, uint clipmapIndex)
{
    VSM_STATS_INCREMENT(preAllocateDirtyPageTableEntries, clipmapIndex);
}

void VsmStatsIncrementClearedUnwrittenDirty(RWStructuredBuffer<VsmStats> statsBuffer, uint clipmapIndex)
{
    VSM_STATS_INCREMENT(clearedUnwrittenDirtyPages, clipmapIndex);
}

void VsmStatsIncrementVisited(RWStructuredBuffer<VsmStats> statsBuffer, uint clipmapIndex)
{
    VSM_STATS_INCREMENT(visitedPageTableEntries, clipmapIndex);
}

void VsmStatsIncrementVisitedDirty(RWStructuredBuffer<VsmStats> statsBuffer, uint clipmapIndex)
{
    VSM_STATS_INCREMENT(visitedDirtyPageTableEntries, clipmapIndex);
}

void VsmStatsIncrementPredictiveInvalidated(RWStructuredBuffer<VsmStats> statsBuffer, uint clipmapIndex)
{
    VSM_STATS_INCREMENT(predictiveInvalidatedPageTableEntries, clipmapIndex);
}

void VsmStatsIncrementInvalidatedCurrentBounds(RWStructuredBuffer<VsmStats> statsBuffer, uint clipmapIndex)
{
    VSM_STATS_INCREMENT(invalidatedCurrentBoundsPageTableEntries, clipmapIndex);
}

void VsmStatsIncrementInvalidatedPreviousBounds(RWStructuredBuffer<VsmStats> statsBuffer, uint clipmapIndex)
{
    VSM_STATS_INCREMENT(invalidatedPreviousBoundsPageTableEntries, clipmapIndex);
}

void VsmStatsIncrementInvalidatedByReason(
    RWStructuredBuffer<VsmStats> statsBuffer,
    uint clipmapIndex,
    uint reasonFlags)
{
    if ((reasonFlags & kVsmInvalidationStatsReasonPredictive) != 0u)
    {
        VsmStatsIncrementPredictiveInvalidated(statsBuffer, clipmapIndex);
    }
    if ((reasonFlags & kVsmInvalidationStatsReasonCurrentBounds) != 0u)
    {
        VsmStatsIncrementInvalidatedCurrentBounds(statsBuffer, clipmapIndex);
    }
    if ((reasonFlags & kVsmInvalidationStatsReasonPreviousBounds) != 0u)
    {
        VsmStatsIncrementInvalidatedPreviousBounds(statsBuffer, clipmapIndex);
    }
}

float3 VsmProjectWorldToShadowProjected(float3 positionWS, row_major matrix shadowViewProjection);

void VsmStatsIncrementSetupWrappedClear(RWStructuredBuffer<VsmStats> statsBuffer, uint clipmapIndex)
{
    VSM_STATS_INCREMENT(setupWrappedClearedPageTableEntries, clipmapIndex);
}

void VsmStatsIncrementSetupStaleDirtyClear(RWStructuredBuffer<VsmStats> statsBuffer, uint clipmapIndex)
{
    VSM_STATS_INCREMENT(setupStaleDirtyClearedPageTableEntries, clipmapIndex);
}

void VsmStatsIncrementMarkResidentCleanHit(RWStructuredBuffer<VsmStats> statsBuffer, uint clipmapIndex)
{
    VSM_STATS_INCREMENT(markResidentCleanHits, clipmapIndex);
}

void VsmStatsIncrementMarkResidentDirtyHit(RWStructuredBuffer<VsmStats> statsBuffer, uint clipmapIndex)
{
    VSM_STATS_INCREMENT(markResidentDirtyHits, clipmapIndex);
}

// Counts a needed page the automatic LOD bias cannot reduce.
void VsmStatsCountUnbiasablePage(RWStructuredBuffer<VsmStats> statsBuffer, uint slice, uint activeClipmapCount)
{
    if (slice >= kVsmFirstLocalSlice)
    {
        InterlockedAdd(statsBuffer[0].localPageCount, 1u);
    }
    else if (slice + 1u >= activeClipmapCount)
    {
        InterlockedAdd(statsBuffer[0].coarsestClipPageCount, 1u);
    }
}

// The pages the frame's receivers need: those resident and marked (neither free nor reusable when the page lists were built) and
// those requested, without the excluded ones.
uint VsmNeededPageCount(VsmStats previousStats, uint physicalPageCount, uint excludedPageCount)
{
    const uint availablePageCount = min(
        previousStats.freePhysicalPageCount + previousStats.reusablePhysicalPageCount, physicalPageCount);
    const uint neededPageCount = physicalPageCount - availablePageCount + previousStats.allocationRequestCount;
    return neededPageCount - min(neededPageCount, excludedPageCount);
}

// neededPageCount over the pages of the pool that takenPageCount leaves. At least an eighth of the pool counts as left: when the
// others fill it by themselves, no bias makes the rest fit, and blurring the sun beyond that share gains nothing.
float VsmLoadOfRemainingPages(uint neededPageCount, uint takenPageCount, uint physicalPageCount)
{
    const uint remainingPageCount = max(
        physicalPageCount - min(takenPageCount, physicalPageCount), max(physicalPageCount / 8u, 1u));
    return (float)neededPageCount / (float)remainingPageCount;
}

// The sun's needed pages over those the local faces leave. Above 1 they do not fit.
float VsmAllocationPercentage(VsmStats previousStats, uint physicalPageCount)
{
    return VsmLoadOfRemainingPages(
        VsmNeededPageCount(previousStats, physicalPageCount, previousStats.localPageCount),
        previousStats.localPageCount,
        physicalPageCount);
}

// The same for the pages a higher bias still makes fewer: those of the coarsest clip count as taken. Judging these keeps the bias
// from climbing once it has no effect. At most 1 whenever VsmAllocationPercentage is.
float VsmBiasableAllocationPercentage(VsmStats previousStats, uint physicalPageCount)
{
    const uint unbiasablePageCount = previousStats.localPageCount + previousStats.coarsestClipPageCount;
    return VsmLoadOfRemainingPages(
        VsmNeededPageCount(previousStats, physicalPageCount, unbiasablePageCount),
        unbiasablePageCount,
        physicalPageCount);
}

// How much to add to the bias the load was measured with, to bring pages that do not fit down to the target load. Pages that fit
// need none, however full the pool is.
float VsmPressureFeedbackLodBias(float allocationPercentage, float autoLodBiasScale)
{
    const float positiveScale = max(autoLodBiasScale, 0.0f);
    if (positiveScale <= 0.0f || allocationPercentage <= 1.0f)
    {
        return 0.0f;
    }

    const float targetAllocationPercentage = 0.8f;
    const float allocationRatio = max(allocationPercentage / targetAllocationPercentage, 0.0001f);
    return min(max(log2(allocationRatio), 0.0f) * positiveScale, 8.0f);
}

float VsmSmoothPressureLodBias(
    float previousSmoothedPressureLodBias,
    float targetPressureLodBias,
    float allocationPercentage,
    uint markRequestOverflowCount,
    uint framesSinceOverBudget)
{
    const float previousBias = max(previousSmoothedPressureLodBias, 0.0f);
    const float targetBias = max(targetPressureLodBias, 0.0f);
    const float delta = targetBias - previousBias;
    const float deadZone = 0.02f;
    if (abs(delta) <= deadZone)
    {
        return previousBias;
    }

    const float targetAllocationPercentage = 0.8f;
    const float recoveryAllocationPercentage = 0.5f;
    const float rampUpAlpha = 0.6f;
    const float rampDownAlpha = 0.02f;
    const uint rampDownHoldFrames = 32u;
    const bool overflowed = markRequestOverflowCount > 0u;
    const bool overBudget = overflowed || allocationPercentage >= targetAllocationPercentage;
    const bool recoverySafe = !overflowed && allocationPercentage <= recoveryAllocationPercentage;

    if (targetBias > previousBias)
    {
        return clamp(lerp(previousBias, targetBias, rampUpAlpha), 0.0f, 8.0f);
    }

    if (overBudget || !recoverySafe || framesSinceOverBudget < rampDownHoldFrames)
    {
        return previousBias;
    }

    return clamp(lerp(previousBias, targetBias, rampDownAlpha), 0.0f, 8.0f);
}

#undef VSM_STATS_INCREMENT

float3 VsmWorldSpaceFromScreenUv(float2 screenUv, float linearDepth, VsmMainCameraInfo camera)
{
    const float2 ndc = float2(screenUv.x * 2.0f - 1.0f, (1.0f - screenUv.y) * 2.0f - 1.0f);
    const float4 clipPos = float4(ndc, 1.0f, 1.0f);
    const float4 viewPosH = mul(clipPos, camera.projectionInverse);
    const float3 positionVS = viewPosH.xyz * linearDepth;
    return mul(float4(positionVS, 1.0f), camera.viewInverse).xyz;
}

float3 VsmProjectWorldToShadowProjected(float3 positionWS, row_major matrix shadowViewProjection)
{
    const float4 shadowClip = mul(float4(positionWS, 1.0f), shadowViewProjection);
    const float safeW = max(abs(shadowClip.w), 1.0e-6f);
    return shadowClip.xyz / safeW;
}

float4 VsmDirectionalShadowPageViewRow(VsmSliceCamera shadowCamera)
{
    return float4(
        shadowCamera.view[3][0],
        shadowCamera.view[3][1],
        shadowCamera.view[3][2],
        shadowCamera.view[3][3]);
}

void VsmMarkVirtualShadowWrappedPage(
    uint2 wrappedPageCoords,
    uint clipmapIndex,
    uint pageTableResolution,
    uint maxRequestCount,
    uint activeClipmapCount,
    uint absolutePageTag,
    RWStructuredBuffer<uint4> allocationRequests,
    RWStructuredBuffer<uint> allocationCountBuffer,
    RWTexture2DArray<uint> pageTable,
    RWStructuredBuffer<uint> dirtyFlags,
    RWStructuredBuffer<VsmPhysicalPageInfo> physicalPageInfo,
    RWStructuredBuffer<VsmStats> statsBuffer)
{
    const uint3 pageCoords = uint3(wrappedPageCoords, clipmapIndex);
    const uint virtualAddress = wrappedPageCoords.y * pageTableResolution + wrappedPageCoords.x;

    const uint currentPageState = pageTable[pageCoords];
    if ((currentPageState & kVsmAllocatedMask) != 0u)
    {
        VsmStatsCountUnbiasablePage(statsBuffer, clipmapIndex, activeClipmapCount);
        const uint physicalPageIndex =
            currentPageState &
            kVsmPhysicalPageIndexMask;
        const uint cachedAbsolutePageTag =
            asuint(physicalPageInfo[physicalPageIndex].view.w);
        const bool absolutePageChanged =
            cachedAbsolutePageTag != absolutePageTag;
        uint ignoredVisited = 0u;
        InterlockedOr(
            pageTable[pageCoords],
            kVsmVisitedMask |
                (absolutePageChanged ? kVsmDirtyMask : 0u),
            ignoredVisited);
        if (absolutePageChanged)
        {
            // This wrapped table coordinate now represents a different
            // absolute clipmap page. Never expose the previous contents under
            // the new semantic tag while the rerender is budget-deferred.
            uint ignoredValid = 0u;
            InterlockedAnd(
                pageTable[pageCoords],
                ~kVsmContentValidMask,
                ignoredValid);
            InterlockedOr(
                dirtyFlags[physicalPageIndex >> 5u],
                1u << (physicalPageIndex & 31u));
            InterlockedAdd(
                statsBuffer[0].markResidentTagMismatchCount,
                1u);
            VsmStatsIncrementMarkResidentDirtyHit(
                statsBuffer,
                clipmapIndex);
        }
        else if ((currentPageState & kVsmDirtyMask) != 0u)
        {
            VsmStatsIncrementMarkResidentDirtyHit(statsBuffer, clipmapIndex);
            InterlockedOr(dirtyFlags[physicalPageIndex >> 5u], 1u << (physicalPageIndex & 31u));
        }
        else
        {
            VsmStatsIncrementMarkResidentCleanHit(statsBuffer, clipmapIndex);
        }
        return;
    }

    if ((currentPageState & kVsmDirtyMask) != 0u)
    {
        uint ignoredVisited = 0u;
        InterlockedOr(pageTable[pageCoords], kVsmVisitedMask, ignoredVisited);
        return;
    }

    uint previousPageState = 0u;
    InterlockedOr(pageTable[pageCoords], kVsmDirtyMask | kVsmVisitedMask, previousPageState);
    if ((previousPageState & kVsmAllocatedMask) != 0u)
    {
        const uint physicalPageIndex = previousPageState & kVsmPhysicalPageIndexMask;
        InterlockedOr(dirtyFlags[physicalPageIndex >> 5u], 1u << (physicalPageIndex & 31u));
        return;
    }

    if ((previousPageState & kVsmDirtyMask) != 0u)
    {
        return;
    }

    // Before the overflow check, as the request count includes the requests that overflow.
    VsmStatsCountUnbiasablePage(statsBuffer, clipmapIndex, activeClipmapCount);
    uint requestIndex = 0u;
    bool requestIndexValid = false;
    VsmWaveReserveRequestSlot(
        allocationCountBuffer,
        maxRequestCount,
        true,
        requestIndex,
        requestIndexValid);

    const bool requestOverflowed = !requestIndexValid;
    const uint4 overflowMask = WaveActiveBallot(requestOverflowed);
    const uint overflowCount = VsmCountBits128(overflowMask);
    if (overflowCount > 0u)
    {
        const uint overflowLeader = VsmFirstLaneFromMask(overflowMask);
        if (WaveGetLaneIndex() == overflowLeader)
        {
            InterlockedAdd(statsBuffer[0].markRequestOverflowCount, overflowCount);
        }
    }

    if (requestOverflowed)
    {
        uint ignored = 0u;
        InterlockedAnd(pageTable[pageCoords], ~(kVsmDirtyMask | kVsmVisitedMask), ignored);
        return;
    }

    allocationRequests[requestIndex] = uint4(
        virtualAddress,
        clipmapIndex,
        activeClipmapCount - clipmapIndex,
        absolutePageTag);
    VsmStatsIncrementRequestedPages(statsBuffer, clipmapIndex);
}

bool VsmInvalidateVirtualShadowWrappedPage(
    uint2 wrappedPageCoords,
    uint clipmapIndex,
    uint pageTableResolution,
    uint frameIndex,
    float4 directionalPageViewRow,
    RWTexture2DArray<uint> pageTable,
    RWStructuredBuffer<uint> dirtyFlags,
    RWStructuredBuffer<VsmPhysicalPageInfo> pageMetadata,
    RWStructuredBuffer<VsmStats> statsBuffer,
    uint reasonFlags)
{
    (void)frameIndex;
    (void)directionalPageViewRow;
    (void)dirtyFlags;

    const uint3 pageCoords = uint3(wrappedPageCoords, clipmapIndex);
    uint previousPageState = 0u;
    InterlockedAnd(pageTable[pageCoords], 0u, previousPageState);
    if ((previousPageState & kVsmAllocatedMask) == 0u)
    {
        return false;
    }

    const uint physicalPageIndex = previousPageState & kVsmPhysicalPageIndexMask;
    const uint allocationGeneration =
        VsmPhysicalPageAllocationGeneration(pageMetadata[physicalPageIndex].meta.z);
    pageMetadata[physicalPageIndex].meta = uint4(
        0u,
        0u,
        VsmPhysicalPageMetadataFlags(allocationGeneration, false),
        0u);
    pageMetadata[physicalPageIndex].view = 0.0f.xxxx;
    VsmStatsIncrementInvalidatedByReason(statsBuffer, clipmapIndex, reasonFlags);
    return true;
}

bool VsmProjectSphereToShadowUvBounds(float3 centerWS, float radiusWS, VsmSliceCamera shadowCamera, out float2 uvMin, out float2 uvMax)
{
    float2 ndcMin = 1.0e30f.xx;
    float2 ndcMax = -1.0e30f.xx;
    [unroll]
    for (uint cornerIndex = 0u; cornerIndex < 8u; ++cornerIndex)
    {
        const float3 cornerOffset = float3(
            (cornerIndex & 1u) != 0u ? radiusWS : -radiusWS,
            (cornerIndex & 2u) != 0u ? radiusWS : -radiusWS,
            (cornerIndex & 4u) != 0u ? radiusWS : -radiusWS);
        const float4 clipCorner =
            mul(float4(centerWS + cornerOffset, 1.0f), shadowCamera.viewProjection);
        const float2 ndcCorner = VsmSliceCameraIsOrtho(shadowCamera)
            ? clipCorner.xy
            : clipCorner.xy / max(abs(clipCorner.w), 1.0e-6f);
        ndcMin = min(ndcMin, ndcCorner);
        ndcMax = max(ndcMax, ndcCorner);
    }

    if (ndcMax.x < -1.0f || ndcMin.x > 1.0f ||
        ndcMax.y < -1.0f || ndcMin.y > 1.0f)
    {
        uvMin = 0.0f.xx;
        uvMax = 0.0f.xx;
        return false;
    }

    ndcMin = clamp(ndcMin, -1.0f.xx, 1.0f.xx);
    ndcMax = clamp(ndcMax, -1.0f.xx, 1.0f.xx);
    uvMin = float2(ndcMin.x * 0.5f + 0.5f, 1.0f - (ndcMax.y * 0.5f + 0.5f));
    uvMax = float2(ndcMax.x * 0.5f + 0.5f, 1.0f - (ndcMin.y * 0.5f + 0.5f));
    return true;
}

uint VsmWrappedVirtualAddress(uint2 wrappedPageCoords, uint pageTableResolution)
{
    return wrappedPageCoords.x + wrappedPageCoords.y * pageTableResolution;
}

void VsmAppendVirtualShadowPredictedRawPage(
    uint2 wrappedPageCoords,
    VsmClipmapInfo clipmapInfo,
    uint dependencyKey,
    uint casterKey,
    uint pageEntry,
    uint4 pageMeta,
    RWStructuredBuffer<VsmPredictedRawPage> rawPages,
    RWStructuredBuffer<uint> rawPageCount)
{
    uint rawPageIndex = 0u;
    InterlockedAdd(rawPageCount[0], 1u, rawPageIndex);
    if (rawPageIndex < kVsmPredictiveRawPageCapacity)
    {
        VsmPredictedRawPage rawPage;
        rawPage.dependencyKey = dependencyKey;
        const uint physicalPageIndex =
            pageEntry & kVsmPhysicalPageIndexMask;
        const uint clipmapIndex = clipmapInfo.pageTableLayer;
        const uint virtualAddress =
            VsmWrappedVirtualAddress(
                wrappedPageCoords,
                kVsmMaxPageTableResolution);
        rawPage.physicalClipmapVirtualLow =
            (physicalPageIndex & 0x3fffu) |
            ((clipmapIndex & 0x1fu) << 14u) |
            ((virtualAddress & 0x1fffu) << 19u);
        rawPage.virtualHighAndInstance =
            ((virtualAddress >> 13u) & 1u) |
            (((clipmapIndex >> 5u) & 0x7u) << 1u) |
            (casterKey << 4u);
        rawPage.allocationGeneration =
            VsmPhysicalPageAllocationGeneration(pageMeta.z);
        rawPage.contentGeneration = pageMeta.y;
        rawPages[rawPageIndex] = rawPage;
    }
}

uint VsmPredictedPageKey(VsmPredictedRawPage rawPage)
{
    return VsmPredictedClipmapIndex(rawPage) *
        kVsmPredictedPageEntriesPerClipmap +
        VsmPredictedVirtualAddress(rawPage);
}

// A sphere's uv bounds in a local light face, false when the face cannot see it. Bounds that reach across the face's
// near plane cover the whole face.
bool VsmProjectSphereToLocalFaceUvBounds(
    float3 centerWS,
    float radiusWS,
    VsmSliceCamera faceCamera,
    out float2 uvMin,
    out float2 uvMax)
{
    uvMin = 0.0f.xx;
    uvMax = 1.0f.xx;
    uint behindCount = 0u;
    float2 ndcMin = 1.0e30f.xx;
    float2 ndcMax = -1.0e30f.xx;
    [unroll]
    for (uint cornerIndex = 0u; cornerIndex < 8u; ++cornerIndex)
    {
        const float3 cornerOffset = float3(
            (cornerIndex & 1u) != 0u ? radiusWS : -radiusWS,
            (cornerIndex & 2u) != 0u ? radiusWS : -radiusWS,
            (cornerIndex & 4u) != 0u ? radiusWS : -radiusWS);
        const float4 clip = mul(float4(centerWS + cornerOffset, 1.0f), faceCamera.viewProjection);
        if (clip.w <= 1.0e-6f || clip.z < 0.0f)
        {
            ++behindCount;
            continue;
        }
        ndcMin = min(ndcMin, clip.xy / clip.w);
        ndcMax = max(ndcMax, clip.xy / clip.w);
    }
    if (behindCount != 0u)
    {
        return behindCount != 8u;
    }
    if (ndcMax.x < -1.0f || ndcMin.x > 1.0f || ndcMax.y < -1.0f || ndcMin.y > 1.0f)
    {
        return false;
    }
    ndcMin = clamp(ndcMin, -1.0f.xx, 1.0f.xx);
    ndcMax = clamp(ndcMax, -1.0f.xx, 1.0f.xx);
    uvMin = float2(ndcMin.x * 0.5f + 0.5f, 0.5f - ndcMax.y * 0.5f);
    uvMax = float2(ndcMax.x * 0.5f + 0.5f, 0.5f - ndcMin.y * 0.5f);
    return true;
}

// Invalidates the pages a sphere touches in every mip of every local light face within the light's range. A face with a
// dynamic layer redraws its skinned and deforming casters there every frame, so their movement leaves its cached pages valid:
// walking them would cost up to 21845 pages a face for every such caster.
void VsmInvalidateLocalFacesSphere(
    float3 centerWS,
    float radiusWS,
    uint mobility,
    uint localFaceCount,
    uint frameIndex,
    uint reasonFlags,
    StructuredBuffer<VsmSliceCamera> shadowCameras,
    StructuredBuffer<VsmClipmapInfo> clipmapInfos,
    RWTexture2DArray<uint> pageTable,
    RWStructuredBuffer<uint> dirtyFlags,
    RWStructuredBuffer<VsmPhysicalPageInfo> pageMetadata,
    RWStructuredBuffer<VsmStats> statsBuffer)
{
    [loop]
    for (uint face = 0u; face < min(localFaceCount, kVsmMaxLocalFaceCount); ++face)
    {
        const uint slice = kVsmFirstLocalSlice + face * kVsmLocalSlicesPerFace;
        const VsmClipmapInfo info = clipmapInfos[slice];
        if (!VsmClipmapIsValid(info) || !VsmClipmapIsLocal(info))
        {
            continue;
        }
        if (mobility == kVsmBoundsMobilitySkinnedOrDeformable && (info.flags & kVsmClipmapDynamicSkinnedFlag) != 0u)
        {
            continue;
        }
        const float3 lightPosition = float3(info.worldOriginX, info.worldOriginY, info.worldOriginZ);
        if (distance(centerWS, lightPosition) > info.depthNear + info.depthRange + radiusWS)
        {
            continue;
        }
        float2 uvMin;
        float2 uvMax;
        if (!VsmProjectSphereToLocalFaceUvBounds(centerWS, radiusWS, shadowCameras[slice], uvMin, uvMax))
        {
            continue;
        }
        [loop]
        for (uint mip = 0u; mip < kVsmLocalMipCount; ++mip)
        {
            const uint pages = VsmLocalMipPagesPerAxis(mip);
            const uint2 origin = VsmLocalMipPageOrigin(mip);
            const uint2 pageMin = origin + min((uint2)(saturate(uvMin) * (float)pages), (pages - 1u).xx);
            const uint2 pageMax = origin + min((uint2)(saturate(uvMax) * (float)pages), (pages - 1u).xx);
            const uint layer = slice + VsmLocalMipSliceOffset(mip);
            [loop]
            for (uint pageY = pageMin.y; pageY <= pageMax.y; ++pageY)
            {
                [loop]
                for (uint pageX = pageMin.x; pageX <= pageMax.x; ++pageX)
                {
                    VsmInvalidateVirtualShadowWrappedPage(
                        uint2(pageX, pageY),
                        layer,
                        kVsmMaxPageTableResolution,
                        frameIndex,
                        0.0f.xxxx,
                        pageTable,
                        dirtyFlags,
                        pageMetadata,
                        statsBuffer,
                        reasonFlags);
                }
            }
        }
    }
}

void VsmInvalidateVirtualShadowSphere(
    float3 centerWS,
    float radiusWS,
    uint mobility,
    uint clipmapCount,
    uint clipmapMask,
    uint frameIndex,
    uint reasonFlags,
    StructuredBuffer<VsmSliceCamera> shadowCameras,
    StructuredBuffer<VsmClipmapInfo> clipmapInfos,
    RWTexture2DArray<uint> pageTable,
    RWStructuredBuffer<uint> dirtyFlags,
    RWStructuredBuffer<VsmPhysicalPageInfo> pageMetadata,
    RWStructuredBuffer<VsmStats> statsBuffer)
{
    [loop]
    for (uint clipmapIndex = 0u; clipmapIndex < clipmapCount; ++clipmapIndex)
    {
        if ((clipmapMask & (1u << clipmapIndex)) == 0u)
        {
            continue;
        }
        const VsmClipmapInfo clipmapInfo = clipmapInfos[clipmapIndex];
        if (!VsmClipmapIsValid(clipmapInfo))
        {
            continue;
        }

        const VsmSliceCamera shadowCamera = shadowCameras[clipmapIndex];
        float2 uvMin;
        float2 uvMax;
        if (!VsmProjectSphereToShadowUvBounds(centerWS, radiusWS, shadowCamera, uvMin, uvMax))
        {
            continue;
        }

        const uint2 logicalPageMin = VsmVirtualPageCoordsFromUv(uvMin, clipmapInfo);
        const uint2 logicalPageMax = VsmVirtualPageCoordsFromUv(uvMax, clipmapInfo);
        const uint2 pageMin = VsmWrappedPageCoords(logicalPageMin, clipmapInfo);
        const uint2 pageMax = VsmWrappedPageCoords(logicalPageMax, clipmapInfo);
        const float4 directionalPageViewRow = VsmDirectionalShadowPageViewRow(shadowCamera);

        // A rectangle over the table's seam is two segments per axis: from its first page to the table's end, and from the
        // table's start to its last page.
        const bool wrapsX = pageMin.x > pageMax.x;
        const bool wrapsY = pageMin.y > pageMax.y;
        const uint segmentCountX = wrapsX ? 2u : 1u;
        const uint segmentCountY = wrapsY ? 2u : 1u;

        [loop]
        for (uint segmentY = 0u; segmentY < segmentCountY; ++segmentY)
        {
            const uint yStart = (segmentY == 0u) ? pageMin.y : 0u;
            const uint yEnd = (!wrapsY || segmentY == 1u) ? pageMax.y : (VSM_INVALIDATE_PAGE_TABLE_RESOLUTION - 1u);

            [loop]
            for (uint segmentX = 0u; segmentX < segmentCountX; ++segmentX)
            {
                const uint xStart = (segmentX == 0u) ? pageMin.x : 0u;
                const uint xEnd = (!wrapsX || segmentX == 1u) ? pageMax.x : (VSM_INVALIDATE_PAGE_TABLE_RESOLUTION - 1u);

                [loop]
                for (uint pageY = yStart; pageY <= yEnd; ++pageY)
                {
                    [loop]
                    for (uint pageX = xStart; pageX <= xEnd; ++pageX)
                    {
                        VsmInvalidateVirtualShadowWrappedPage(
                            uint2(pageX, pageY),
                            clipmapInfo.pageTableLayer,
                            kVsmMaxPageTableResolution,
                            frameIndex,
                            directionalPageViewRow,
                            pageTable,
                            dirtyFlags,
                            pageMetadata,
                            statsBuffer,
                            reasonFlags);
                    }
                }
            }
        }
    }

    VsmInvalidateLocalFacesSphere(
        centerWS,
        radiusWS,
        mobility,
        VSM_INVALIDATE_LOCAL_FACE_COUNT,
        frameIndex,
        reasonFlags,
        shadowCameras,
        clipmapInfos,
        pageTable,
        dirtyFlags,
        pageMetadata,
        statsBuffer);
}

void VsmQueueFallbackDependencyRetry(
    VsmPredictedRawPage rawPage,
    RWTexture2DArray<uint> pageTable,
    RWStructuredBuffer<VsmPhysicalPageInfo> pageMetadata,
    RWStructuredBuffer<uint> dirtyFlags,
    RWStructuredBuffer<VsmStats> statsBuffer)
{
    const uint physicalPageIndex = VsmPredictedPhysicalPageIndex(rawPage);
    const uint virtualAddress = VsmPredictedVirtualAddress(rawPage);
    const uint clipmapIndex = VsmPredictedClipmapIndex(rawPage);
    if (physicalPageIndex >=
        VSM_DEDUPLICATE_PHYSICAL_PAGE_COUNT)
    {
        return;
    }
    const uint2 pageCoords = uint2(
        virtualAddress % kVsmMaxPageTableResolution,
        virtualAddress / kVsmMaxPageTableResolution);
    const uint3 tableCoords = uint3(pageCoords, clipmapIndex);
    const uint pageEntry = pageTable[tableCoords];
    const uint4 meta = pageMetadata[physicalPageIndex].meta;
    if ((pageEntry & (kVsmAllocatedMask |
            kVsmContentValidMask |
            kVsmRerenderedThisFrameMask)) !=
            (kVsmAllocatedMask |
                kVsmContentValidMask |
                kVsmRerenderedThisFrameMask) ||
        (pageEntry & kVsmPhysicalPageIndexMask) !=
            physicalPageIndex ||
        meta.x != virtualAddress ||
        meta.w != clipmapIndex ||
        VsmPhysicalPageAllocationGeneration(meta.z) !=
            rawPage.allocationGeneration ||
        meta.y != rawPage.contentGeneration)
    {
        return;
    }

    uint ignored = 0u;
    InterlockedOr(
        pageTable[tableCoords],
        kVsmDirtyMask,
        ignored);
    InterlockedOr(
        dirtyFlags[physicalPageIndex >> 5u],
        1u << (physicalPageIndex & 31u));
    InterlockedAdd(statsBuffer[0].invalidUpgradeDependencyCount, 1u);
}

uint VsmLoadOptionalCounter(uint descriptorIndex)
{
    if (descriptorIndex == 0xFFFFFFFFu)
    {
        return 0u;
    }
    StructuredBuffer<uint> counter = ResourceDescriptorHeap[descriptorIndex];
    return counter[0];
}

// Whether every caster that could reach an admitted page was rasterized this frame: no culling queue or buffer dropped
// a record, no needed page was missing, no raster pass failed to load a cluster or dropped a block record, and no
// Reyes queue overflowed. Then an admitted page that received no depth has nothing between the light and its depth
// range there, and is complete as it is: cleared. Otherwise it stays dirty and is admitted again.
bool VsmFrameShadowWorkComplete(VsmStats stats)
{
    StructuredBuffer<uint> writersIncomplete =
        ResourceDescriptorHeap[VSM_EXPAND_PREDICTED_PAGES_WRITERS_INCOMPLETE_DESCRIPTOR_INDEX];
    return writersIncomplete[0] == 0u &&
        stats.rasterWorkDroppedCount == 0u &&
        stats.blockExpandedDroppedRecordCount == 0u;
}

groupshared VsmPredictiveInvalidationCandidate
    gVsmExpansionCandidate;

groupshared VsmClipmapInfo
    gVsmExpansionClipmapInfo;

groupshared uint2 gVsmExpansionPageMin;

groupshared uint2 gVsmExpansionPageExtent;

groupshared uint gVsmExpansionValid;

// A local face candidate's face uv bounds (min.xy, max.xy).
groupshared float4 gVsmExpansionLocalUv;

// Captures the pages of one page rectangle rendered this frame while a candidate's coarse group stood in for its finer
// ones, so the finer group's arrival rerenders them. The group's 64 threads share the rectangle.
void VsmExpandCandidatePageRect(
    VsmPredictiveInvalidationCandidate candidate,
    VsmClipmapInfo clipmapInfo,
    uint2 pageMin,
    uint2 pageExtent,
    uint groupThreadId,
    RWTexture2DArray<uint> pageTable,
    RWStructuredBuffer<VsmPhysicalPageInfo> pageMetadata,
    RWStructuredBuffer<VsmPredictedRawPage> rawPages,
    RWStructuredBuffer<uint> rawPageCount)
{
    const uint pageCount = pageExtent.x * pageExtent.y;
    for (uint pageOffset = groupThreadId;
         pageOffset < pageCount;
         pageOffset += 64u)
    {
        const uint pageOffsetY = pageOffset / pageExtent.x;
        const uint pageOffsetX =
            pageOffset - pageOffsetY * pageExtent.x;
        uint pageX = pageMin.x + pageOffsetX;
        uint pageY = pageMin.y + pageOffsetY;
        pageX -= pageX >= kVsmMaxPageTableResolution
            ? kVsmMaxPageTableResolution
            : 0u;
        pageY -= pageY >= kVsmMaxPageTableResolution
            ? kVsmMaxPageTableResolution
            : 0u;

        const uint2 wrappedPageCoords = uint2(pageX, pageY);
        const uint3 pageCoords = uint3(
            wrappedPageCoords,
            clipmapInfo.pageTableLayer);
        const uint pageEntry = pageTable[pageCoords];
        if ((pageEntry & (kVsmAllocatedMask |
                kVsmContentValidMask |
                kVsmRerenderedThisFrameMask)) !=
            (kVsmAllocatedMask |
                kVsmContentValidMask |
                kVsmRerenderedThisFrameMask))
        {
            continue;
        }
        const uint physicalPageIndex =
            pageEntry & kVsmPhysicalPageIndexMask;
        if (physicalPageIndex >=
            VSM_EXPAND_PREDICTED_PAGES_PHYSICAL_PAGE_COUNT)
        {
            continue;
        }
        const uint4 pageMeta = pageMetadata[physicalPageIndex].meta;
        const uint virtualAddress =
            VsmWrappedVirtualAddress(
                wrappedPageCoords,
                kVsmMaxPageTableResolution);
        if ((pageMeta.z & kVsmPhysicalPageResidentFlag) == 0u ||
            pageMeta.x != virtualAddress ||
            pageMeta.w != clipmapInfo.pageTableLayer)
        {
            continue;
        }
        VsmAppendVirtualShadowPredictedRawPage(
            wrappedPageCoords,
            clipmapInfo,
            candidate.dependencyKey,
            candidate.casterKey,
            pageEntry,
            pageMeta,
            rawPages,
            rawPageCount);
    }
}

void VsmAccumulateTileClipmapRange(
    float2 sampleUv,
    float depth,
    VsmMainCameraInfo mainCamera,
    float clip0TexelWorldSize,
    float directionalLodBias,
    uint activeClipmapCount,
    inout uint minClipmapIndex,
    inout uint maxClipmapIndex)
{
    const float3 positionWS = VsmWorldSpaceFromScreenUv(sampleUv, depth, mainCamera);
    const uint clipmapIndex = VsmSelectClipmapIndex(
        positionWS,
        mainCamera.positionWorldSpace.xyz,
        clip0TexelWorldSize,
        directionalLodBias,
        activeClipmapCount);
    minClipmapIndex = min(minClipmapIndex, clipmapIndex);
    maxClipmapIndex = max(maxClipmapIndex, clipmapIndex);
}

float VsmViewRayLengthFromScreenUv(float2 screenUv, VsmMainCameraInfo camera)
{
    const float2 ndc = float2(screenUv.x * 2.0f - 1.0f, (1.0f - screenUv.y) * 2.0f - 1.0f);
    const float4 clipPos = float4(ndc, 1.0f, 1.0f);
    const float4 viewPosH = mul(clipPos, camera.projectionInverse);
    return max(length(viewPosH.xyz), 1.0e-5f);
}

// The bin of a depth between a mark tile's nearest and farthest.
uint VsmMarkDepthBin(float depth, float minDepth, float maxDepth)
{
    const float octaves = log2(maxDepth / minDepth);
    return octaves > 0.0f
        ? min((uint)(saturate(log2(depth / minDepth) / octaves) * (float)kVsmMarkDepthBinCount), kVsmMarkDepthBinCount - 1u)
        : 0u;
}

// Takes the next span of at most binsPerSpan bins that starts and ends at a bin in depthBins, from nextBin on: its nearest and
// farthest depth. False when no bin is left.
bool VsmNextMarkDepthSpan(
    uint depthBins,
    uint binsPerSpan,
    float minDepth,
    float maxDepth,
    inout uint nextBin,
    out float spanMinDepth,
    out float spanMaxDepth)
{
    spanMinDepth = minDepth;
    spanMaxDepth = maxDepth;
    const uint remaining = nextBin < kVsmMarkDepthBinCount ? depthBins & (0xFFFFFFFFu << nextBin) : 0u;
    if (remaining == 0u)
    {
        return false;
    }
    const uint firstBin = firstbitlow(remaining);
    nextBin = firstBin + binsPerSpan;
    const uint lastBin = firstbithigh(nextBin < kVsmMarkDepthBinCount ? remaining & ((1u << nextBin) - 1u) : remaining);
    const float octavesPerBin = log2(maxDepth / minDepth) / (float)kVsmMarkDepthBinCount;
    spanMinDepth = minDepth * exp2(octavesPerBin * (float)firstBin);
    spanMaxDepth = min(minDepth * exp2(octavesPerBin * (float)(lastBin + 1u)), maxDepth);
    return true;
}

// The bins one rectangle of the sun's pages covers: an eighth of an octave of depth, a few pages of the clip selected there, so that
// a stretch that runs diagonally in the light's view does not mark the whole square around it.
uint VsmMarkSunBinsPerSpan(float minDepth, float maxDepth)
{
    const float octaves = log2(maxDepth / minDepth);
    return octaves <= 0.125f ? kVsmMarkDepthBinCount : max((uint)(0.125f * (float)kVsmMarkDepthBinCount / octaves), 1u);
}

// The distances from the camera at which VsmSelectClipmapIndex selects a clip.
float2 VsmClipmapDistanceRange(
    uint clipmapIndex,
    float clip0TexelWorldSize,
    float directionalLodBias,
    uint activeClipmapCount)
{
    const float pageCount = (float)kVsmFixedVirtualPageCountPerAxis;
    const float scaleRatio = pageCount > 0.0f ? max((pageCount - 2.0f) / pageCount, 0.0f) : 1.0f;
    const float clip0FrustumScale = 0.5f * max(clip0TexelWorldSize, kVsmMinTexelWorldSize) * (float)kVsmFixedVirtualResolution;
    const float baseScale = max(clip0FrustumScale * scaleRatio, kVsmMinTexelWorldSize);
    const float farLevel = (float)clipmapIndex - directionalLodBias;
    // Every distance up to baseScale has the same level, the bias.
    return float2(
        clipmapIndex == 0u || farLevel < 1.0f ? 0.0f : baseScale * exp2(farLevel - 1.0f),
        clipmapIndex + 1u >= activeClipmapCount ? 1.0e30f : baseScale * exp2(farLevel));
}

void VsmAccumulateTileProjectedBounds(
    float2 sampleUv,
    float depth,
    VsmMainCameraInfo mainCamera,
    row_major matrix shadowViewProjection,
    inout float2 shadowUvMin,
    inout float2 shadowUvMax,
    inout float minProjectedZ,
    inout float maxProjectedZ)
{
    const float3 positionWS = VsmWorldSpaceFromScreenUv(sampleUv, depth, mainCamera);
    const float3 projected = VsmProjectWorldToShadowProjected(positionWS, shadowViewProjection);
    minProjectedZ = min(minProjectedZ, projected.z);
    maxProjectedZ = max(maxProjectedZ, projected.z);

    float2 shadowUv = projected.xy * 0.5f + 0.5f;
    shadowUv.y = 1.0f - shadowUv.y;
    shadowUvMin = min(shadowUvMin, shadowUv);
    shadowUvMax = max(shadowUvMax, shadowUv);
}

// Adds the part of a depth span along one view ray whose receivers select targetClipmapIndex.
void VsmAccumulateTileSpanBoundsForClipmap(
    float2 sampleUv,
    float spanMinDepth,
    float spanMaxDepth,
    uint targetClipmapIndex,
    VsmMainCameraInfo mainCamera,
    float clip0TexelWorldSize,
    float directionalLodBias,
    uint activeClipmapCount,
    row_major matrix shadowViewProjection,
    inout float2 shadowUvMin,
    inout float2 shadowUvMax,
    inout float minProjectedZ,
    inout float maxProjectedZ,
    inout bool hasSample)
{
    const float2 clipDepths = VsmClipmapDistanceRange(
        targetClipmapIndex, clip0TexelWorldSize, directionalLodBias, activeClipmapCount) /
        VsmViewRayLengthFromScreenUv(sampleUv, mainCamera);
    const float nearDepth = max(spanMinDepth, clipDepths.x);
    const float farDepth = min(spanMaxDepth, clipDepths.y);
    if (nearDepth > farDepth)
    {
        return;
    }
    VsmAccumulateTileProjectedBounds(sampleUv, nearDepth, mainCamera, shadowViewProjection,
        shadowUvMin, shadowUvMax, minProjectedZ, maxProjectedZ);
    VsmAccumulateTileProjectedBounds(sampleUv, farDepth, mainCamera, shadowViewProjection,
        shadowUvMin, shadowUvMax, minProjectedZ, maxProjectedZ);
    hasSample = true;
}

// Marks the 4x4-page blocks a page rectangle of one slice touches.
void VsmMarkPageRectBlocks(
    uint slice,
    uint2 pageMin,
    uint2 pageMax,
    RWStructuredBuffer<uint> markedBlockMasks,
    RWStructuredBuffer<uint> markedBlockList,
    RWStructuredBuffer<uint> markedBlockCountBuffer)
{
    const uint2 blockMin = VsmBlockCoordFromPageCoord(pageMin);
    const uint2 blockMax = VsmBlockCoordFromPageCoord(pageMax);
    [loop]
    for (uint blockY = blockMin.y; blockY <= blockMax.y; ++blockY)
    {
        [loop]
        for (uint blockX = blockMin.x; blockX <= blockMax.x; ++blockX)
        {
            const uint2 blockCoord = uint2(blockX, blockY);
            const uint activeMask = VsmBlockMaskForPageRect(
                pageMin,
                pageMax,
                VsmBlockOriginFromBlockCoord(blockCoord));
            if (activeMask == 0u)
            {
                continue;
            }
            const uint blockLinearIndex = VsmBlockLinearIndex(blockCoord, slice);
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

// Marks a face uv rectangle's pages at one mip of a local light face, padded half a page.
void VsmMarkLocalFaceUvRect(
    uint slice,
    uint mip,
    float2 uvMin,
    float2 uvMax,
    RWStructuredBuffer<uint> markedBlockMasks,
    RWStructuredBuffer<uint> markedBlockList,
    RWStructuredBuffer<uint> markedBlockCountBuffer)
{
    const uint pages = VsmLocalMipPagesPerAxis(mip);
    const float uvPadding = 0.5f / (float)pages;
    const float2 paddedMin = saturate(uvMin - uvPadding);
    const float2 paddedMax = saturate(uvMax + uvPadding);
    const uint2 origin = VsmLocalMipPageOrigin(mip);
    const uint2 pageMin = origin + min((uint2)(paddedMin * (float)pages), (pages - 1u).xx);
    const uint2 pageMax = origin + min((uint2)(paddedMax * (float)pages), (pages - 1u).xx);
    VsmMarkPageRectBlocks(
        slice + VsmLocalMipSliceOffset(mip),
        pageMin,
        pageMax,
        markedBlockMasks,
        markedBlockList,
        markedBlockCountBuffer);
}

// The stretch (0..1) of a segment within reach of a sphere's centre.
bool VsmSegmentSphereStretch(float3 fromCenter, float3 segment, float reach, out float2 stretch)
{
    stretch = float2(0.0f, 1.0f);
    const float lengthSquared = max(dot(segment, segment), 1.0e-12f);
    const float closest = -dot(fromCenter, segment) / lengthSquared;
    const float3 closestOffset = fromCenter + segment * closest;
    const float halfSquared = (reach * reach - dot(closestOffset, closestOffset)) / lengthSquared;
    if (halfSquared < 0.0f)
    {
        return false;
    }
    const float halfLength = sqrt(halfSquared);
    stretch = float2(max(closest - halfLength, 0.0f), min(closest + halfLength, 1.0f));
    return stretch.x <= stretch.y;
}

// Cuts a segment's stretch to where a plane distance, linear from startDistance to endDistance, is not negative.
void VsmClipStretch(float startDistance, float endDistance, inout float2 stretch)
{
    if (startDistance < 0.0f && endDistance < 0.0f)
    {
        stretch = float2(1.0f, 0.0f);
    }
    else if (startDistance < 0.0f)
    {
        stretch.x = max(stretch.x, startDistance / (startDistance - endDistance));
    }
    else if (endDistance < 0.0f)
    {
        stretch.y = min(stretch.y, startDistance / (startDistance - endDistance));
    }
}

// Requests pages of local light faces for one mark tile: for each face, the depths within the light's range that hold pixels, in
// spans of at most a quarter of that range, and for each span its corners' and centre's rectangle at the mips they select, padded
// half a page. Only receivers request pages, as for the sun's clips: a page no receiver selects is never allocated or rendered.
void VsmMarkLocalFaceBlocks(
    float2 tileUvMin,
    float2 tileUvMax,
    float2 tileUvCenter,
    float minDepth,
    float maxDepth,
    uint depthBins,
    VsmMainCameraInfo mainCamera,
    float screenHeight,
    RWStructuredBuffer<uint> markedBlockMasks,
    RWStructuredBuffer<uint> markedBlockList,
    RWStructuredBuffer<uint> markedBlockCountBuffer)
{
    const uint faceCount = min(VSM_MARK_BLOCKS_LOCAL_FACE_COUNT, kVsmMaxLocalFaceCount);
    if (faceCount == 0u)
    {
        return;
    }
    StructuredBuffer<VsmClipmapInfo> clipmapInfos =
        ResourceDescriptorHeap[ResourceDescriptorIndex(Vsm::ClipmapInfo)];
    StructuredBuffer<VsmSliceCamera> shadowCameras =
        ResourceDescriptorHeap[ResourceDescriptorIndex(Vsm::SliceCameras)];
    // A screen pixel's world width per unit of view depth.
    const float pixelWorldSizePerDepth = 2.0f * abs(mainCamera.projectionInverse[1][1]) / max(screenHeight, 1.0f);

    const float2 sampleUvs[5] = { tileUvMin, float2(tileUvMax.x, tileUvMin.y), float2(tileUvMin.x, tileUvMax.y), tileUvMax, tileUvCenter };
    // The tile as a segment of its centre ray, and how far its corners lie from it.
    const float3 segmentStart = VsmWorldSpaceFromScreenUv(tileUvCenter, minDepth, mainCamera);
    const float3 segment = VsmWorldSpaceFromScreenUv(tileUvCenter, maxDepth, mainCamera) - segmentStart;
    const float tileRadius = distance(
        VsmWorldSpaceFromScreenUv(tileUvMin, maxDepth, mainCamera), segmentStart + segment);
    // The world length of the farthest bin, the longest.
    const float farthestBinLength = VsmViewRayLengthFromScreenUv(tileUvCenter, mainCamera) * maxDepth *
        (1.0f - exp2(-log2(maxDepth / minDepth) / (float)kVsmMarkDepthBinCount));

    [loop]
    for (uint face = 0u; face < faceCount; ++face)
    {
        const uint slice = kVsmFirstLocalSlice + face * kVsmLocalSlicesPerFace;
        const VsmClipmapInfo info = clipmapInfos[slice];
        if (!VsmClipmapIsValid(info) || !VsmClipmapIsLocal(info))
        {
            continue;
        }
        const VsmSliceCamera shadowCamera = shadowCameras[slice];
        const float3 lightPosition = float3(info.worldOriginX, info.worldOriginY, info.worldOriginZ);
        const float lightRange = info.depthNear + info.depthRange;

        // The stretch of the tile within the light's range.
        float2 inRange;
        if (!VsmSegmentSphereStretch(segmentStart - lightPosition, segment, lightRange + tileRadius, inRange))
        {
            continue;
        }
        const uint nearBin = VsmMarkDepthBin(lerp(minDepth, maxDepth, inRange.x), minDepth, maxDepth);
        const uint farBin = VsmMarkDepthBin(lerp(minDepth, maxDepth, inRange.y), minDepth, maxDepth);
        const uint faceBins = depthBins & (0xFFFFFFFFu << nearBin) & (0xFFFFFFFFu >> (kVsmMarkDepthBinCount - 1u - farBin));
        const uint binsPerSpan = max((uint)min(
            0.25f * lightRange / max(farthestBinLength, 1.0e-6f), (float)kVsmMarkDepthBinCount), 1u);
        // How fast a point's clip-space distance to the face's side planes grows with its world distance.
        const float3 wGradient = float3(
            shadowCamera.viewProjection[0][3], shadowCamera.viewProjection[1][3], shadowCamera.viewProjection[2][3]);
        const float2 sideGradient = float2(
            length(wGradient - float3(
                shadowCamera.viewProjection[0][0], shadowCamera.viewProjection[1][0], shadowCamera.viewProjection[2][0])),
            length(wGradient - float3(
                shadowCamera.viewProjection[0][1], shadowCamera.viewProjection[1][1], shadowCamera.viewProjection[2][1])));

        // Spans apart from each other: a tile across a depth edge (a railing before a courtyard) has its two sides far apart in
        // the light's view, and one rectangle spanning both, at every mip between their footprints, requests pages no receiver
        // needs. A tile along a long floor has receivers all the way between its ends.
        uint nextBin = 0u;
        float spanMinDepth;
        float spanMaxDepth;
        [loop]
        while (VsmNextMarkDepthSpan(faceBins, binsPerSpan, minDepth, maxDepth, nextBin, spanMinDepth, spanMaxDepth))
        {
            float2 uvMin = 1.0e30f.xx;
            float2 uvMax = -1.0e30f.xx;
            float mipMin = 1.0e30f;
            float mipMax = -1.0e30f;
            // Each sample ray is cut to the face and the light's range before its ends are taken: near the light the face is
            // narrower than a span, whose own ends can both lie outside it. Uv and mip are monotonic between the cut ends. The
            // tile's width at the span as a margin keeps the receivers between the rays.
            const float margin = 2.0f * tileRadius * spanMaxDepth / maxDepth;
            const float4 sideMargin = (margin * sideGradient).xxyy;
            [unroll]
            for (uint i = 0u; i < 5u; ++i)
            {
                const float3 start = VsmWorldSpaceFromScreenUv(sampleUvs[i], spanMinDepth, mainCamera);
                const float3 end = VsmWorldSpaceFromScreenUv(sampleUvs[i], spanMaxDepth, mainCamera);
                float2 inFace;
                if (!VsmSegmentSphereStretch(start - lightPosition, end - start, lightRange + margin, inFace))
                {
                    continue;
                }
                const float4 startClip = mul(float4(start, 1.0f), shadowCamera.viewProjection);
                const float4 endClip = mul(float4(end, 1.0f), shadowCamera.viewProjection);
                const float4 startSides = startClip.w + float4(startClip.x, -startClip.x, startClip.y, -startClip.y) + sideMargin;
                const float4 endSides = endClip.w + float4(endClip.x, -endClip.x, endClip.y, -endClip.y) + sideMargin;
                VsmClipStretch(startClip.z, endClip.z, inFace);
                VsmClipStretch(startSides.x, endSides.x, inFace);
                VsmClipStretch(startSides.y, endSides.y, inFace);
                VsmClipStretch(startSides.z, endSides.z, inFace);
                VsmClipStretch(startSides.w, endSides.w, inFace);
                if (inFace.x > inFace.y)
                {
                    continue;
                }
                [unroll]
                for (uint stretchEnd = 0u; stretchEnd < 2u; ++stretchEnd)
                {
                    const float along = stretchEnd == 0u ? inFace.x : inFace.y;
                    const float4 clip = lerp(startClip, endClip, along);
                    // In front of the near plane, so only rounding can bring w to 0.
                    const float viewDepth = max(clip.w, 1.0e-6f);
                    const float2 faceUv = saturate(float2(clip.x / viewDepth * 0.5f + 0.5f, 0.5f - clip.y / viewDepth * 0.5f));
                    uvMin = min(uvMin, faceUv);
                    uvMax = max(uvMax, faceUv);
                    // The face's own bias, as the lookup uses: a moving light's faces are coarser (VirtualShadowMapSetupPass).
                    const float mip = VsmLocalContinuousMip(
                        pixelWorldSizePerDepth * lerp(spanMinDepth, spanMaxDepth, along),
                        info.texelWorldSize * viewDepth,
                        info.directionalLodBias);
                    mipMin = min(mipMin, mip);
                    mipMax = max(mipMax, mip);
                }
            }
            if (mipMin > mipMax)
            {
                continue;
            }
            const uint finestMip = VsmLocalSelectMip(mipMin);
            const uint coarsestMip = VsmLocalSelectMip(mipMax);
            [loop]
            for (uint mip = finestMip; mip <= coarsestMip; ++mip)
            {
                VsmMarkLocalFaceUvRect(
                    slice, mip, uvMin, uvMax, markedBlockMasks, markedBlockList, markedBlockCountBuffer);
            }
        }
    }
}

#endif // VSM_PAGE_MANAGEMENT_HLSLI
