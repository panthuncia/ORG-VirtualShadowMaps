// The VSM's receiver requests and page marking for glass_receiver_requests_gpu.cpp, which renames the entry it wants to CSMain on the
// command line. As in vsm_kernels_test.hlsl, a slot name is its heap index, in the order of the test's Slot.
#define ResourceDescriptorIndex(name) (name)
#define OptionalResourceDescriptorIndex(name) (name)
namespace Vsm
{
    enum Slot : uint
    {
        Frame, ClipmapInfo, SliceCameras, ReceiverRequests,
        // The test's own: see glass_receiver_requests_gpu.cpp.
        TestTileWork, TestTileCount, TestMask, TestList, TestCount, TestCases, TestResults, TestDepth,
        // Named by entries the test does not run.
        ViewSlices, PhysicalPageInfo, PageTable, PhysicalPages
    };
}
#include "VsmShaders/vsmPageManagement.hlsl"
#include "VsmShaders/vsmReceiverRequests.hlsli"

// The linear depth of a frame: sky, but for the pixels from cases[0].xy on, at cases[0].z when that is above 0.
[numthreads(8, 8, 1)]
void TestFillDepthCSMain(uint3 id : SV_DispatchThreadID)
{
    RWTexture2D<float> depth = ResourceDescriptorHeap[Vsm::TestDepth];
    RWStructuredBuffer<float4> cases = ResourceDescriptorHeap[Vsm::TestCases];
    depth[id.xy] = cases[0].z > 0.0f && all((float2)id.xy >= cases[0].xy) ? cases[0].z : asfloat(kVsmFarthestDepthBits);
}

// Transparent fragments: cases[i] = a pixel and its view depth (0: no fragment).
[numthreads(16, 1, 1)]
void TestShadeCSMain(uint3 id : SV_DispatchThreadID)
{
    RWStructuredBuffer<float4> cases = ResourceDescriptorHeap[Vsm::TestCases];
    VsmRequestReceiverPages((uint2)cases[id.x].xy, cases[id.x].z);
}

bool TestPageMarked(uint2 page, uint slice)
{
    RWStructuredBuffer<uint> masks = ResourceDescriptorHeap[Vsm::TestMask];
    const uint2 block = VsmBlockCoordFromPageCoord(page);
    return (masks[VsmBlockLinearIndex(block, slice)] & VsmBlockMaskForPageRect(page, page, VsmBlockOriginFromBlockCoord(block))) != 0u;
}

// cases[i] = a world position, and in w how many pages the clips scrolled along x. The result: whether the page its receiver samples
// first this frame is marked, whether the page that had this place in the table's logical coordinates before the scroll is, the clip,
// and the page's x.
[numthreads(16, 1, 1)]
void TestCheckCSMain(uint3 id : SV_DispatchThreadID)
{
    ConstantBuffer<VsmFrameInfo> frame = VsmFrameBuffer();
    StructuredBuffer<VsmClipmapInfo> clips = ResourceDescriptorHeap[Vsm::ClipmapInfo];
    StructuredBuffer<VsmSliceCamera> cameras = ResourceDescriptorHeap[Vsm::SliceCameras];
    RWStructuredBuffer<float4> cases = ResourceDescriptorHeap[Vsm::TestCases];
    RWStructuredBuffer<uint4> results = ResourceDescriptorHeap[Vsm::TestResults];
    const float3 positionWS = cases[id.x].xyz;
    const uint clip = VsmSelectClipmapIndex(positionWS, frame.primary.positionWorldSpace.xyz,
        clips[0].texelWorldSize, clips[0].directionalLodBias, frame.directionalClipmapCount);
    const float3 projected = VsmProjectWorldToShadowProjected(positionWS, cameras[clip].viewProjection);
    const uint2 page = VsmVirtualPageCoordsFromUv(float2(projected.x * 0.5f + 0.5f, 0.5f - projected.y * 0.5f), clips[clip]);
    const uint2 pageBefore = page + uint2((uint)cases[id.x].w, 0u);
    results[id.x] = uint4(TestPageMarked(page, clip) ? 1u : 0u, TestPageMarked(pageBefore, clip) ? 1u : 0u, clip, page.x);
}
