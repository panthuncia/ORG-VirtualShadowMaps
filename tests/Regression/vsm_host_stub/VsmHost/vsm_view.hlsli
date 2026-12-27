// The VSM's host view interface for the kernel tests of this folder: the linear depth is at heap index 63, which only
// glass_receiver_requests_gpu.cpp fills (the others never run VsmBuildMarkTilesCSMain, the pass that reads it).
#ifndef VSM_REVIEW_HOST_VIEW_STUB_HLSLI
#define VSM_REVIEW_HOST_VIEW_STUB_HLSLI
#define VsmHostPrimaryLinearDepth() ResourceDescriptorHeap[63]
#endif
