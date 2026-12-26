// Review round 7, area vsm: the bounds invalidation's kernel for vsm7_invalidate_wrap_seam_gpu.cpp, which renames the entry it
// wants to CSMain on the command line. As in ../Regression/vsm_kernels_test.hlsl, a slot name is its heap index, in the order of
// the test's Slot.
#define ResourceDescriptorIndex(name) (name)
#define OptionalResourceDescriptorIndex(name) (name)
namespace Vsm
{
    enum Slot : uint
    {
        Frame, ClipmapInfo, SliceCameras,
        // The test's own.
        TestBounds, TestDirtyFlags, TestMetadata, TestStats, TestPageTable,
        // Named by entries the test does not run.
        ViewSlices, PhysicalPageInfo, PageTable, PhysicalPages
    };
}
#include "VsmShaders/vsmPageManagement.hlsl"

// Maps every page of slice 0 to the physical page of its own address, with valid content. Dispatched over the table.
[numthreads(8, 8, 1)]
void ReviewFillPageTableCSMain(uint3 id : SV_DispatchThreadID)
{
    RWTexture2DArray<uint> pageTable = ResourceDescriptorHeap[Vsm::TestPageTable];
    pageTable[uint3(id.xy, 0u)] = kVsmAllocatedMask | kVsmContentValidMask | (id.y * kVsmMaxPageTableResolution + id.x);
}
