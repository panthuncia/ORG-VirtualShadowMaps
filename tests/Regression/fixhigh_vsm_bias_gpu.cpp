// Review round 2, area fixhigh: the automatic LOD bias of the sun's clips when local lights alone overfill the page pool. The
// production setup kernel (VsmSetupCSMain) runs once a frame on the GPU (WARP with BR_GPU_TESTS_WARP=1); between frames the test
// writes the page statistics a simple scene would leave. Harness as in tests/Regression/vsm_kernels_gpu.cpp, whose shader
// wrapper it compiles; runs from the renderer's runtime directory.
//
// The scene: `local` pages the local faces need, which the sun's bias does not change, and `sun` pages at bias 0, a quarter for
// every step of bias (a step doubles the texel in both directions).
// Expected value: the bias is there to bring the pages that do not fit down to the pool. At bias 4 the sun needs 1/256 of its
// pages (6 of 4096 here), so more bias frees nothing and only blurs the sun's shadows. 4 is a generous bound.
//
// A fix that counts the local faces' pages on their own adds an input to VsmStats, which WriteDemand must then fill.
// Returns 0 pass, 1 bug, 2 broken control or setup.
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <string>
#include <vector>

#include "SlabGpuHarness.h"

#include <ORGVirtualShadowMaps/VsmLayout.h>

namespace {

using slab_gpu_test::Check;
using slab_gpu_test::ComPtr;

constexpr uint32_t kRootConstants = 48; // MiscUintRootConstants (orgModuleAbi.hlsli)
constexpr uint32_t kPool = 4096;
constexpr uint32_t kPages = org::vsm::VsmFixedVirtualPageCountPerAxis;
constexpr uint32_t kClips = org::vsm::VsmDefaultClipmapCount;

// Heap indices.
enum Slot : uint32_t { PageTable, PageMetadata, AllocationCount, DirtyFlags, Stats, ClipmapInfo, FallbackCount, SlotCount };

class SetupKernel {
public:
	SetupKernel() {
		bool isWarp = false;
		device = slab_gpu_test::TestDevice(isWarp);
		D3D12_ROOT_PARAMETER1 constants{};
		constants.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
		constants.Constants = { 4, 0, kRootConstants };
		D3D12_VERSIONED_ROOT_SIGNATURE_DESC desc{};
		desc.Version = D3D_ROOT_SIGNATURE_VERSION_1_1;
		desc.Desc_1_1 = { 1, &constants, 0, nullptr, D3D12_ROOT_SIGNATURE_FLAG_CBV_SRV_UAV_HEAP_DIRECTLY_INDEXED };
		ComPtr<ID3DBlob> blob, errors;
		Check(D3D12SerializeVersionedRootSignature(&desc, &blob, &errors), "root signature");
		Check(device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&root)), "root");
		D3D12_DESCRIPTOR_HEAP_DESC heapDesc{ D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 16, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0 };
		Check(device->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(&heap)), "descriptor heap");
		Check(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)), "fence");

		Texture();
		Structured(PageMetadata, kPool, sizeof(org::vsm::VsmPhysicalPageInfo));
		Structured(AllocationCount, 1, sizeof(uint32_t));
		Structured(DirtyFlags, kPool / 32u, sizeof(uint32_t));
		Structured(Stats, 1, sizeof(org::vsm::VsmStats));
		Structured(ClipmapInfo, org::vsm::VsmMaxSliceCount, sizeof(org::vsm::VsmClipmapInfo));
		Structured(FallbackCount, 1, sizeof(uint32_t));

		const std::vector<uint8_t> shader = slab_gpu_test::CompileComputeShader(VSM_REGRESSION_SHADER,
			std::vector<std::wstring>{ VSM_REGRESSION_STUB_DIR, GPU_TEST_INCLUDE_DIR, MODULE_ABI_INCLUDE_DIR },
			std::vector<std::wstring>{ L"VsmSetupCSMain=CSMain" }, nullptr, L"cs_6_6");
		D3D12_COMPUTE_PIPELINE_STATE_DESC pipelineDesc{};
		pipelineDesc.pRootSignature = root.Get();
		pipelineDesc.CS = { shader.data(), shader.size() };
		Check(device->CreateComputePipelineState(&pipelineDesc, IID_PPV_ARGS(&pipeline)), "pipeline");
	}

	org::vsm::VsmStats& PageStats() { return *reinterpret_cast<org::vsm::VsmStats*>(memory[Stats]); }

	// One frame's setup of the first 8 x 8 entries of slice 0, which holds the thread that updates the bias.
	void Run() {
		auto* const clips = reinterpret_cast<org::vsm::VsmClipmapInfo*>(memory[ClipmapInfo]);
		for (uint32_t clip = 0; clip < kClips; ++clip) { // uploaded every frame
			clips[clip] = org::vsm::VsmClipmapInfo{};
			clips[clip].pageTableLayer = clips[clip].clipLevel = clip;
			clips[clip].texelWorldSize = 0.001f * std::exp2(static_cast<float>(clip));
			clips[clip].flags = org::vsm::VsmClipmapValidFlag;
			clips[clip].directionalLodBias = 0.0f;
		}
		// vsmSetupRootConstants.h, in order.
		std::array<uint32_t, kRootConstants> constants{};
		constants[0] = PageTable;
		constants[1] = PageMetadata;
		constants[2] = AllocationCount;
		constants[3] = DirtyFlags;
		constants[4] = kPages | (kClips << 8u) | (kPool << 16u);
		constants[5] = kPool / 32u;
		constants[6] = Stats;
		constants[7] = ClipmapInfo;
		constants[8] = 1u << 5u; // VSM_SETUP_AUTO_BIAS_ENABLED_BIT
		constants[11] = std::bit_cast<uint32_t>(1.0f); // the automatic bias' scale, the default
		constants[12] = FallbackCount;

		ComPtr<ID3D12CommandAllocator> allocator;
		Check(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_COMPUTE, IID_PPV_ARGS(&allocator)), "allocator");
		ComPtr<ID3D12GraphicsCommandList> list;
		Check(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_COMPUTE, allocator.Get(), pipeline.Get(), IID_PPV_ARGS(&list)), "list");
		ID3D12DescriptorHeap* heaps[] = { heap.Get() };
		list->SetDescriptorHeaps(1, heaps);
		list->SetComputeRootSignature(root.Get());
		list->SetComputeRoot32BitConstants(0, kRootConstants, constants.data(), 0);
		list->Dispatch(1, 1, 1);
		Check(list->Close(), "close");
		ID3D12CommandQueue* const queue = slab_gpu_test::TestQueue(device);
		ID3D12CommandList* lists[] = { list.Get() };
		queue->ExecuteCommandLists(1, lists);
		Check(queue->Signal(fence.Get(), ++fenceValue), "signal");
		HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
		Check(fence->SetEventOnCompletion(fenceValue, event), "event");
		if (WaitForSingleObject(event, 45000) != WAIT_OBJECT_0) {
			std::fputs("GPU work did not finish within 45 s\n", stderr);
			std::fflush(stderr);
			std::_Exit(2);
		}
		CloseHandle(event);
		Check(device->GetDeviceRemovedReason(), "device removed");
	}

private:
	D3D12_CPU_DESCRIPTOR_HANDLE Handle(uint32_t index) const {
		D3D12_CPU_DESCRIPTOR_HANDLE handle = heap->GetCPUDescriptorHandleForHeapStart();
		handle.ptr += size_t{ index } * device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
		return handle;
	}

	// The page table, zeroed by its creation.
	void Texture() {
		D3D12_HEAP_PROPERTIES properties{};
		properties.Type = D3D12_HEAP_TYPE_DEFAULT;
		D3D12_RESOURCE_DESC desc{};
		desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
		desc.Width = kPages;
		desc.Height = kPages;
		desc.DepthOrArraySize = 1;
		desc.MipLevels = 1;
		desc.Format = DXGI_FORMAT_R32_UINT;
		desc.SampleDesc.Count = 1;
		desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
		Check(device->CreateCommittedResource(&properties, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, nullptr,
				  IID_PPV_ARGS(&buffers[PageTable])), "page table");
		D3D12_UNORDERED_ACCESS_VIEW_DESC view{};
		view.Format = desc.Format;
		view.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2DARRAY;
		view.Texture2DArray.ArraySize = 1;
		device->CreateUnorderedAccessView(buffers[PageTable].Get(), nullptr, &view, Handle(PageTable));
	}

	// A zeroed buffer the CPU and the GPU both write.
	void Structured(Slot slot, uint32_t count, uint32_t stride) {
		D3D12_HEAP_PROPERTIES properties{};
		properties.Type = D3D12_HEAP_TYPE_CUSTOM;
		properties.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_WRITE_BACK;
		properties.MemoryPoolPreference = D3D12_MEMORY_POOL_L0;
		D3D12_RESOURCE_DESC desc{};
		desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
		desc.Width = uint64_t{ count } * stride;
		desc.Height = 1;
		desc.DepthOrArraySize = 1;
		desc.MipLevels = 1;
		desc.SampleDesc.Count = 1;
		desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
		desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
		Check(device->CreateCommittedResource(&properties, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&buffers[slot])),
			"shared buffer");
		void* mapped = nullptr;
		Check(buffers[slot]->Map(0, nullptr, &mapped), "map shared buffer");
		std::memset(mapped, 0, static_cast<size_t>(desc.Width));
		memory[slot] = static_cast<uint8_t*>(mapped);
		D3D12_UNORDERED_ACCESS_VIEW_DESC view{};
		view.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
		view.Buffer.NumElements = count;
		view.Buffer.StructureByteStride = stride;
		device->CreateUnorderedAccessView(buffers[slot].Get(), nullptr, &view, Handle(slot));
	}

	ID3D12Device* device = nullptr;
	ComPtr<ID3D12RootSignature> root;
	ComPtr<ID3D12DescriptorHeap> heap;
	ComPtr<ID3D12PipelineState> pipeline;
	ComPtr<ID3D12Fence> fence;
	uint64_t fenceValue = 0;
	std::array<ComPtr<ID3D12Resource>, SlotCount> buffers;
	std::array<uint8_t*, SlotCount> memory{};
};

uint32_t Demand(uint32_t local, uint32_t sun, float bias) {
	return local + static_cast<uint32_t>(std::ceil(static_cast<float>(sun) * std::exp2(-2.0f * bias)));
}

// What the frame leaves in the statistics: the pool holds what fits, and the rest stays requested. `local` of the pages are the
// local faces' and `coarsest` the sun's coarsest clip's.
void WriteDemand(org::vsm::VsmStats& stats, uint32_t demand, uint32_t local, uint32_t coarsest) {
	const uint32_t resident = std::min(demand, kPool);
	stats.allocationRequestCount = demand - resident;
	stats.freePhysicalPageCount = kPool - resident;
	stats.reusablePhysicalPageCount = 0;
	stats.localPageCount = local;
	stats.coarsestClipPageCount = coarsest;
}

// The sun's bias after 64 frames of the same scene. `coarsest` pages are the sun's in its coarsest clip, which no bias reduces.
float Settle(SetupKernel& kernel, uint32_t local, uint32_t sun, uint32_t coarsest = 0) {
	kernel.PageStats() = org::vsm::VsmStats{};
	for (uint32_t frame = 0; frame < 64; ++frame) {
		WriteDemand(kernel.PageStats(), Demand(local + coarsest, sun, kernel.PageStats().smoothedPressureLodBias), local, coarsest);
		kernel.Run();
	}
	return kernel.PageStats().smoothedPressureLodBias;
}

int Run() {
	SetupKernel kernel;
	const float sunOnly = Settle(kernel, 0, 8000);
	if (!(sunOnly > 0.0f && sunOnly <= 4.0f) || Demand(0, 8000, sunOnly) > kPool) {
		std::printf("CONTROL broken: 8000 pages of the sun alone gave bias %.2f, %u pages for a pool of %u\n", sunOnly, Demand(0, 8000, sunOnly), kPool);
		return 2;
	}
	std::printf("CONTROL ok: 8000 pages of the sun alone fit at bias %.2f\n", sunOnly);
	const float withLocal = Settle(kernel, 5000, 1500);
	if (!(withLocal <= 4.0f)) {
		std::printf("BUG automatic bias: expected at most 4 with 5000 pages of local lights and 1500 of the sun, got %.2f (the sun is left %u pages)\n",
			withLocal, Demand(0, 1500, withLocal));
		return 1;
	}
	const float atCoarsest = Settle(kernel, 0, 1500, 5000);
	if (!(atCoarsest <= 4.0f)) {
		std::printf("BUG automatic bias: expected at most 4 with 5000 pages in the sun's coarsest clip and 1500 in finer ones, got %.2f\n", atCoarsest);
		return 1;
	}
	std::printf("PASS automatic bias: %.2f with local lights, %.2f at the coarsest clip\n", withLocal, atCoarsest);
	return 0;
}

} // namespace

int main() {
	int result = 2;
	try {
		result = Run();
	} catch (const std::exception& e) {
		std::printf("setup threw: %s\n", e.what());
	}
	std::fflush(stdout);
	return result;
}
