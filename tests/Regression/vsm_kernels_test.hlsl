// Review 2026-12-26, area vsm: the VSM's page management kernels for vsm_kernels_gpu.cpp, which renames the entry it wants to
// CSMain on the command line. As in BasicRenderer/tests/data/terrain_rvt_frame_test.hlsl, the program compiler's slot scan does
// not run here: a slot name is its heap index, in the order of the test's Slot.
#define ResourceDescriptorIndex(name) (name)
#define OptionalResourceDescriptorIndex(name) (name)
namespace Vsm
{
    enum Slot : uint
    {
        Frame, ClipmapInfo, SliceCameras,
        // The test's own: see vsm_kernels_gpu.cpp.
        TestTileWork, TestTileCount, TestMask, TestList, TestCount, TestCases, TestResults,
        // Named by entries the test does not run.
        ViewSlices, PhysicalPageInfo, PageTable, PhysicalPages
    };
}
#include "VsmShaders/vsmPageManagement.hlsl"

// Whether a page's bit is set in the marked blocks.
bool ReviewPageMarked(uint2 page, uint slice)
{
    RWStructuredBuffer<uint> masks = ResourceDescriptorHeap[Vsm::TestMask];
    const uint2 block = VsmBlockCoordFromPageCoord(page);
    const uint bit = VsmBlockMaskForPageRect(page, page, VsmBlockOriginFromBlockCoord(block));
    return (masks[VsmBlockLinearIndex(block, slice)] & bit) != 0u;
}

// One thread per case: a pixel's uv and linear depth (cases[i] = uv.xy, depth). The result: the clip its receiver prefers, a bit
// for each of that clip and the two coarser ones a receiver falls back to (VsmReceiver) whose page under the point is marked,
// and the preferred clip's page.
[numthreads(16, 1, 1)]
void ReviewCheckMarksCSMain(uint3 id : SV_DispatchThreadID)
{
    ConstantBuffer<VsmFrameInfo> frame = VsmFrameBuffer();
    StructuredBuffer<VsmClipmapInfo> clips = ResourceDescriptorHeap[Vsm::ClipmapInfo];
    StructuredBuffer<VsmSliceCamera> cameras = ResourceDescriptorHeap[Vsm::SliceCameras];
    StructuredBuffer<float4> cases = ResourceDescriptorHeap[Vsm::TestCases];
    RWStructuredBuffer<uint4> results = ResourceDescriptorHeap[Vsm::TestResults];

    const VsmMainCameraInfo camera = VsmMarkDepthCamera(frame.primary);
    const float3 positionWS = VsmWorldSpaceFromScreenUv(cases[id.x].xy, cases[id.x].z, camera);
    const uint preferred = VsmSelectClipmapIndex(positionWS, camera.positionWorldSpace.xyz,
        clips[0].texelWorldSize, clips[0].directionalLodBias, frame.directionalClipmapCount);
    uint marked = 0u;
    uint2 preferredPage = 0u;
    for (uint i = 0u; i < 3u; ++i)
    {
        const uint clip = preferred + i;
        if (clip >= frame.directionalClipmapCount)
        {
            break;
        }
        const float3 projected = VsmProjectWorldToShadowProjected(positionWS, cameras[clip].viewProjection);
        const float2 uv = float2(projected.x * 0.5f + 0.5f, 0.5f - projected.y * 0.5f);
        const uint2 page = VsmVirtualPageCoordsFromUv(uv, clips[clip]);
        if (i == 0u)
        {
            preferredPage = page;
        }
        marked |= ReviewPageMarked(page, clip) ? (1u << i) : 0u;
    }
    results[id.x] = uint4(preferred, marked, preferredPage);
}

// cases[i] = the last frame's allocation requests, free pages, reusable pages, and the pool's page count. The result: the
// pressure bias the setup would aim for, with an automatic bias scale of 1.
[numthreads(16, 1, 1)]
void ReviewPressureCSMain(uint3 id : SV_DispatchThreadID)
{
    StructuredBuffer<float4> cases = ResourceDescriptorHeap[Vsm::TestCases];
    RWStructuredBuffer<uint4> results = ResourceDescriptorHeap[Vsm::TestResults];
    VsmStats stats = (VsmStats)0;
    stats.allocationRequestCount = (uint)cases[id.x].x;
    stats.freePhysicalPageCount = (uint)cases[id.x].y;
    stats.reusablePhysicalPageCount = (uint)cases[id.x].z;
    const float percentage = VsmAllocationPercentage(stats, (uint)cases[id.x].w);
    results[id.x] = uint4(asuint(percentage), asuint(VsmPressureFeedbackLodBias(percentage, 1.0f)), 0u, 0u);
}

// cases[i] = a pixel's uv and linear depth. The result: whether the page its receiver samples in the first local face is marked,
// that page's mip, and the page.
[numthreads(16, 1, 1)]
void ReviewCheckFaceMarksCSMain(uint3 id : SV_DispatchThreadID)
{
    ConstantBuffer<VsmFrameInfo> frame = VsmFrameBuffer();
    StructuredBuffer<VsmClipmapInfo> clips = ResourceDescriptorHeap[Vsm::ClipmapInfo];
    StructuredBuffer<VsmSliceCamera> cameras = ResourceDescriptorHeap[Vsm::SliceCameras];
    StructuredBuffer<float4> cases = ResourceDescriptorHeap[Vsm::TestCases];
    RWStructuredBuffer<uint4> results = ResourceDescriptorHeap[Vsm::TestResults];

    const VsmMainCameraInfo camera = VsmMarkDepthCamera(frame.primary);
    const VsmClipmapInfo info = clips[kVsmFirstLocalSlice];
    const float3 positionWS = VsmWorldSpaceFromScreenUv(cases[id.x].xy, cases[id.x].z, camera);
    const float4 clip = mul(float4(positionWS, 1.0f), cameras[kVsmFirstLocalSlice].viewProjection);
    const float2 faceUv = float2(clip.x / clip.w * 0.5f + 0.5f, 0.5f - clip.y / clip.w * 0.5f);
    const float pixelWorldSize = 2.0f * abs(camera.projectionInverse[1][1]) / (float)frame.renderHeight * cases[id.x].z;
    const uint mip = VsmLocalSelectMip(VsmLocalContinuousMip(pixelWorldSize, info.texelWorldSize * clip.w, info.directionalLodBias));
    const uint2 page = VsmLocalMipPageOrigin(mip) + (uint2)(faceUv * (float)VsmLocalMipPagesPerAxis(mip));
    results[id.x] = uint4(ReviewPageMarked(page, kVsmFirstLocalSlice + VsmLocalMipSliceOffset(mip)) ? 1u : 0u, mip, page);
}

// cases[i] = a sphere; the face camera is slice 0's. The result: whether the face sees it, and its uv extent.
[numthreads(16, 1, 1)]
void ReviewFaceBoundsCSMain(uint3 id : SV_DispatchThreadID)
{
    StructuredBuffer<float4> cases = ResourceDescriptorHeap[Vsm::TestCases];
    StructuredBuffer<VsmSliceCamera> cameras = ResourceDescriptorHeap[Vsm::SliceCameras];
    RWStructuredBuffer<uint4> results = ResourceDescriptorHeap[Vsm::TestResults];
    float2 uvMin, uvMax;
    const bool seen = VsmProjectSphereToLocalFaceUvBounds(cases[id.x].xyz, cases[id.x].w, cameras[0], uvMin, uvMax);
    results[id.x] = uint4(seen ? 1u : 0u, asuint(uvMax - uvMin), 0u);
}
