#ifndef VSM_RECEIVER_HLSLI
#define VSM_RECEIVER_HLSLI

// vsm.receiver: what a pass that shades with the virtual shadow map calls. A receiver reads the VSM's published data
// (Vsm::Frame, Vsm::ClipmapInfo, Vsm::SliceCameras, Vsm::PageTable, Vsm::PhysicalPages, Vsm::PhysicalPageInfo) by its logical
// names, which the host binds to its own (org::ModuleBindings); vsm::DeclareReceiverReads declares them for a pass.
//
//   float VsmDirectionalOcclusion(VsmReceiverInput, sourceHalfAngleDegrees, blueNoise, collectClipComparison,
//                                 out VsmReceiverDebugInfo)                      the sun: lookup plus SMRT
//   float VsmLocalOcclusion(firstSlice, positionWS, normalWS, pixelWorldSize, collectDebug, inout VsmReceiverDebugInfo)
//                                                                                a spot or point light's faces
//   VsmReceiverRecordTelemetry(...)                                              with VSM_RECEIVER_TELEMETRY: the lookup's outcome
//   VsmReceiverDebugColor(view, debugInfo)                                       the debug views (kVsmDebugView*)
//
// The main camera, the render size, the frame index and the SMRT and receiver trace settings come from Vsm::Frame. Defining
// VSM_RECEIVER_SCREEN_TRACE compiles in the adaptive receiver trace, which reads the host's primary linear depth
// (VsmHostPrimaryLinearDepth, VsmHost/vsm_view.hlsli).

#include "VsmShaders/vsmClipmap.hlsli"
#include "VsmShaders/vsmDepth.hlsli"
#include "VsmHost/vsm_view.hlsli"

// A receiving surface point.
struct VsmReceiverInput
{
    float2 pixel;      // its pixel in the primary view, as SV_Position.xy
    float3 positionWS;
    float viewDepth;   // its positive view depth in the primary view
    float3 normalWS;
};

static const uint kVsmReceiverDebugFlagPreferredAllocated = 0x1u;
static const uint kVsmReceiverDebugFlagPreferredDirty = 0x2u;
static const uint kVsmReceiverDebugFlagSampledDepthMissing = 0x4u;
static const uint kVsmReceiverDebugFlagSampledPageUnwritten = 0x8u;
static const uint kVsmReceiverDebugFlagSampledTexelCleared = 0x10u;
static const uint kVsmReceiverDebugFlagSampledRerenderedThisFrame = 0x20u;
static const uint kVsmReceiverDebugFlagCachedPageTagMismatch = 0x40u;
static const uint kVsmReceiverDebugFlagPhysicalOwnerMismatch = 0x80u;
static const uint kVsmReceiverDebugFlagSyntheticEmptyCompletion = 0x100u;
static const uint kVsmReceiverDebugFlagFiniteDepthLit = 0x200u;
static const uint kVsmReceiverDebugFlagFiniteDepthShadowed = 0x400u;
static const float kVsmReceiverPi = 3.14159265359f;
static const float kVsmReceiverTwoPi = 6.28318530718f;
static const float kVsmReceiverDegreesToRadians = kVsmReceiverPi / 180.0f;
static const float kVsmReceiverGoldenRatioConjugate = 0.618033988749895f;
static const float kVsmReceiverNormalOffsetTexels = 2.0f;

struct VsmReceiverDebugInfo
{
    uint preferredClipmapIndex;
    uint sampledClipmapIndex;
    uint preferredPageEntry;
    uint sampledPageEntry;
    uint sampledPhysicalPageIndex;
    uint flags;
    float2 cachedBasisCorrectionTexels;
    uint2 sampledPageLocalTexel;
    float depthDeltaTexels;
    uint comparisonClipmapIndex;
    float comparisonDepthDeltaTexels;
    uint comparisonFlags;
    float2 comparisonGridOffsetTexels;
    float continuousClipLevel;
    float visualFootprintWorld;
    float actualTexelWorldSize;
    float cameraFootprintWorld;
};

struct VsmReceiverLookupResult
{
    uint valid;
    uint depthAvailable;
    float occlusion;
    float closestDepth;
    float sampledLinearDepth;
    uint sampledClipmapIndex;
    uint sampledPhysicalPageIndex;
    float continuousClipLevel;
    float visualFootprintWorld;
    VsmClipmapInfo clipmapInfo;
};

VsmReceiverDebugInfo VsmReceiverInitDebugInfo(uint preferredClipmapIndex)
{
    VsmReceiverDebugInfo debugInfo;
    debugInfo.preferredClipmapIndex = preferredClipmapIndex;
    debugInfo.sampledClipmapIndex = 0xFFFFFFFFu;
    debugInfo.preferredPageEntry = 0u;
    debugInfo.sampledPageEntry = 0u;
    debugInfo.sampledPhysicalPageIndex = 0xFFFFFFFFu;
    debugInfo.flags = 0u;
    debugInfo.cachedBasisCorrectionTexels = 0.0f.xx;
    debugInfo.sampledPageLocalTexel = uint2(0u, 0u);
    debugInfo.depthDeltaTexels = 0.0f;
    debugInfo.comparisonClipmapIndex = 0xFFFFFFFFu;
    debugInfo.comparisonDepthDeltaTexels = 0.0f;
    debugInfo.comparisonFlags = 0u;
    debugInfo.comparisonGridOffsetTexels = 0.0f.xx;
    debugInfo.continuousClipLevel = 0.0f;
    debugInfo.visualFootprintWorld = 0.0f;
    debugInfo.actualTexelWorldSize = 0.0f;
    debugInfo.cameraFootprintWorld = 0.0f;
    return debugInfo;
}

VsmReceiverLookupResult VsmReceiverInitLookupResult()
{
    VsmReceiverLookupResult result;
    result.valid = 0u;
    result.depthAvailable = 0u;
    result.occlusion = 0.0f;
    result.closestDepth = 0.0f;
    result.sampledLinearDepth = 0.0f;
    result.sampledClipmapIndex = 0xFFFFFFFFu;
    result.sampledPhysicalPageIndex = 0xFFFFFFFFu;
    result.continuousClipLevel = 0.0f;
    result.visualFootprintWorld = 0.0f;
    result.clipmapInfo = (VsmClipmapInfo)0;
    return result;
}

float VsmReceiverRadiansFromDegrees(float degrees)
{
    return degrees * kVsmReceiverDegreesToRadians;
}

float VsmReceiverRadicalInverseVdC(uint bits)
{
    bits = (bits << 16u) | (bits >> 16u);
    bits = ((bits & 0x55555555u) << 1u) | ((bits & 0xAAAAAAAAu) >> 1u);
    bits = ((bits & 0x33333333u) << 2u) | ((bits & 0xCCCCCCCCu) >> 2u);
    bits = ((bits & 0x0F0F0F0Fu) << 4u) | ((bits & 0xF0F0F0F0u) >> 4u);
    bits = ((bits & 0x00FF00FFu) << 8u) | ((bits & 0xFF00FF00u) >> 8u);
    return (float)bits * 2.3283064365386963e-10f;
}

float2 VsmReceiverHammersley2D(uint sampleIndex, uint sampleCount)
{
    const float safeSampleCount = max((float)sampleCount, 1.0f);
    return float2(((float)sampleIndex + 0.5f) / safeSampleCount, VsmReceiverRadicalInverseVdC(sampleIndex));
}

uint VsmReceiverHash(uint2 pixelCoords, uint frameIndex)
{
    uint hash = pixelCoords.x * 0x1F123BB5u + pixelCoords.y * 0x05491333u + frameIndex * 0x9E3779B9u + 0x68BC21EBu;
    hash ^= hash >> 16u;
    hash *= 0x7FEB352Du;
    hash ^= hash >> 15u;
    hash *= 0x846CA68Bu;
    hash ^= hash >> 16u;
    return hash;
}

float2 VsmReceiverSmrtRotation(uint2 pixelCoords, uint frameIndex)
{
    const uint hash0 = VsmReceiverHash(pixelCoords, frameIndex);
    const uint hash1 = hash0 * 1664525u + 1013904223u;
    return float2(
        (float)(hash0 & 0x00FFFFFFu) / 16777216.0f,
        (float)(hash1 & 0x00FFFFFFu) / 16777216.0f);
}

void VsmReceiverBuildOrthonormalBasis(float3 direction, out float3 tangent, out float3 bitangent)
{
    const float3 helper = abs(direction.z) < 0.999f ? float3(0.0f, 0.0f, 1.0f) : float3(0.0f, 1.0f, 0.0f);
    tangent = normalize(cross(helper, direction));
    bitangent = cross(direction, tangent);
}

// R2 quasi-random sequence for low-discrepancy sampling.
// Based on the plastic constant g ≈ 1.32471795724.
static const float kVsmReceiverR2Alpha1 = 0.7548776662466927f; // 1/g
static const float kVsmReceiverR2Alpha2 = 0.5698402909980532f; // 1/g^2

float2 VsmReceiverR2Sequence(uint n)
{
    return frac(float2(0.5f + (float)n * kVsmReceiverR2Alpha1,
                       0.5f + (float)n * kVsmReceiverR2Alpha2));
}

float3 VsmReceiverHueToRgb(float hue)
{
    const float3 offsets = float3(0.0f, 2.0f / 3.0f, 1.0f / 3.0f);
    return saturate(abs(frac(hue + offsets) * 6.0f - 3.0f) - 1.0f);
}

float3 VsmReceiverDebugClipmapColor(uint clipmapIndex)
{
    if (clipmapIndex == 0xFFFFFFFFu)
    {
        return float3(1.0f, 0.0f, 1.0f);
    }

    const float hue = frac(0.08f + (float)clipmapIndex * kVsmReceiverGoldenRatioConjugate);
    const float3 rgb = VsmReceiverHueToRgb(hue);
    return lerp(float3(0.18f, 0.22f, 0.28f), float3(0.95f, 0.92f, 0.85f), rgb);
}

float3 VsmReceiverDebugPageStateColor(VsmReceiverDebugInfo debugInfo)
{
    if ((debugInfo.flags &
            kVsmReceiverDebugFlagPhysicalOwnerMismatch) != 0u)
    {
        return float3(1.0f, 0.0f, 0.6f);
    }

    if ((debugInfo.flags &
            kVsmReceiverDebugFlagCachedPageTagMismatch) != 0u)
    {
        return float3(1.0f, 0.25f, 0.0f);
    }

    if ((debugInfo.flags & kVsmReceiverDebugFlagSampledDepthMissing) != 0u)
    {
        return float3(1.0f, 0.0f, 1.0f);
    }

    if ((debugInfo.flags & kVsmReceiverDebugFlagSampledPageUnwritten) != 0u)
    {
        return float3(0.0f, 0.85f, 0.95f);
    }

    // Blue identifies a page whose validity came from the raster pipeline
    // completing an exact admitted job without any depth writes. This is
    // expected only for page-job raster and distinguishes intentional empty
    // pages from normally rendered green pages.
    if ((debugInfo.flags &
            kVsmReceiverDebugFlagSyntheticEmptyCompletion) != 0u)
    {
        return float3(0.05f, 0.30f, 1.0f);
    }

    if ((debugInfo.flags & kVsmReceiverDebugFlagSampledTexelCleared) != 0u)
    {
        return float3(1.0f, 1.0f, 1.0f);
    }

    if ((debugInfo.flags & kVsmReceiverDebugFlagPreferredAllocated) == 0u)
    {
        return float3(0.05f, 0.10f, 0.55f);
    }

    if ((debugInfo.flags & kVsmReceiverDebugFlagPreferredDirty) != 0u)
    {
        return float3(1.0f, 0.95f, 0.10f);
    }

    if (debugInfo.sampledClipmapIndex == 0xFFFFFFFFu)
    {
        return float3(0.65f, 0.0f, 0.0f);
    }

    // A valid page and a useful shadow sample are not the same state. Keep
    // green for samples that actually occlude this receiver, and use violet
    // when a finite depth value was accepted but compares as fully lit. This
    // makes cached-depth-origin or incomplete-coverage failures visible
    // instead of reporting both cases as healthy green pages.
    if ((debugInfo.flags & kVsmReceiverDebugFlagFiniteDepthShadowed) != 0u)
    {
        return float3(0.10f, 0.85f, 0.20f);
    }
    if ((debugInfo.flags & kVsmReceiverDebugFlagFiniteDepthLit) != 0u)
    {
        return float3(0.62f, 0.18f, 0.90f);
    }

    return float3(0.35f, 0.35f, 0.35f);
}

float3 VsmReceiverDebugRerenderedThisFrameColor(VsmReceiverDebugInfo debugInfo)
{
    if ((debugInfo.flags & kVsmReceiverDebugFlagSampledDepthMissing) != 0u)
    {
        return float3(1.0f, 0.0f, 1.0f);
    }

    if ((debugInfo.flags & kVsmReceiverDebugFlagSampledPageUnwritten) != 0u)
    {
        return float3(0.0f, 0.85f, 0.95f);
    }

    if ((debugInfo.flags & kVsmReceiverDebugFlagSampledTexelCleared) != 0u)
    {
        return float3(1.0f, 1.0f, 1.0f);
    }

    if ((debugInfo.flags & kVsmReceiverDebugFlagPreferredAllocated) == 0u)
    {
        return float3(0.05f, 0.10f, 0.55f);
    }

    if (debugInfo.sampledClipmapIndex == 0xFFFFFFFFu)
    {
        return float3(0.65f, 0.0f, 0.0f);
    }

    if ((debugInfo.flags & kVsmReceiverDebugFlagSampledRerenderedThisFrame) != 0u)
    {
        return float3(1.0f, 0.45f, 0.05f);
    }

    return float3(0.08f, 0.08f, 0.08f);
}

float3 VsmReceiverDebugCachedBasisColor(
    VsmReceiverDebugInfo debugInfo)
{
    if (debugInfo.sampledClipmapIndex == 0xFFFFFFFFu)
    {
        return float3(1.0f, 0.0f, 1.0f);
    }

    // Neutral gray is no correction. R/G encode signed X/Y displacement,
    // while blue exposes the total magnitude. A one-texel displacement reaches
    // the end of the signed color range.
    const float2 signedCorrection =
        clamp(debugInfo.cachedBasisCorrectionTexels, -1.0f.xx, 1.0f.xx);
    return float3(
        signedCorrection * 0.5f + 0.5f,
        saturate(length(debugInfo.cachedBasisCorrectionTexels)));
}

float3 VsmReceiverDebugPageLocalTexelColor(
    VsmReceiverDebugInfo debugInfo)
{
    if (debugInfo.sampledClipmapIndex == 0xFFFFFFFFu)
    {
        return float3(1.0f, 0.0f, 1.0f);
    }

    const float pageSize =
        max((float)kVsmPhysicalPageSize, 1.0f);
    const float2 pageUv =
        ((float2)debugInfo.sampledPageLocalTexel + 0.5f) / pageSize;
    const uint2 edgeDistance = min(
        debugInfo.sampledPageLocalTexel,
        (kVsmPhysicalPageSize - 1u) -
            debugInfo.sampledPageLocalTexel);
    const float edge = any(edgeDistance < 2u) ? 1.0f : 0.0f;
    return float3(pageUv, edge);
}

float3 VsmReceiverDebugDepthMarginColor(
    VsmReceiverDebugInfo debugInfo)
{
    if (debugInfo.sampledClipmapIndex == 0xFFFFFFFFu ||
        (debugInfo.flags &
            (kVsmReceiverDebugFlagFiniteDepthLit |
             kVsmReceiverDebugFlagFiniteDepthShadowed)) == 0u)
    {
        return float3(1.0f, 0.0f, 1.0f);
    }

    const float normalizedMargin =
        clamp(debugInfo.depthDeltaTexels * 0.25f, -1.0f, 1.0f);
    const float3 nearSurface = float3(0.85f, 0.85f, 0.85f);
    return normalizedMargin >= 0.0f
        ? lerp(nearSurface, float3(1.0f, 0.05f, 0.0f), normalizedMargin)
        : lerp(nearSurface, float3(0.0f, 0.25f, 1.0f), -normalizedMargin);
}

float3 VsmReceiverDebugClipComparisonColor(
    VsmReceiverDebugInfo debugInfo)
{
    // Yellow means the adjacent coarser level could not provide a finite
    // comparison sample. Magenta is an actual lit/shadowed disagreement.
    if ((debugInfo.comparisonFlags & 0x1u) == 0u)
    {
        return float3(1.0f, 0.75f, 0.0f);
    }
    if ((debugInfo.comparisonFlags & 0x2u) != 0u)
    {
        const float severity = saturate(
            abs(debugInfo.depthDeltaTexels -
                debugInfo.comparisonDepthDeltaTexels) * 0.25f);
        return lerp(
            float3(0.65f, 0.0f, 0.65f),
            float3(1.0f, 0.0f, 1.0f),
            severity);
    }
    if ((debugInfo.comparisonFlags & 0x4u) != 0u)
    {
        return float3(0.05f, 0.8f, 0.15f);
    }
    return float3(0.05f, 0.12f, 0.45f);
}

float3 VsmReceiverDebugClipGridOffsetColor(
    VsmReceiverDebugInfo debugInfo)
{
    if (debugInfo.comparisonClipmapIndex == 0xFFFFFFFFu)
    {
        return float3(1.0f, 0.75f, 0.0f);
    }

    // Signed adjacent-level texel-center displacement expressed in texels of
    // the sampled (finer) level. This makes the expected half-fine-texel phase
    // of a boundary-aligned 2x grid immediately visible.
    const float2 signedOffset =
        clamp(debugInfo.comparisonGridOffsetTexels, -1.0f.xx, 1.0f.xx);
    return float3(
        signedOffset * 0.5f + 0.5f,
        saturate(length(debugInfo.comparisonGridOffsetTexels)));
}

float3 VsmReceiverDebugTraceFootprintColor(
    VsmReceiverDebugInfo debugInfo)
{
    const float actualToVisual =
        debugInfo.actualTexelWorldSize /
        max(debugInfo.visualFootprintWorld, 1.0e-6f);
    const float cameraToVisual =
        debugInfo.cameraFootprintWorld /
        max(debugInfo.visualFootprintWorld, 1.0e-6f);
    return float3(
        frac(debugInfo.continuousClipLevel),
        saturate((actualToVisual - 1.0f) * 0.5f),
        saturate(cameraToVisual));
}

float VsmReceiverCameraWorldUnitsPerPixel(
    float3 positionWorldSpace,
    VsmMainCameraInfo camera,
    float zNear,
    uint screenHeight)
{
    const float4 positionView =
        mul(float4(positionWorldSpace, 1.0f), camera.view);
    const float viewDepth =
        max(-positionView.z, max(zNear, 1.0e-3f));
    return 2.0f * viewDepth *
        abs(camera.projectionInverse[1][1]) /
        max((float)screenHeight, 1.0f);
}

float VsmReceiverPlaneDepthBias(
    float3 normal,
    VsmSliceCamera lightCamera,
    float2 ditherWorld)
{
    const float3 normalLightSpace = normalize(mul(float4(normalize(normal), 0.0f), lightCamera.view).xyz);
    const float safeNormalZ = abs(normalLightSpace.z) > 1.0e-4f ? normalLightSpace.z : 0.0f;
    if (safeNormalZ == 0.0f)
    {
        return 0.0f;
    }

    // Positive UV Y maps to negative light-space Y because the shadow UV is flipped.
    const float2 planeSlope = clamp(normalLightSpace.xy / safeNormalZ, -8.0f, 8.0f);
    const float2 ditherLightSpace = float2(ditherWorld.x, -ditherWorld.y);
    return dot(ditherLightSpace, planeSlope);
}

void VsmReceiverProjectWorldToUvDepth(
    float3 samplePosWorldSpace,
    VsmSliceCamera lightCamera,
    out float2 uv,
    out float linearLightDepth)
{
    const float4 samplePosLightSpace = mul(float4(samplePosWorldSpace, 1.0f), lightCamera.viewProjection);
    const float safeW = max(abs(samplePosLightSpace.w), 1.0e-6f);
    uv = samplePosLightSpace.xy / safeW;
    uv = uv * 0.5f + 0.5f;
    uv.y = 1.0f - uv.y;

    const float4 samplePosLightView = mul(float4(samplePosWorldSpace, 1.0f), lightCamera.view);
    linearLightDepth = -samplePosLightView.z;
}

float2 VsmReceiverQuantizedTexelCenterLightBasis(
    float2 uv,
    VsmClipmapInfo clipmapInfo,
    VsmSliceCamera lightCamera)
{
    const float resolution =
        max((float)kVsmFixedVirtualResolution, 1.0f);
    const float2 centerUv =
        (floor(uv * resolution) + 0.5f) / resolution;
    const float2 centerNdc =
        float2(centerUv.x * 2.0f - 1.0f,
            1.0f - centerUv.y * 2.0f);
    const float2 viewPosition = centerNdc /
        float2(
            lightCamera.projection[0][0],
            lightCamera.projection[1][1]);
    return viewPosition - lightCamera.view[3].xy;
}

uint2 VsmReceiverCachedPageAtlasPixel(
    float2 currentUv,
    uint physicalPageIndex,
    Texture2D<uint> physicalPages,
    VsmSliceCamera currentLightCamera,
    float4 cachedPageViewRow,
    out float2 basisCorrectionTexels,
    out uint2 pageLocalTexel)
{
    // Page selection is performed in the current toroidal clipmap, but a
    // persistent page's texels were rasterized in its cached view basis.
    // Translate the current UV into that cached basis before taking the
    // page-local texel coordinate. Work in signed virtual texels so an exact
    // whole-page camera scroll (or a small correction across a page edge)
    // wraps to the same physical-page texel.
    const float2 viewTranslationDelta =
        cachedPageViewRow.xy - currentLightCamera.view[3].xy;
    const float4 projectedTranslationDelta =
        mul(float4(viewTranslationDelta, 0.0f, 0.0f),
            currentLightCamera.projection);
    const float2 cachedUv = currentUv +
        float2(
            projectedTranslationDelta.x * 0.5f,
            -projectedTranslationDelta.y * 0.5f);
    basisCorrectionTexels =
        (cachedUv - currentUv) * (float)kVsmFixedVirtualResolution;

    const int2 cachedVirtualTexel =
        (int2)floor(cachedUv * (float)kVsmFixedVirtualResolution);
    const int pageSize = (int)kVsmPhysicalPageSize;
    const int2 localTexel =
        ((cachedVirtualTexel % pageSize) + pageSize) % pageSize;
    pageLocalTexel = (uint2)localTexel;
    return VsmPhysicalAtlasPixel(
        physicalPageIndex,
        pageLocalTexel,
        physicalPages);
}

#if defined(VSM_RECEIVER_SCREEN_TRACE)
bool VsmReceiverIsValidCameraDepth(float depth)
{
    return depth > 0.0f &&
        asuint(depth) != 0x7F7FFFFFu;
}

struct VsmReceiverOffsetResult
{
    float distance;
    uint escaped;
    uint valid;
};

struct VsmReceiverTraceContext
{
    float cameraDepthSafety;
    float firstTraceDistance;
    float traceLogRatio;
    uint sampleCount;
    uint valid;
};

VsmReceiverTraceContext VsmReceiverPrepareReceiverTrace(
    float2 pixelCoords,
    float receiverViewDepth,
    float worldUnitsPerPixel,
    Texture2D<float> cameraLinearDepth,
    uint2 screenSize,
    uint requestedSampleCount,
    float maxTraceDistanceWorld,
    float uncertaintyScale,
    float depthSafetyScale)
{
    VsmReceiverTraceContext context =
        (VsmReceiverTraceContext)0;
    if (screenSize.x == 0u || screenSize.y == 0u ||
        pixelCoords.x < 0.0f || pixelCoords.y < 0.0f ||
        pixelCoords.x >= (float)screenSize.x ||
        pixelCoords.y >= (float)screenSize.y ||
        receiverViewDepth <= 0.0f)
    {
        return context;
    }

    const uint2 receiverPixel = min(uint2(pixelCoords), screenSize - 1u);
    const float cameraReceiverDepth =
        cameraLinearDepth.Load(int3(receiverPixel, 0));
    if (!VsmReceiverIsValidCameraDepth(cameraReceiverDepth))
    {
        return context;
    }

    const float receiverAgreementTolerance = max(
        worldUnitsPerPixel * 2.0f,
        receiverViewDepth * 1.0e-5f);
    if (abs(cameraReceiverDepth - receiverViewDepth) >
        receiverAgreementTolerance)
    {
        return context;
    }

    const float traceLimit = max(maxTraceDistanceWorld, 0.0f);
    if (traceLimit <= 1.0e-5f)
    {
        return context;
    }

    const float clampedUncertaintyScale = max(uncertaintyScale, 0.0f);
    const float cameraRepresentationUncertainty = max(
        worldUnitsPerPixel * clampedUncertaintyScale,
        1.0e-4f);
    context.cameraDepthSafety = max(
        worldUnitsPerPixel *
            (clampedUncertaintyScale + max(depthSafetyScale, 0.0f)),
        1.0e-4f);
    context.firstTraceDistance = min(
        traceLimit,
        max(cameraRepresentationUncertainty * 0.25f, 1.0e-4f));
    context.traceLogRatio = log(max(
        traceLimit / max(context.firstTraceDistance, 1.0e-6f),
        1.0f));
    context.sampleCount = clamp(requestedSampleCount, 1u, 32u);
    context.valid = 1u;
    return context;
}

bool VsmReceiverTraceEscapedAt(
    float3 sampleWorldSpace,
    VsmMainCameraInfo mainCamera,
    Texture2D<float> cameraLinearDepth,
    uint2 screenSize,
    float cameraDepthSafety,
    out bool sampleValid)
{
    sampleValid = false;
    const float4 sampleClip = mul(
        float4(sampleWorldSpace, 1.0f),
        mainCamera.viewProjection);
    if (sampleClip.w <= 1.0e-6f)
    {
        return false;
    }

    float2 sampleUv = sampleClip.xy / sampleClip.w;
    sampleUv = sampleUv * 0.5f + 0.5f;
    sampleUv.y = 1.0f - sampleUv.y;
    if (any(sampleUv < 0.0f) || any(sampleUv >= 1.0f))
    {
        return false;
    }

    const uint2 samplePixel = min(
        uint2(sampleUv * float2(screenSize)),
        screenSize - 1u);
    const float sceneDepth = cameraLinearDepth.Load(int3(samplePixel, 0));
    if (!VsmReceiverIsValidCameraDepth(sceneDepth))
    {
        return false;
    }

    // This camera projection uses clip.w = -view.z. Reuse the value already
    // produced by the view-projection transform instead of multiplying the
    // sample by the view matrix a second time.
    const float rayViewDepth = sampleClip.w;
    sampleValid = true;
    return rayViewDepth + cameraDepthSafety < sceneDepth;
}

VsmReceiverOffsetResult VsmReceiverAdaptiveReceiverOffset(
    float3 receiverWorldSpace,
    float3 traceDirection,
    VsmMainCameraInfo mainCamera,
    Texture2D<float> cameraLinearDepth,
    uint2 screenSize,
    VsmReceiverTraceContext traceContext)
{
    VsmReceiverOffsetResult result;
    result.distance = 0.0f;
    result.escaped = 0u;
    result.valid = 0u;
    if (traceContext.valid == 0u)
    {
        return result;
    }
    float lastFailedDistance = 0.0f;
    bool traceRemainedValid = true;

    [loop]
    for (uint sampleIndex = 0u;
         sampleIndex < traceContext.sampleCount;
         ++sampleIndex)
    {
        // Geometric spacing covers very different world scales while retaining
        // samples close enough to the receiver to find a tight ray origin.
        const float sampleAlpha = traceContext.sampleCount > 1u
            ? (float)sampleIndex /
                (float)(traceContext.sampleCount - 1u)
            : 1.0f;
        const float sampleDistance =
            traceContext.firstTraceDistance *
            exp(sampleAlpha * traceContext.traceLogRatio);
        const float3 sampleWorldSpace =
            receiverWorldSpace + traceDirection * sampleDistance;
        bool sampleValid;
        const bool cameraEscaped = VsmReceiverTraceEscapedAt(
            sampleWorldSpace,
            mainCamera,
            cameraLinearDepth,
            screenSize,
            traceContext.cameraDepthSafety,
            sampleValid);
        if (!sampleValid)
        {
            traceRemainedValid = false;
            break;
        }

        if (!cameraEscaped)
        {
            lastFailedDistance = sampleDistance;
            continue;
        }

        float lowerDistance = lastFailedDistance;
        float upperDistance = sampleDistance;
        [unroll]
        for (uint refinementIndex = 0u; refinementIndex < 3u; ++refinementIndex)
        {
            const float candidateDistance =
                0.5f * (lowerDistance + upperDistance);
            const float3 candidateWorldSpace =
                receiverWorldSpace +
                traceDirection * candidateDistance;
            bool candidateValid;
            const bool candidateCameraEscaped =
                VsmReceiverTraceEscapedAt(
                    candidateWorldSpace,
                    mainCamera,
                    cameraLinearDepth,
                    screenSize,
                    traceContext.cameraDepthSafety,
                    candidateValid);
            if (candidateValid && candidateCameraEscaped)
            {
                upperDistance = candidateDistance;
            }
            else
            {
                lowerDistance = candidateDistance;
            }
        }

        result.distance = upperDistance;
        result.escaped = 1u;
        result.valid = 1u;
        return result;
    }

    // Failure remains explicit. A valid sample is not proof that the ray left
    // the receiver, and using the last sample as an offset can skip real nearby
    // blockers without fixing the underlying representation error.
    result.valid = traceRemainedValid ? 1u : 0u;
    return result;
}
#endif

struct VsmReceiverProjectedPageCache
{
    uint2 virtualPageCoords;
    uint candidateIndex;
    uint pageEntry;
    uint physicalPageIndex;
    float4 cachedPageViewRow;
    uint valid;
};

VsmReceiverLookupResult VsmReceiverLookupDirectionalOcclusionProjected(
    float3 samplePosWorldSpace,
    uint preferredClipmapIndex,
    float2 preferredUv,
    float preferredLinearLightDepth,
    VsmClipmapInfo preferredClipmapInfo,
    VsmSliceCamera preferredLightCamera,
    float visualFootprintWorld,
    float2 ditherWorld,
    uint trustedClipmapIndex,
    uint trustedPhysicalPageIndex,
    uint activeClipmapCount,
    StructuredBuffer<VsmClipmapInfo> clipmapInfos,
    StructuredBuffer<VsmSliceCamera> sliceCameraBuffer,
    StructuredBuffer<VsmPhysicalPageInfo> physicalPageInfo,
    Texture2DArray<uint> pageTable,
    Texture2D<uint> physicalPages,
    inout VsmReceiverProjectedPageCache projectedPageCache,
    out VsmReceiverDebugInfo debugInfo)
{
    VsmReceiverLookupResult result = VsmReceiverInitLookupResult();
    debugInfo = VsmReceiverInitDebugInfo(preferredClipmapIndex);
    (void)preferredLinearLightDepth;
    result.visualFootprintWorld = visualFootprintWorld;
    debugInfo.visualFootprintWorld = visualFootprintWorld;

    [loop]
    for (uint attempt = 0u; attempt < 3u; ++attempt)
    {
        const uint candidateIndex = preferredClipmapIndex + attempt;
        if (candidateIndex >= activeClipmapCount)
            break;

        VsmClipmapInfo clipmapInfo = preferredClipmapInfo;
        if (attempt != 0u)
            clipmapInfo = clipmapInfos[candidateIndex];
        if (!VsmClipmapIsValid(clipmapInfo))
            continue;

        VsmSliceCamera lightCamera = preferredLightCamera;
        if (attempt != 0u)
            lightCamera = sliceCameraBuffer[candidateIndex];
        float2 uv = preferredUv;
        if (attempt != 0u)
        {
            float unusedLinearDepth;
            VsmReceiverProjectWorldToUvDepth(samplePosWorldSpace, lightCamera, uv, unusedLinearDepth);
        }

        const float2 uvDitherFromWorld = ditherWorld / max(clipmapInfo.texelWorldSize * (float)kVsmFixedVirtualResolution, 1.0e-6f);
        uv += uvDitherFromWorld;

        if (uv.x < 0.0f || uv.x > 1.0f || uv.y < 0.0f || uv.y > 1.0f)
            continue;

        const uint2 virtualPageCoords = VsmVirtualPageCoordsFromUv(uv.xy, clipmapInfo);
        const bool reuseProjectedPage =
            projectedPageCache.valid != 0u &&
            projectedPageCache.candidateIndex == candidateIndex &&
            all(projectedPageCache.virtualPageCoords == virtualPageCoords);
        uint pageEntry;
        if (reuseProjectedPage)
        {
            pageEntry = projectedPageCache.pageEntry;
        }
        else
        {
            const uint2 wrappedPageCoords =
                VsmWrappedPageCoords(
                    virtualPageCoords,
                    clipmapInfo);
            pageEntry = pageTable.Load(
                int4(wrappedPageCoords, clipmapInfo.pageTableLayer, 0));
        }

        if (attempt == 0u)
        {
            debugInfo.preferredPageEntry = pageEntry;
            if ((pageEntry & kVsmAllocatedMask) != 0u)
                debugInfo.flags |= kVsmReceiverDebugFlagPreferredAllocated;
            if ((pageEntry & kVsmDirtyMask) != 0u)
                debugInfo.flags |= kVsmReceiverDebugFlagPreferredDirty;
        }

        if ((pageEntry & kVsmAllocatedMask) == 0u)
            continue;
        if (!VsmPageEntryHasSampleableContent(pageEntry))
        {
            if (attempt == 0u)
                debugInfo.flags |= kVsmReceiverDebugFlagSampledPageUnwritten;
            continue;
        }
        const uint physicalPageIndex = reuseProjectedPage
            ? projectedPageCache.physicalPageIndex
            : pageEntry & kVsmPhysicalPageIndexMask;
        const bool receiverPageAlreadyValidated =
            candidateIndex == trustedClipmapIndex &&
            physicalPageIndex == trustedPhysicalPageIndex;
        debugInfo.sampledClipmapIndex = candidateIndex;
        debugInfo.sampledPageEntry = pageEntry;
        debugInfo.sampledPhysicalPageIndex = physicalPageIndex;
        debugInfo.actualTexelWorldSize = clipmapInfo.texelWorldSize;
        if ((pageEntry & kVsmRerenderedThisFrameMask) != 0u)
            debugInfo.flags |= kVsmReceiverDebugFlagSampledRerenderedThisFrame;

        row_major matrix cachedPageView = lightCamera.view;
        const float4 cachedPageViewRow = reuseProjectedPage
            ? projectedPageCache.cachedPageViewRow
            : physicalPageInfo[physicalPageIndex].view;
        if (!reuseProjectedPage && !receiverPageAlreadyValidated)
        {
            const uint expectedPageTag = VsmPackAbsolutePageTag(
                virtualPageCoords,
                clipmapInfo.unwrappedPageOffsetX,
                clipmapInfo.unwrappedPageOffsetY);
            if (asuint(cachedPageViewRow.w) != expectedPageTag)
            {
                if (attempt == 0u)
                    debugInfo.flags |=
                        kVsmReceiverDebugFlagCachedPageTagMismatch;
                continue;
            }
        }
        if (!reuseProjectedPage)
        {
            projectedPageCache.virtualPageCoords = virtualPageCoords;
            projectedPageCache.candidateIndex = candidateIndex;
            projectedPageCache.pageEntry = pageEntry;
            projectedPageCache.physicalPageIndex = physicalPageIndex;
            projectedPageCache.cachedPageViewRow = cachedPageViewRow;
            projectedPageCache.valid = 1u;
        }
        // Cached X/Y is consumed below to locate the persistent page, but the
        // transient composite depth was rebased to the current view when this
        // page was initialized.
        cachedPageView[3][2] = cachedPageViewRow.z;
        cachedPageView[3][3] = 1.0f;
        const float4 samplePosCurrentLightView =
            mul(float4(samplePosWorldSpace, 1.0f), lightCamera.view);
        const float linearLightDepth =
            -samplePosCurrentLightView.z;
        if (linearLightDepth <= 0.0f)
            continue;

        float2 basisCorrectionTexels;
        uint2 pageLocalTexel;
        const uint2 atlasPixel = VsmReceiverCachedPageAtlasPixel(
            uv.xy,
            physicalPageIndex,
            physicalPages,
            lightCamera,
            cachedPageViewRow,
            basisCorrectionTexels,
            pageLocalTexel);
        debugInfo.cachedBasisCorrectionTexels = basisCorrectionTexels;
        debugInfo.sampledPageLocalTexel = pageLocalTexel;
        const uint storedDepthBits = physicalPages.Load(int3(atlasPixel, 0));

        result.clipmapInfo = clipmapInfo;
        debugInfo.actualTexelWorldSize = clipmapInfo.texelWorldSize;
        result.valid = 1u;
        result.sampledLinearDepth = linearLightDepth;
        result.sampledClipmapIndex = candidateIndex;
        result.sampledPhysicalPageIndex = physicalPageIndex;
        if (storedDepthBits == kVsmClearedDepth)
        {
            // This is the texel actually selected by lookup, even when the
            // preferred clipmap fell back to a coarser one. Restricting this
            // diagnostic to attempt zero made clear coarse-page texels appear
            // healthy green.
            debugInfo.flags |=
                kVsmReceiverDebugFlagSampledTexelCleared;
            result.depthAvailable = 0u;
            result.occlusion = 0.0f;
            result.closestDepth = clipmapInfo.depthNear + clipmapInfo.depthRange;
            return result;
        }
        if (storedDepthBits == kVsmMissingDepth)
        {
            if (attempt == 0u)
                debugInfo.flags |= kVsmReceiverDebugFlagSampledDepthMissing;
            result.valid = 0u;
            continue;
        }

        const float closestDepth = VsmDecodeDepth(
            storedDepthBits,
            clipmapInfo);
        const float depthDelta = linearLightDepth - closestDepth;
        result.depthAvailable = 1u;
        result.closestDepth = closestDepth;
        result.occlusion = smoothstep(
            0.0f,
            max(visualFootprintWorld, 1.0e-6f) * 0.5f,
            depthDelta);
        debugInfo.depthDeltaTexels =
            depthDelta / max(clipmapInfo.texelWorldSize, 1.0e-6f);
        debugInfo.flags |= result.occlusion > 0.01f
            ? kVsmReceiverDebugFlagFiniteDepthShadowed
            : kVsmReceiverDebugFlagFiniteDepthLit;
        return result;
    }

    return result;
}

VsmReceiverLookupResult VsmReceiverLookupDirectionalOcclusion(
    float3 samplePosWorldSpace,
    float3 normal,
    uint activeClipmapCount,
    StructuredBuffer<VsmClipmapInfo> clipmapInfos,
    VsmMainCameraInfo mainCamera,
    StructuredBuffer<VsmSliceCamera> sliceCameraBuffer,
    StructuredBuffer<VsmPhysicalPageInfo> physicalPageInfo,
    Texture2DArray<uint> pageTable,
    Texture2D<uint> physicalPages,
    float2 ditherWorld,
    out VsmReceiverDebugInfo debugInfo)
{
    VsmReceiverLookupResult result = VsmReceiverInitLookupResult();
    if (activeClipmapCount == 0u)
    {
        debugInfo = VsmReceiverInitDebugInfo(0u);
        return result;
    }

    const uint preferredClipmapIndex = VsmSelectClipmapIndex(
        samplePosWorldSpace,
        mainCamera.positionWorldSpace.xyz,
        clipmapInfos[0].texelWorldSize,
        clipmapInfos[0].directionalLodBias,
        activeClipmapCount);
    debugInfo = VsmReceiverInitDebugInfo(preferredClipmapIndex);

    const float continuousClipLevel =
        VsmContinuousClipmapLevel(
            samplePosWorldSpace,
            mainCamera.positionWorldSpace.xyz,
            clipmapInfos[0].texelWorldSize,
            clipmapInfos[0].directionalLodBias,
            activeClipmapCount);
    const float visualFootprintWorld =
        VsmContinuousTexelWorldSize(
            samplePosWorldSpace,
            mainCamera.positionWorldSpace.xyz,
            clipmapInfos[0].texelWorldSize,
            clipmapInfos[0].directionalLodBias,
            activeClipmapCount);
    result.continuousClipLevel = continuousClipLevel;
    result.visualFootprintWorld = visualFootprintWorld;
    result.clipmapInfo = clipmapInfos[preferredClipmapIndex];
    debugInfo.continuousClipLevel = continuousClipLevel;
    debugInfo.visualFootprintWorld = visualFootprintWorld;

    // Try preferred level + up to 2 coarser fallback levels
    [loop]
    for (uint attempt = 0u; attempt < 3u; ++attempt)
    {
        const uint candidateIndex = preferredClipmapIndex + attempt;
        if (candidateIndex >= activeClipmapCount)
            break;

        const VsmClipmapInfo clipmapInfo = clipmapInfos[candidateIndex];
        if (!VsmClipmapIsValid(clipmapInfo))
            continue;

        const VsmSliceCamera lightCamera = sliceCameraBuffer[candidateIndex];
        const float4 samplePosLightSpace = mul(float4(samplePosWorldSpace, 1.0f), lightCamera.viewProjection);
        const float safeW = max(abs(samplePosLightSpace.w), 1.0e-6f);
        float3 uv = samplePosLightSpace.xyz / safeW;
        uv.xy = uv.xy * 0.5f + 0.5f;
        uv.y = 1.0f - uv.y;

        if (uv.x < 0.0f || uv.x > 1.0f || uv.y < 0.0f || uv.y > 1.0f || uv.z < 0.0f || uv.z > 1.0f)
            continue;

        const float2 uvDitherFromWorld = ditherWorld / max(clipmapInfo.texelWorldSize * (float)kVsmFixedVirtualResolution, 1.0e-6f);
        uv.xy += uvDitherFromWorld;

        if (uv.x < 0.0f || uv.x > 1.0f || uv.y < 0.0f || uv.y > 1.0f)
            continue;

        const uint2 virtualPageCoords = VsmVirtualPageCoordsFromUv(uv.xy, clipmapInfo);
        const uint2 wrappedPageCoords = VsmWrappedPageCoords(virtualPageCoords, clipmapInfo);
        const uint pageEntry = pageTable.Load(int4(wrappedPageCoords, clipmapInfo.pageTableLayer, 0));

        if (attempt == 0u)
        {
            debugInfo.preferredPageEntry = pageEntry;
            if ((pageEntry & kVsmAllocatedMask) != 0u)
                debugInfo.flags |= kVsmReceiverDebugFlagPreferredAllocated;
            if ((pageEntry & kVsmDirtyMask) != 0u)
                debugInfo.flags |= kVsmReceiverDebugFlagPreferredDirty;
        }

        if ((pageEntry & kVsmAllocatedMask) == 0u)
            continue;
        if (!VsmPageEntryHasSampleableContent(pageEntry))
        {
            if (attempt == 0u)
                debugInfo.flags |= kVsmReceiverDebugFlagSampledPageUnwritten;
            continue;
        }
        const uint physicalPageIndex = pageEntry & kVsmPhysicalPageIndexMask;
        StructuredBuffer<VsmPhysicalPageInfo> pageMetadata =
            ResourceDescriptorHeap[ResourceDescriptorIndex(
                Vsm::PhysicalPageInfo)];
        const uint4 physicalMeta = pageMetadata[physicalPageIndex].meta;
        const uint expectedVirtualAddress =
            wrappedPageCoords.y * kVsmMaxPageTableResolution +
            wrappedPageCoords.x;
        if ((physicalMeta.z &
                kVsmPhysicalPageResidentFlag) == 0u ||
            physicalMeta.x != expectedVirtualAddress ||
            physicalMeta.w != clipmapInfo.pageTableLayer)
        {
            if (attempt == 0u)
                debugInfo.flags |=
                    kVsmReceiverDebugFlagPhysicalOwnerMismatch;
            continue;
        }
        if ((physicalMeta.y &
                kVsmClearEpochPendingMask) != 0u)
        {
            debugInfo.flags |=
                kVsmReceiverDebugFlagSyntheticEmptyCompletion;
        }
        debugInfo.sampledClipmapIndex = candidateIndex;
        debugInfo.sampledPageEntry = pageEntry;
        debugInfo.sampledPhysicalPageIndex = physicalPageIndex;
        debugInfo.actualTexelWorldSize = clipmapInfo.texelWorldSize;
        if ((pageEntry & kVsmRerenderedThisFrameMask) != 0u)
            debugInfo.flags |= kVsmReceiverDebugFlagSampledRerenderedThisFrame;

        row_major matrix cachedPageView = lightCamera.view;
        const float4 cachedPageViewRow =
            physicalPageInfo[physicalPageIndex].view;
        const uint expectedPageTag = VsmPackAbsolutePageTag(
            virtualPageCoords,
            clipmapInfo.unwrappedPageOffsetX,
            clipmapInfo.unwrappedPageOffsetY);
        if (asuint(cachedPageViewRow.w) != expectedPageTag)
        {
            if (attempt == 0u)
                debugInfo.flags |=
                    kVsmReceiverDebugFlagCachedPageTagMismatch;
            continue;
        }
        // Cached X/Y is consumed below to locate the persistent page, but the
        // transient composite depth was rebased to the current view when this
        // page was initialized.
        cachedPageView[3][2] = cachedPageViewRow.z;
        cachedPageView[3][3] = 1.0f;
        const float4 samplePosCurrentLightView =
            mul(float4(samplePosWorldSpace, 1.0f), lightCamera.view);
        const float linearLightDepth =
            -samplePosCurrentLightView.z +
            VsmReceiverPlaneDepthBias(normal, lightCamera, ditherWorld);
        if (linearLightDepth <= 0.0f)
            continue;

        float2 basisCorrectionTexels;
        uint2 pageLocalTexel;
        const uint2 atlasPixel = VsmReceiverCachedPageAtlasPixel(
            uv.xy,
            physicalPageIndex,
            physicalPages,
            lightCamera,
            cachedPageViewRow,
            basisCorrectionTexels,
            pageLocalTexel);
        debugInfo.cachedBasisCorrectionTexels = basisCorrectionTexels;
        debugInfo.sampledPageLocalTexel = pageLocalTexel;

        const uint storedDepthBits = physicalPages.Load(int3(atlasPixel, 0));
        if (storedDepthBits == kVsmClearedDepth)
        {
            // Report the state of the page that was actually sampled. Coarse
            // fallback samples are just as authoritative as attempt zero.
            debugInfo.flags |=
                kVsmReceiverDebugFlagSampledTexelCleared;
            result.clipmapInfo = clipmapInfo;
            result.valid = 1u;
            result.depthAvailable = 0u;
            result.occlusion = 0.0f;
            result.closestDepth = clipmapInfo.depthNear + clipmapInfo.depthRange;
            result.sampledClipmapIndex = candidateIndex;
            result.sampledPhysicalPageIndex = physicalPageIndex;
            return result;
        }
        if (storedDepthBits == kVsmMissingDepth)
        {
            if (attempt == 0u)
                debugInfo.flags |= kVsmReceiverDebugFlagSampledDepthMissing;
            continue;
        }

        const float closestDepth = VsmDecodeDepth(
            storedDepthBits,
            clipmapInfo);
        result.clipmapInfo = clipmapInfo;
        debugInfo.actualTexelWorldSize = clipmapInfo.texelWorldSize;
        result.valid = 1u;
        result.depthAvailable = 1u;
        result.closestDepth = closestDepth;
        result.sampledClipmapIndex = candidateIndex;
        result.sampledPhysicalPageIndex = physicalPageIndex;
        const float depthDelta = linearLightDepth - closestDepth;
        result.occlusion = smoothstep(
            0.0f,
            visualFootprintWorld * 0.5f,
            depthDelta);
        debugInfo.depthDeltaTexels =
            depthDelta / max(clipmapInfo.texelWorldSize, 1.0e-6f);
        debugInfo.flags |= result.occlusion > 0.01f
            ? kVsmReceiverDebugFlagFiniteDepthShadowed
            : kVsmReceiverDebugFlagFiniteDepthLit;
        return result;
    }

    return result;
}

// A directional light's occlusion at a receiver (0 lit, 1 shadowed): the receiver's lookup, softened by SMRT when it is on and
// the light has a source angle. The rays follow the direction the pages were rendered from (VsmFrameInfo), which a host may hold
// behind the light's true one (VSM/VsmLightDirection.h). blueNoise is the host's 2D blue noise
// (its xy decorrelate the rays). With collectClipComparison (VsmDebugViewNeedsClipComparison) debugInfo also compares the
// sampled clip with the next coarser one.
float VsmDirectionalOcclusion(
    VsmReceiverInput input,
    float sourceHalfAngleDegrees,
    Texture2D<float4> blueNoiseTex,
    bool collectClipComparison,
    out VsmReceiverDebugInfo debugInfo)
{
    const float2 pixelCoords = input.pixel;
    const float3 fragPosWorldSpace = input.positionWS;
    const float3 normal = input.normalWS;
    StructuredBuffer<VsmClipmapInfo> clipmapInfos = ResourceDescriptorHeap[ResourceDescriptorIndex(Vsm::ClipmapInfo)];
    ConstantBuffer<VsmFrameInfo> vsmFrame = VsmFrameBuffer();
    StructuredBuffer<VsmSliceCamera> sliceCameraBuffer = ResourceDescriptorHeap[ResourceDescriptorIndex(Vsm::SliceCameras)];
    StructuredBuffer<VsmPhysicalPageInfo> physicalPageInfo = ResourceDescriptorHeap[ResourceDescriptorIndex(Vsm::PhysicalPageInfo)];
    Texture2DArray<uint> pageTable = ResourceDescriptorHeap[ResourceDescriptorIndex(Vsm::PageTable)];
    Texture2D<uint> physicalPages = ResourceDescriptorHeap[ResourceDescriptorIndex(Vsm::PhysicalPages)];

    const uint activeClipmapCount = min(vsmFrame.directionalClipmapCount, kVsmClipmapCount);
    const float3 lightToFrag = -vsmFrame.directionalLightDirection;
    // The receiver lookup is a single depth compare, and it is the shadow when SMRT is off or none of its rays is valid.
    // Taken at the receiver itself, a sloped surface compares against its own quantized depth and shows acne (bands across
    // lit surfaces), so the lookup moves off the surface along the normal by a few texels of the clipmap it reads.
    float3 receiverLookupPosition = fragPosWorldSpace;
    if (activeClipmapCount != 0u)
    {
        const float receiverTexelWorldSize = VsmContinuousTexelWorldSize(
            fragPosWorldSpace,
            vsmFrame.primary.positionWorldSpace.xyz,
            clipmapInfos[0].texelWorldSize,
            clipmapInfos[0].directionalLodBias,
            activeClipmapCount);
        receiverLookupPosition += normalize(normal) * (receiverTexelWorldSize * kVsmReceiverNormalOffsetTexels);
    }
    const VsmReceiverLookupResult receiverLookup = VsmReceiverLookupDirectionalOcclusion(
        receiverLookupPosition,
        normal,
        activeClipmapCount,
        clipmapInfos,
        vsmFrame.primary,
        sliceCameraBuffer,
        physicalPageInfo,
        pageTable,
        physicalPages,
        float2(0.0f, 0.0f),
        debugInfo);
    const float hardShadow = receiverLookup.occlusion;
    const VsmMainCameraInfo mainCamera = vsmFrame.primary;
    const float cameraFootprintWorld =
        VsmReceiverCameraWorldUnitsPerPixel(
            fragPosWorldSpace,
            mainCamera,
            vsmFrame.primaryZNear,
            vsmFrame.renderHeight);
    const float visualFootprintWorld =
        max(receiverLookup.visualFootprintWorld, 1.0e-5f);
    debugInfo.cameraFootprintWorld = cameraFootprintWorld;

    if (collectClipComparison &&
        receiverLookup.valid != 0u &&
        receiverLookup.depthAvailable != 0u &&
        debugInfo.sampledClipmapIndex != 0xFFFFFFFFu)
    {
        const uint comparisonClipmapIndex =
            debugInfo.sampledClipmapIndex + 1u;
        debugInfo.comparisonClipmapIndex = comparisonClipmapIndex;
        if (comparisonClipmapIndex < activeClipmapCount)
        {
            const VsmSliceCamera
                comparisonLightCamera =
                    sliceCameraBuffer[comparisonClipmapIndex];
            float2 comparisonUv;
            float comparisonLinearDepth;
            VsmReceiverProjectWorldToUvDepth(
                fragPosWorldSpace,
                comparisonLightCamera,
                comparisonUv,
                comparisonLinearDepth);
            const uint baseClipmapIndex =
                debugInfo.sampledClipmapIndex;
            const VsmSliceCamera baseLightCamera =
                sliceCameraBuffer[baseClipmapIndex];
            float2 baseUv;
            float baseLinearDepth;
            VsmReceiverProjectWorldToUvDepth(
                fragPosWorldSpace,
                baseLightCamera,
                baseUv,
                baseLinearDepth);
            (void)baseLinearDepth;
            const float2 baseTexelCenterLightBasis =
                VsmReceiverQuantizedTexelCenterLightBasis(
                    baseUv,
                    clipmapInfos[baseClipmapIndex],
                    baseLightCamera);
            const float2 comparisonTexelCenterLightBasis =
                VsmReceiverQuantizedTexelCenterLightBasis(
                    comparisonUv,
                    clipmapInfos[comparisonClipmapIndex],
                    comparisonLightCamera);
            debugInfo.comparisonGridOffsetTexels =
                (comparisonTexelCenterLightBasis -
                    baseTexelCenterLightBasis) /
                max(
                    clipmapInfos[baseClipmapIndex].texelWorldSize,
                    1.0e-6f);

            VsmReceiverProjectedPageCache comparisonPageCache =
                (VsmReceiverProjectedPageCache)0;
            VsmReceiverDebugInfo comparisonDebugInfo;
            const VsmReceiverLookupResult comparisonLookup =
                VsmReceiverLookupDirectionalOcclusionProjected(
                    fragPosWorldSpace,
                    comparisonClipmapIndex,
                    comparisonUv,
                    comparisonLinearDepth,
                    clipmapInfos[comparisonClipmapIndex],
                    comparisonLightCamera,
                    receiverLookup.visualFootprintWorld,
                    float2(0.0f, 0.0f),
                    0xFFFFFFFFu,
                    0xFFFFFFFFu,
                    comparisonClipmapIndex + 1u,
                    clipmapInfos,
                    sliceCameraBuffer,
                    physicalPageInfo,
                    pageTable,
                    physicalPages,
                    comparisonPageCache,
                    comparisonDebugInfo);
            if (comparisonLookup.valid != 0u &&
                comparisonLookup.depthAvailable != 0u)
            {
                const bool baseShadowed =
                    receiverLookup.occlusion > 0.01f;
                const bool comparisonShadowed =
                    comparisonLookup.occlusion > 0.01f;
                debugInfo.comparisonFlags =
                    0x1u |
                    (baseShadowed != comparisonShadowed ? 0x2u : 0u) |
                    (baseShadowed ? 0x4u : 0u) |
                    (comparisonShadowed ? 0x8u : 0u);
                debugInfo.comparisonDepthDeltaTexels =
                    comparisonDebugInfo.depthDeltaTexels;
            }
        }
    }

    const uint rayCount = vsmFrame.smrtRayCount;
    const uint samplesPerRay = vsmFrame.smrtSamplesPerRay;
    if (rayCount == 0u || samplesPerRay == 0u || sourceHalfAngleDegrees <= 0.0f || receiverLookup.valid == 0u)
    {
        return hardShadow;
    }

    uint2 blueNoiseSize;
    blueNoiseTex.GetDimensions(blueNoiseSize.x, blueNoiseSize.y);
    const uint2 pixelCoordsInt = uint2(pixelCoords);

    const float clampedRayAngleDegrees = min(
        sourceHalfAngleDegrees,
        vsmFrame.smrtMaxRayAngleFromLightDegrees);
    const float coneAngleRadians = VsmReceiverRadiansFromDegrees(clampedRayAngleDegrees);
    if (coneAngleRadians <= 0.0f)
    {
        return hardShadow;
    }

    // The world-unit length is only a cap. A ray tilted off the light drifts sideways in the shadow map as it goes, and
    // past the receiver's neighborhood it reads pages nothing allocated, which rejects the ray. Bounding the drift in
    // texels of the clipmap the rays read makes the trace length follow the shadow map's resolution, not the world's units.
    const float lateralDriftLimitWorld =
        max(vsmFrame.smrtMaxLateralTexels, 1.0f) *
        receiverLookup.clipmapInfo.texelWorldSize /
        max(tan(coneAngleRadians), 1.0e-4f);
    const float maxTraceDistance = min(
        vsmFrame.smrtMaxTraceDistanceWorld *
            vsmFrame.smrtRayLengthScale,
        lateralDriftLimitWorld);
    if (maxTraceDistance <= 1.0e-5f)
    {
        return hardShadow;
    }

    const uint receiverClipmapIndex =
        debugInfo.sampledClipmapIndex != 0xFFFFFFFFu ?
        debugInfo.sampledClipmapIndex :
        debugInfo.preferredClipmapIndex;
    const VsmSliceCamera receiverLightCamera =
        sliceCameraBuffer[receiverClipmapIndex];
#if defined(VSM_RECEIVER_SCREEN_TRACE)
    Texture2D<float> cameraLinearDepth =
        VsmHostPrimaryLinearDepth();
    VsmReceiverTraceContext receiverTraceContext =
        (VsmReceiverTraceContext)0;
    if (vsmFrame.receiverTraceEnabled != 0u)
    {
        receiverTraceContext = VsmReceiverPrepareReceiverTrace(
            pixelCoords,
            input.viewDepth,
            cameraFootprintWorld,
            cameraLinearDepth,
            uint2(vsmFrame.renderWidth, vsmFrame.renderHeight),
            vsmFrame.receiverTraceSampleCount,
            vsmFrame.receiverTraceMaxDistanceWorld,
            vsmFrame.receiverTraceUncertaintyScale,
            vsmFrame.receiverTraceDepthSafetyScale);
    }
#endif

    const float3 baseFragToLight = normalize(lightToFrag);
    float3 tangent;
    float3 bitangent;
    VsmReceiverBuildOrthonormalBasis(baseFragToLight, tangent, bitangent);

    float2 rayStartUv;
    float rayStartLinearDepth;
    VsmReceiverProjectWorldToUvDepth(fragPosWorldSpace, receiverLightCamera, rayStartUv, rayStartLinearDepth);

    const float2 blueNoiseBase = blueNoiseTex.Load(int3(pixelCoordsInt % blueNoiseSize, 0)).xy;
    const float2 rotation = frac(blueNoiseBase + VsmReceiverSmrtRotation(pixelCoordsInt, vsmFrame.frameIndex));
    const float lightDiskTan = tan(coneAngleRadians);
    const float invSampleIntervals =
        1.0f / (float)max(samplesPerRay > 1u ? samplesPerRay - 1u : 1u, 1u);
    float visibleRayCount = 0.0f;
    float validRayCount = 0.0f;
    [loop]
    for (uint rayIndex = 0u; rayIndex < rayCount; ++rayIndex)
    {
        const int2 rayBnOffset = int2(
            VsmReceiverR2Sequence(rayIndex + 1u) *
            float2(blueNoiseSize));
        const float2 rayBn = blueNoiseTex.Load(int3((pixelCoordsInt + rayBnOffset) % blueNoiseSize, 0)).xy;
        float2 xi = VsmReceiverHammersley2D(rayIndex, rayCount);
        xi = frac(xi + rotation + rayBn);
        const float diskRadius = sqrt(xi.x);
        const float diskAngle = kVsmReceiverTwoPi * xi.y;
        const float2 diskSample = diskRadius * float2(cos(diskAngle), sin(diskAngle));

        const float rayJitter = frac(rotation.x + (float)rayIndex * 0.618033988749895f);
        const float3 rayDirection = normalize(
            baseFragToLight +
            tangent * (diskSample.x * lightDiskTan) +
            bitangent * (diskSample.y * lightDiskTan));
        float rayNear = max(cameraFootprintWorld * 0.25f, 1.0e-4f);
#if defined(VSM_RECEIVER_SCREEN_TRACE)
        if (vsmFrame.receiverTraceEnabled != 0u)
        {
            const VsmReceiverOffsetResult receiverOffset =
                VsmReceiverAdaptiveReceiverOffset(
                    fragPosWorldSpace,
                    rayDirection,
                    mainCamera,
                    cameraLinearDepth,
                    uint2(
                        vsmFrame.renderWidth,
                        vsmFrame.renderHeight),
                    receiverTraceContext);
            if (receiverOffset.escaped != 0u)
            {
                // Bound physical ray-origin displacement in screen-space
                // terms. A grazing screen trace may require an arbitrarily
                // long world-space distance to exceed the depth margin; using
                // that full distance skips real blockers and causes peter-pan.
                const float maximumReceiverOffset =
                    cameraFootprintWorld * max(
                        vsmFrame.receiverTraceUncertaintyScale +
                            vsmFrame.receiverTraceDepthSafetyScale,
                        0.25f);
                rayNear = max(
                    min(receiverOffset.distance, maximumReceiverOffset),
                    1.0e-4f);
            }
            else if (receiverOffset.valid != 0u)
            {
                // Failure to exceed a camera-depth safety margin is not proof
                // of occlusion: the pixel-sized margin grows in world units
                // with distance. Only a direction below the receiver's
                // shading horizon is definitively self-occluded. Otherwise
                // retain the small baseline origin and let VSM evidence decide.
                if (dot(normalize(normal), rayDirection) <= 0.0f)
                {
                    validRayCount += 1.0f;
                    continue;
                }
            }
            else
            {
                // Off-screen or unavailable camera depth is unknown. Keep the
                // baseline origin rather than converting missing evidence into
                // either shadow or a large receiver offset.
            }
        }
#endif
        // Receiver suppression does not consume the configured blocker-search
        // span. Every ray starts at its own proven-safe point and receives the
        // full SMRT trace distance beyond it.
        const float rayFar = rayNear + maxTraceDistance;
        const float rayLogRatio = log(max(rayFar / rayNear, 1.0f));
        const float3 rayEndWorldSpace =
            fragPosWorldSpace + rayDirection * rayFar;
        float2 rayEndUv;
        float rayEndLinearDepth;
        VsmReceiverProjectWorldToUvDepth(rayEndWorldSpace, receiverLightCamera, rayEndUv, rayEndLinearDepth);

        bool rayHit = false;
        bool rayHadValidSample = false;
        bool rayHadUnknownSample = false;
        bool rayObservedFreeSpace = false;
        bool rayEndpointBehindSurface = false;
        bool previousFiniteDepthValid = false;
        float previousDepthDelta = 0.0f;
        float previousDepthTolerance = 0.0f;
        float previousSampleDistance = 0.0f;
        VsmReceiverProjectedPageCache projectedPageCache =
            (VsmReceiverProjectedPageCache)0;
        [loop]
        for (uint sampleIndex = 0u; sampleIndex < samplesPerRay; ++sampleIndex)
        {
            // Trace from the lightward endpoint back toward the receiver. A
            // receiver in hard shadow starts behind the blocker, so marching
            // receiver-to-light and treating that state as a hit preserves the
            // hard-shadow silhouette instead of testing whether an angled ray
            // actually crosses the blocker. Keep both endpoints exact; jitter
            // only interior strata.
            float sampleLogAlpha = samplesPerRay > 1u
                ? 1.0f - (float)sampleIndex * invSampleIntervals
                : 1.0f;
            if (sampleIndex > 0u && sampleIndex + 1u < samplesPerRay)
            {
                sampleLogAlpha = saturate(
                    sampleLogAlpha +
                    (rayJitter - 0.5f) * invSampleIntervals * 0.5f);
            }
            const float sampleDistance =
                rayNear * exp(sampleLogAlpha * rayLogRatio);
            const float rayAlpha = saturate(sampleDistance / rayFar);
            const float3 samplePosWorldSpace = lerp(fragPosWorldSpace, rayEndWorldSpace, rayAlpha);
            const float2 sampleUv = lerp(rayStartUv, rayEndUv, rayAlpha);
            const float sampleLinearDepth = lerp(rayStartLinearDepth, rayEndLinearDepth, rayAlpha);
            VsmReceiverDebugInfo unusedDebugInfo;
            const VsmReceiverLookupResult raySample = VsmReceiverLookupDirectionalOcclusionProjected(
                samplePosWorldSpace,
                receiverClipmapIndex,
                sampleUv,
                sampleLinearDepth,
                receiverLookup.clipmapInfo,
                receiverLightCamera,
                visualFootprintWorld,
                float2(0.0f, 0.0f),
                receiverLookup.sampledClipmapIndex,
                receiverLookup.sampledPhysicalPageIndex,
                activeClipmapCount,
                clipmapInfos,
                sliceCameraBuffer,
                physicalPageInfo,
                pageTable,
                physicalPages,
                projectedPageCache,
                unusedDebugInfo);

            if (raySample.valid == 0u)
            {
                // An unallocated or otherwise invalid page is unknown, so it
                // cannot bridge a depth crossing between two known regions.
                rayHadUnknownSample = true;
                previousFiniteDepthValid = false;
                continue;
            }

            // A valid cleared texel is positive evidence that this portion of
            // the ray is free. It makes the ray eligible for the visibility
            // estimator even though there is no finite surface to compare.
            rayHadValidSample = true;
            if (raySample.depthAvailable == 0u)
            {
                rayObservedFreeSpace = true;
                previousFiniteDepthValid = false;
                continue;
            }

            const float closestDepth = raySample.closestDepth;
            const float refDepth = raySample.sampledLinearDepth;
            const float depthDelta = refDepth - closestDepth;
            // Use the continuous receiver footprint rather than the actual
            // fallback clip texel. The latter doubles at clip boundaries and
            // may jump several levels on fallback. Depth tolerance must also
            // remain independent of trace length; coupling it to tFar caused
            // longer traces to widen the dead zone and miss nearby blockers.
            const float depthTolerance = max(
                visualFootprintWorld * 0.15f,
                abs(refDepth) * 1.0e-4f);

            if (sampleIndex == 0u && depthDelta > depthTolerance)
            {
                rayEndpointBehindSurface = true;
            }

            if (depthDelta < -depthTolerance)
            {
                rayObservedFreeSpace = true;
            }

            if (previousFiniteDepthValid &&
                previousDepthDelta < -previousDepthTolerance &&
                depthDelta > depthTolerance)
            {
                // Moving light-to-receiver, a real intersection changes the
                // signed separation from in front of a surface to behind it.
                // Reject large discontinuous jumps: those are normally the
                // ray entering a blocker silhouette after it has already
                // passed the blocker's depth, which is a miss rather than a
                // surface crossing.
                const float stepDistance = max(
                    previousSampleDistance - sampleDistance,
                    1.0e-4f);
                const float maximumContinuousDeltaChange =
                    stepDistance * 4.0f;
                if (abs(depthDelta - previousDepthDelta) <=
                    maximumContinuousDeltaChange)
                {
                    rayHit = true;
                    break;
                }
            }

            previousFiniteDepthValid = true;
            previousDepthDelta = depthDelta;
            previousDepthTolerance = depthTolerance;
            previousSampleDistance = sampleDistance;
        }

        // Retain conservative occlusion only when the exact lightward endpoint
        // is definitively behind a finite surface. Samples which merely remain
        // inside the tolerance band are unresolved, not proof of a blocker.
        if (!rayHit && rayEndpointBehindSurface && !rayObservedFreeSpace)
        {
            rayHit = true;
        }

        if (rayHadValidSample && (rayHit || !rayHadUnknownSample))
        {
            validRayCount += 1.0f;
            visibleRayCount += rayHit ? 0.0f : 1.0f;
        }
    }

    if (validRayCount <= 0.0f)
    {
        return hardShadow;
    }

    float shadow = 1.0f - (visibleRayCount / validRayCount);

    // Umbra-safe dither to break banding
    const float ditherNoise = (rotation.x - 0.5f) * 0.06f;
    if (shadow > 0.015f && shadow < 0.985f)
    {
        shadow = saturate(shadow + ditherNoise);
    }

    return shadow;
}

// The same, for hosts that pass the light's direction: it is not used.
float VsmDirectionalOcclusion(
    VsmReceiverInput input,
    float3 lightDirectionWS,
    float sourceHalfAngleDegrees,
    Texture2D<float4> blueNoiseTex,
    bool collectClipComparison,
    out VsmReceiverDebugInfo debugInfo)
{
    return VsmDirectionalOcclusion(input, sourceHalfAngleDegrees, blueNoiseTex, collectClipComparison, debugInfo);
}

// ---------------------------------------------------------------------------------------------------------------------
// Spot and point lights. A light's faces are perspective virtual shadow maps (LocalShadowSelection.h); firstSlice is its
// first slice, that of its first face (BasicRenderer: LightInfo::shadowViewInfoIndex). Each face's mip 0 fills its first slice and mips
// 1-7 share its second. A receiver looks in the mip its pixel footprint selects, the one page marking requested
// (VsmLocalSelectMip), then coarser ones down to the last, which marking always requests.

// The face of a cube that a direction from the light falls in: +X, -X, +Y, -Y, +Z, -Z.
uint VsmReceiverCubeFace(float3 lightToPoint)
{
    const float3 a = abs(lightToPoint);
    if (a.x >= a.y && a.x >= a.z)
    {
        return lightToPoint.x >= 0.0f ? 0u : 1u;
    }
    if (a.y >= a.z)
    {
        return lightToPoint.y >= 0.0f ? 2u : 3u;
    }
    return lightToPoint.z >= 0.0f ? 4u : 5u;
}

// The face uv and view depth of a world position in a face, false when the face does not see it.
bool VsmReceiverProjectToLocalFace(
    float3 positionWS,
    VsmSliceCamera faceCamera,
    out float2 faceUv,
    out float viewDepth)
{
    const float4 clip = mul(float4(positionWS, 1.0f), faceCamera.viewProjection);
    faceUv = float2(clip.x / max(clip.w, 1.0e-8f) * 0.5f + 0.5f, 0.5f - clip.y / max(clip.w, 1.0e-8f) * 0.5f);
    viewDepth = clip.w;
    return clip.w > 0.0f && clip.z >= 0.0f && clip.z <= clip.w && all(faceUv >= 0.0f) && all(faceUv <= 1.0f);
}

// Depth stored at a face texel of one mip: kVsmMissingDepth when its page is not resident with content.
// cachedPageCoord and cachedPageEntry hold the last page looked up (0xFFFFFFFF before the first): filter taps mostly share
// a page, and reusing its entry saves a dependent page table load per tap.
uint VsmReceiverLoadLocalFaceDepth(
    uint faceFirstSlice,
    uint mip,
    float2 faceUv,
    VsmClipmapInfo faceInfo,
    Texture2DArray<uint> pageTable,
    Texture2D<uint> physicalPages,
    inout uint2 cachedPageCoord,
    inout uint cachedPageEntry)
{
    const float2 canvasUv = VsmLocalMipCanvasUv(faceUv, mip);
    const uint2 pageCoord = min((uint2)(canvasUv * (float)kVsmMaxPageTableResolution),
        (kVsmMaxPageTableResolution - 1u).xx);
    if (any(pageCoord != cachedPageCoord))
    {
        cachedPageCoord = pageCoord;
        cachedPageEntry = pageTable.Load(int4(pageCoord, faceFirstSlice + VsmLocalMipSliceOffset(mip), 0));
    }
    if (!VsmPageEntryHasSampleableContent(cachedPageEntry))
    {
        return kVsmMissingDepth;
    }
    const uint2 texel = VsmVirtualTexelCoordsFromUv(canvasUv, kVsmFixedVirtualResolution);
    const uint2 atlasPixel = VsmPhysicalAtlasPixel(
        cachedPageEntry & kVsmPhysicalPageIndexMask, texel, physicalPages);
    return physicalPages.Load(int3(atlasPixel, 0));
}

// Occlusion (0 lit, 1 shadowed) of a receiver by a spot or point light's virtual shadow map. pixelWorldSize is the
// receiver's screen pixel width in the world. A bilinear-weighted 2x2 comparison softens the edge over a texel.
// With collectDebug, debugInfo describes the lookup for the VSM debug views, as the sun's lookup does: its clip indices
// are the face's mips (preferred = selected, sampled = the one that had content) and its pages are the receiver's own.
float VsmLocalOcclusion(
    uint firstSlice,
    float3 positionWS,
    float3 normalWS,
    float pixelWorldSize,
    bool collectDebug,
    inout VsmReceiverDebugInfo debugInfo)
{
    if (firstSlice < kVsmFirstLocalSlice || firstSlice >= kVsmMaxSliceCount)
    {
        return 0.0f;
    }
    StructuredBuffer<VsmClipmapInfo> clipmapInfos =
        ResourceDescriptorHeap[ResourceDescriptorIndex(Vsm::ClipmapInfo)];
    StructuredBuffer<VsmSliceCamera> shadowCameras =
        ResourceDescriptorHeap[ResourceDescriptorIndex(Vsm::SliceCameras)];
    Texture2DArray<uint> pageTable = ResourceDescriptorHeap[ResourceDescriptorIndex(Vsm::PageTable)];
    Texture2D<uint> physicalPages = ResourceDescriptorHeap[ResourceDescriptorIndex(Vsm::PhysicalPages)];

    const VsmClipmapInfo firstInfo = clipmapInfos[firstSlice];
    if (!VsmClipmapIsValid(firstInfo) || !VsmClipmapIsLocal(firstInfo))
    {
        return 0.0f;
    }
    const float3 lightPosition = float3(firstInfo.worldOriginX, firstInfo.worldOriginY, firstInfo.worldOriginZ);
    // Past the range the light adds nothing and marking requested no pages (VsmMarkLocalFaceBlocks).
    if (distance(positionWS, lightPosition) > firstInfo.depthNear + firstInfo.depthRange)
    {
        return 0.0f;
    }
    const uint face = (firstInfo.flags & kVsmClipmapCubeFlag) != 0u
        ? VsmReceiverCubeFace(positionWS - lightPosition)
        : 0u;
    const uint faceFirstSlice = firstSlice + face * kVsmLocalSlicesPerFace;
    if (faceFirstSlice >= kVsmMaxSliceCount)
    {
        return 0.0f;
    }
    const VsmClipmapInfo faceInfo = clipmapInfos[faceFirstSlice];
    const VsmSliceCamera faceCamera = shadowCameras[faceFirstSlice];
    if (!VsmClipmapIsValid(faceInfo))
    {
        return 0.0f;
    }

    float2 faceUv;
    float viewDepth;
    if (!VsmReceiverProjectToLocalFace(positionWS, faceCamera, faceUv, viewDepth))
    {
        return 0.0f;
    }
    const float continuousMip =
        VsmLocalContinuousMip(pixelWorldSize, faceInfo.texelWorldSize * viewDepth, faceInfo.directionalLodBias);
    const uint selectedMip = VsmLocalSelectMip(continuousMip);
    if (collectDebug)
    {
        debugInfo.preferredClipmapIndex = selectedMip;
        debugInfo.continuousClipLevel = continuousMip;
        debugInfo.cameraFootprintWorld = pixelWorldSize;
    }

    [loop]
    for (uint mip = selectedMip; mip < kVsmLocalMipCount; ++mip)
    {
        // Offset along the normal by a texel and a half, so a surface does not compare against its own depth.
        const float texelWorldSize = faceInfo.texelWorldSize * viewDepth * exp2((float)mip);
        float2 offsetUv;
        float offsetDepth;
        if (!VsmReceiverProjectToLocalFace(positionWS + normalWS * (1.5f * texelWorldSize), faceCamera, offsetUv, offsetDepth))
        {
            offsetUv = faceUv;
            offsetDepth = viewDepth;
        }
        // A bilinear-weighted 2x2 comparison: the edge softens over one texel, as the hardware's comparison filter would.
        const float mipResolution = (float)(kVsmFixedVirtualResolution >> mip);
        const float2 texelPosition = offsetUv * mipResolution - 0.5f;
        const float2 baseTexel = floor(texelPosition);
        const float2 fraction = texelPosition - baseTexel;
        const float depthBias = texelWorldSize;
        uint2 cachedPageCoord = 0xFFFFFFFFu.xx;
        uint cachedPageEntry = 0u;
        float shadowedWeight = 0.0f;
        float sampleWeight = 0.0f;
        bool anyFiniteDepth = false;
        // The receiver's own texel and page, for the debug views.
        uint centerDepthBits = kVsmMissingDepth;
        uint centerPageEntry = 0u;
        if (collectDebug)
        {
            uint2 centerPageCoord = 0xFFFFFFFFu.xx;
            centerDepthBits = VsmReceiverLoadLocalFaceDepth(
                faceFirstSlice, mip, offsetUv, faceInfo, pageTable, physicalPages, centerPageCoord, centerPageEntry);
            if (mip == selectedMip)
            {
                debugInfo.preferredPageEntry = centerPageEntry;
                if ((centerPageEntry & kVsmAllocatedMask) != 0u)
                {
                    debugInfo.flags |= kVsmReceiverDebugFlagPreferredAllocated;
                    if (!VsmPageEntryHasSampleableContent(centerPageEntry))
                    {
                        debugInfo.flags |= kVsmReceiverDebugFlagSampledPageUnwritten;
                    }
                }
                if ((centerPageEntry & kVsmDirtyMask) != 0u)
                {
                    debugInfo.flags |= kVsmReceiverDebugFlagPreferredDirty;
                }
            }
        }
        [unroll]
        for (uint tap = 0u; tap < 4u; ++tap)
        {
            const float2 corner = float2(tap & 1u, tap >> 1u);
            const float2 tapUv = saturate((baseTexel + corner + 0.5f) / mipResolution);
            const float2 axisWeights = lerp(1.0f - fraction, fraction, corner);
            const uint depthBits = VsmReceiverLoadLocalFaceDepth(
                faceFirstSlice, mip, tapUv, faceInfo, pageTable, physicalPages, cachedPageCoord, cachedPageEntry);
            if (depthBits == kVsmMissingDepth)
            {
                continue;
            }
            const float weight = axisWeights.x * axisWeights.y;
            sampleWeight += weight;
            anyFiniteDepth = anyFiniteDepth || depthBits != kVsmClearedDepth;
            if (depthBits != kVsmClearedDepth &&
                offsetDepth - depthBias > VsmDecodeDepth(depthBits, faceInfo))
            {
                shadowedWeight += weight;
            }
        }
        if (sampleWeight <= 0.0f)
        {
            continue; // Not resident at this mip: fall back to a coarser one.
        }
        const float occlusion = shadowedWeight / sampleWeight;
        if (collectDebug)
        {
            const uint sampledEntry = VsmPageEntryHasSampleableContent(centerPageEntry)
                ? centerPageEntry
                : cachedPageEntry;
            const uint physicalPageIndex = sampledEntry & kVsmPhysicalPageIndexMask;
            debugInfo.sampledClipmapIndex = mip;
            debugInfo.sampledPageEntry = sampledEntry;
            debugInfo.sampledPhysicalPageIndex = physicalPageIndex;
            debugInfo.actualTexelWorldSize = texelWorldSize;
            debugInfo.sampledPageLocalTexel =
                (uint2)(offsetUv * mipResolution) % kVsmPhysicalPageSize;
            if ((sampledEntry & kVsmRerenderedThisFrameMask) != 0u)
            {
                debugInfo.flags |= kVsmReceiverDebugFlagSampledRerenderedThisFrame;
            }
            StructuredBuffer<VsmPhysicalPageInfo> pageMetadata =
                ResourceDescriptorHeap[ResourceDescriptorIndex(Vsm::PhysicalPageInfo)];
            if ((pageMetadata[physicalPageIndex].meta.y & kVsmClearEpochPendingMask) != 0u)
            {
                debugInfo.flags |= kVsmReceiverDebugFlagSyntheticEmptyCompletion;
            }
            if (centerDepthBits != kVsmMissingDepth && centerDepthBits != kVsmClearedDepth)
            {
                debugInfo.depthDeltaTexels =
                    (offsetDepth - depthBias - VsmDecodeDepth(centerDepthBits, faceInfo)) /
                    max(texelWorldSize, 1.0e-6f);
            }
            if (!anyFiniteDepth)
            {
                // Every tap is a texel no caster reached: lit because the page is empty there.
                debugInfo.flags |= kVsmReceiverDebugFlagSampledTexelCleared;
            }
            debugInfo.flags |= occlusion > 0.01f
                ? kVsmReceiverDebugFlagFiniteDepthShadowed
                : kVsmReceiverDebugFlagFiniteDepthLit;
        }
        return occlusion;
    }
    return 0.0f;
}

#if defined(VSM_RECEIVER_TELEMETRY)
// Only a pass that binds Vsm::Stats and Vsm::ReceiverHistory as UAVs may define VSM_RECEIVER_TELEMETRY (BasicRenderer: the
// primary deferred pass, with frame telemetry on). One atomic per wave per counter.
#define VSM_RECEIVER_COUNT(statsBuffer, field, predicate) \
    { \
        const uint vsmReceiverCount = WaveActiveCountBits(predicate); \
        if (WaveIsFirstLane() && vsmReceiverCount != 0u) \
        { \
            InterlockedAdd(statsBuffer[0].field, vsmReceiverCount); \
        } \
    }

// Counts a receiver lookup's outcome into Vsm::Stats and its flicker against the previous frame (Vsm::ReceiverHistory).
// shadow is the receiver's final occlusion; linearDepth its view depth.
void VsmReceiverRecordTelemetry(
    VsmReceiverDebugInfo debugInfo,
    float shadow,
    uint2 pixel,
    float3 positionWS,
    float linearDepth)
{
    ConstantBuffer<VsmFrameInfo> vsmFrame = VsmFrameBuffer();
    const VsmMainCameraInfo mainCamera = vsmFrame.primary;
    RWStructuredBuffer<VsmStats> stats =
        ResourceDescriptorHeap[ResourceDescriptorIndex(Vsm::Stats)];
    const uint preferred = debugInfo.preferredClipmapIndex;
    const uint sampled = debugInfo.sampledClipmapIndex;
    const bool noSample = sampled == 0xFFFFFFFFu;
    const bool preferredMissed = sampled != preferred;
    const uint entry = debugInfo.preferredPageEntry;
    const bool allocated = (entry & kVsmAllocatedMask) != 0u;
    const bool visited = (entry & kVsmVisitedMask) != 0u;
    const bool hasContent = (entry &
        (kVsmContentValidMask | kVsmDynamicContentMask)) != 0u;

    VSM_RECEIVER_COUNT(stats, receiverLookupPixels, true);
    VSM_RECEIVER_COUNT(stats, receiverPreferredSampledPixels, !preferredMissed);
    VSM_RECEIVER_COUNT(stats, receiverFallbackOnePixels, !noSample && sampled == preferred + 1u);
    VSM_RECEIVER_COUNT(stats, receiverFallbackTwoPixels, !noSample && sampled == preferred + 2u);
    VSM_RECEIVER_COUNT(stats, receiverNoSamplePixels, noSample);
    VSM_RECEIVER_COUNT(stats, receiverPreferredUnallocatedPixels, preferredMissed && !allocated);
    VSM_RECEIVER_COUNT(stats, receiverPreferredNotVisitedPixels, preferredMissed && allocated && !visited);
    VSM_RECEIVER_COUNT(stats, receiverPreferredNoContentPixels, preferredMissed && allocated && visited && !hasContent);
    VSM_RECEIVER_COUNT(stats, receiverPreferredTagMismatchPixels, preferredMissed &&
        (debugInfo.flags & kVsmReceiverDebugFlagCachedPageTagMismatch) != 0u);
    VSM_RECEIVER_COUNT(stats, receiverPreferredDepthMissingPixels, preferredMissed &&
        (debugInfo.flags & kVsmReceiverDebugFlagSampledDepthMissing) != 0u);
    VSM_RECEIVER_COUNT(stats, receiverTexelClearedPixels,
        (debugInfo.flags & kVsmReceiverDebugFlagSampledTexelCleared) != 0u);
    VSM_RECEIVER_COUNT(stats, receiverShadowedPixels, shadow > 0.5f);

    // Flicker: reproject to the previous frame's pixel and compare outcomes.
    // Slices ping-pong on the full frame number; a texel is only trusted when
    // the previous frame wrote it and its depth matches this surface.
    RWTexture2DArray<uint4> history =
        ResourceDescriptorHeap[OptionalResourceDescriptorIndex(Vsm::ReceiverHistory)];
    const uint frameNumber = vsmFrame.frameIndex;
    const uint writeSlice = frameNumber & 1u;
    const uint readSlice = writeSlice ^ 1u;
    const uint shadow8 = (uint)round(saturate(shadow) * 255.0f);
    const bool hard = (debugInfo.flags & kVsmReceiverDebugFlagFiniteDepthShadowed) != 0u;
    const uint clip5 = min(sampled, 31u);
    const uint packed = shadow8 | (hard ? 0x100u : 0u) | (clip5 << 9u) | 0x8000u;

    const float3 previousViewPos = mul(float4(positionWS, 1.0f), mainCamera.prevView).xyz;
    const float4 previousClip = mul(float4(previousViewPos, 1.0f), mainCamera.prevJitteredProjection);
    bool historyValid = false;
    uint4 previous = uint4(0u, 0u, 0u, 0u);
    if (previousClip.w > 1.0e-6f)
    {
        const float2 previousNdc = previousClip.xy / previousClip.w;
        const float2 previousUv = float2(previousNdc.x * 0.5f + 0.5f, 0.5f - previousNdc.y * 0.5f);
        const float2 screen = float2(vsmFrame.renderWidth, vsmFrame.renderHeight);
        if (all(previousUv >= 0.0f) && all(previousUv < 1.0f))
        {
            const uint2 previousPixel = min((uint2)(previousUv * screen), (uint2)screen - 1u);
            previous = history[uint3(previousPixel, readSlice)];
            const float previousLinearDepth = -previousViewPos.z;
            historyValid =
                (previous.x & 0x8000u) != 0u &&
                previous.w == frameNumber - 1u &&
                abs(asfloat(previous.z) - previousLinearDepth) <= 0.02f * max(previousLinearDepth, 1.0e-3f);
        }
    }
    history[uint3(pixel, writeSlice)] = uint4(packed, debugInfo.sampledPhysicalPageIndex, asuint(linearDepth), frameNumber);

    const uint previousShadow8 = previous.x & 0xFFu;
    const bool previousHard = (previous.x & 0x100u) != 0u;
    const uint previousClip5 = (previous.x >> 9u) & 31u;
    const uint shadowChange = shadow8 > previousShadow8 ? shadow8 - previousShadow8 : previousShadow8 - shadow8;
    const bool flip = historyValid && shadowChange > 127u;
    const bool hardFlip = historyValid && hard != previousHard;
    const bool clipChanged = previousClip5 != clip5;
    const bool samePage = !clipChanged && previous.y == debugInfo.sampledPhysicalPageIndex;
    VSM_RECEIVER_COUNT(stats, receiverHistoryValidPixels, historyValid);
    VSM_RECEIVER_COUNT(stats, receiverFlipPixels, flip);
    VSM_RECEIVER_COUNT(stats, receiverHardFlipPixels, hardFlip);
    VSM_RECEIVER_COUNT(stats, receiverFlipClipChangedPixels, flip && clipChanged);
    VSM_RECEIVER_COUNT(stats, receiverFlipSamePagePixels, flip && samePage);
    VSM_RECEIVER_COUNT(stats, receiverFlipPageChangedPixels, flip && !clipChanged && !samePage);
    VSM_RECEIVER_COUNT(stats, receiverHardFlipSamePagePixels, hardFlip && samePage);
    VSM_RECEIVER_COUNT(stats, receiverSoftOnlyFlipPixels, flip && !hardFlip);
    VSM_RECEIVER_COUNT(stats, receiverFlipToLitPixels, flip && shadow8 < previousShadow8);
    if (flip && !clipChanged && !samePage && clip5 < kVsmClipmapCount)
    {
        InterlockedAdd(stats[0].receiverFlipPageChangedByClip[clip5], 1u);
    }
    if (all(pixel == uint2(vsmFrame.renderWidth / 2u, vsmFrame.renderHeight / 2u)))
    {
        stats[0].receiverProbe[0] = packed;
        stats[0].receiverProbe[1] = debugInfo.sampledPhysicalPageIndex;
        stats[0].receiverProbe[2] = historyValid ? previous.x : 0u;
        stats[0].receiverProbe[3] = historyValid ? previous.y : 0xFFFFFFFFu;
    }
}
#endif

// ---------------------------------------------------------------------------------------------------------------------
// The debug views of a receiver's lookup (VSM/VsmDebugViews.h names them for a host's menu). A host maps its output type to
// one, collects the debugged light's VsmReceiverDebugInfo and shows VsmReceiverDebugColor, or for the physical page view
// VsmReceiverDebugPhysicalPageId, an id to colour.
static const uint kVsmDebugViewNone = 0xFFFFFFFFu;
static const uint kVsmDebugViewPreferredClipmap = 0u;
static const uint kVsmDebugViewSampledClipmap = 1u;
static const uint kVsmDebugViewPageState = 2u;
static const uint kVsmDebugViewPhysicalPage = 3u;
static const uint kVsmDebugViewRerenderedThisFrame = 4u;
static const uint kVsmDebugViewCachedBasisCorrection = 5u;
static const uint kVsmDebugViewPageLocalTexel = 6u;
static const uint kVsmDebugViewDepthMargin = 7u;
static const uint kVsmDebugViewClipComparison = 8u;
static const uint kVsmDebugViewClipGridOffset = 9u;
static const uint kVsmDebugViewTraceFootprint = 10u;
static const uint kVsmDebugViewCount = 11u;

// Whether the view needs VsmDirectionalOcclusion's clip comparison.
bool VsmDebugViewNeedsClipComparison(uint view)
{
    return view == kVsmDebugViewClipComparison || view == kVsmDebugViewClipGridOffset;
}

// The physical page the lookup sampled plus one; 0 when it sampled none.
uint VsmReceiverDebugPhysicalPageId(VsmReceiverDebugInfo debugInfo)
{
    return debugInfo.sampledPhysicalPageIndex == 0xFFFFFFFFu ? 0u : (debugInfo.sampledPhysicalPageIndex + 1u);
}

// The view's colour for a lookup; black for kVsmDebugViewPhysicalPage (an id: VsmReceiverDebugPhysicalPageId) and for none.
float3 VsmReceiverDebugColor(uint view, VsmReceiverDebugInfo debugInfo)
{
    switch (view)
    {
    case kVsmDebugViewPreferredClipmap:
        return VsmReceiverDebugClipmapColor(debugInfo.preferredClipmapIndex);
    case kVsmDebugViewSampledClipmap:
        return VsmReceiverDebugClipmapColor(debugInfo.sampledClipmapIndex);
    case kVsmDebugViewPageState:
        return VsmReceiverDebugPageStateColor(debugInfo);
    case kVsmDebugViewRerenderedThisFrame:
        return VsmReceiverDebugRerenderedThisFrameColor(debugInfo);
    case kVsmDebugViewCachedBasisCorrection:
        return VsmReceiverDebugCachedBasisColor(debugInfo);
    case kVsmDebugViewPageLocalTexel:
        return VsmReceiverDebugPageLocalTexelColor(debugInfo);
    case kVsmDebugViewDepthMargin:
        return VsmReceiverDebugDepthMarginColor(debugInfo);
    case kVsmDebugViewClipComparison:
        return VsmReceiverDebugClipComparisonColor(debugInfo);
    case kVsmDebugViewClipGridOffset:
        return VsmReceiverDebugClipGridOffsetColor(debugInfo);
    case kVsmDebugViewTraceFootprint:
        return VsmReceiverDebugTraceFootprintColor(debugInfo);
    default:
        return float3(0.0f, 0.0f, 0.0f);
    }
}

#endif // VSM_RECEIVER_HLSLI
