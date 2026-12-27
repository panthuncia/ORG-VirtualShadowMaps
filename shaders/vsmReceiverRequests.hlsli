#ifndef VSM_RECEIVER_REQUESTS_HLSLI
#define VSM_RECEIVER_REQUESTS_HLSLI

// How a receiver that is not in the primary linear depth asks for the shadow pages it reads. The page management marks pages from that
// depth, so a surface in front of a distant background, or of none, would read pages nothing requested. Its fragments call this while
// they shade with vsm.receiver; the next frame marks the pages of their depths with the opaque ones (Vsm::ReceiverRequests in
// vsmClipmap.hlsli). Until those are drawn, one frame later, the lookup falls back to the coarser pages it finds, else to none.
//
// The pass declares Vsm::ReceiverRequests for unordered access. A pixel shader that calls this needs [earlydepthstencil] where it has a
// depth test, or fragments that fail the test request pages too.

#include "VsmShaders/vsmClipmap.hlsli"

// pixel: the fragment's in the primary view. viewDepth: its positive view depth there.
void VsmRequestReceiverPages(uint2 pixel, float viewDepth)
{
    ConstantBuffer<VsmFrameInfo> vsmFrame = VsmFrameBuffer();
    if (!(viewDepth > 0.0f && viewDepth < asfloat(kVsmFarthestDepthBits)) ||
        any(pixel >= uint2(vsmFrame.renderWidth, vsmFrame.renderHeight)))
    {
        return;
    }
    const uint tileIndex = VsmReceiverRequestTileIndex(pixel / kVsmMarkTileSize, vsmFrame.renderWidth);
    if (tileIndex >= kVsmReceiverRequestMaxTileCount)
    {
        return;
    }
    RWStructuredBuffer<uint> requests = ResourceDescriptorHeap[ResourceDescriptorIndex(Vsm::ReceiverRequests)];

    // Everything is read first: a tile's fragments nearly all find what they would write, and a stale read only costs a write.
    const uint4 header = VsmReceiverRequestHeader(
        vsmFrame.frameIndex, vsmFrame.renderWidth, vsmFrame.renderHeight, vsmFrame.primaryZNear);
    if (any(uint4(requests[0], requests[1], requests[2], requests[3]) != header))
    {
        // Every fragment of the frame writes the same.
        requests[0] = header.x;
        requests[1] = header.y;
        requests[2] = header.z;
        requests[3] = header.w;
    }

    const uint tileWord = kVsmReceiverRequestHeaderWords + tileIndex * kVsmReceiverRequestTileWords;
    const uint depthBits = asuint(viewDepth);
    const uint nearness = kVsmFarthestDepthBits - depthBits;
    const uint depthBin = 1u << (uint)VsmReceiverRequestBinPosition(viewDepth, vsmFrame.primaryZNear);
    uint ignored = 0u;
    if (requests[tileWord] < nearness)
    {
        InterlockedMax(requests[tileWord], nearness, ignored);
    }
    if (requests[tileWord + 1u] < depthBits)
    {
        InterlockedMax(requests[tileWord + 1u], depthBits, ignored);
    }
    if ((requests[tileWord + 2u] & depthBin) == 0u)
    {
        InterlockedOr(requests[tileWord + 2u], depthBin, ignored);
    }
}

#endif // VSM_RECEIVER_REQUESTS_HLSLI
