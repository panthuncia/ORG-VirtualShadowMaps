// Review round 7, finding vsm-1: a moved or removed caster whose page rectangle crosses the seam of a sun clip's page table must
// invalidate that rectangle only, not every page of the rows and columns it crosses.
//
// The production entry VsmInvalidateBoundsCSMain runs on the GPU (WARP with BR_GPU_TESTS_WARP=1) from the staged shaders, through
// vsm7_invalidate_wrap_seam_test.hlsl. Harness as in ../Regression/vsm_kernels_gpu.cpp; runs from the renderer's runtime directory.
// Expected value: the sphere covers three by three logical pages (63 to 65 on each axis) of an orthographic clip whose uv is the
// sphere's own xy. Where the clip has scrolled to (pageOffset) only changes where those nine pages are stored
// (VsmWrappedPageCoords), so nine pages must go in every case, the ones at the wrapped coordinates.
// Returns 0 pass, 1 bug, 2 broken control or setup.
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "SlabGpuHarness.h"

#include <DirectXMath.h>

#include <ORGVirtualShadowMaps/VsmLayout.h>

namespace {

using slab_gpu_test::Check;
using slab_gpu_test::ComPtr;

constexpr uint32_t kRootConstants = 48; // MiscUintRootConstants (orgModuleAbi.hlsli)
using Constants = std::array<uint32_t, kRootConstants>;

// Vsm::Slot in vsm7_invalidate_wrap_seam_test.hlsl.
enum Slot : uint32_t { Frame, ClipmapInfo, SliceCameras, Bounds, DirtyFlags, Metadata, Stats, PageTable, SlotCount };

constexpr uint32_t kTable = org::vsm::VsmMaxPageTableResolution;
constexpr uint32_t kPages = kTable * kTable;

// VsmBoundsInvalidationInput in vsmPageManagement.hlsli.
struct BoundsInput {
	float centerRadius[4];
	uint32_t clipmapMask, providerLabel, mobility, pad;
};
static_assert(sizeof(BoundsInput) == 32);

class Gpu {
public:
	Gpu() {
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
		D3D12_DESCRIPTOR_HEAP_DESC heapDesc{ D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 64, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0 };
		Check(device->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(&heap)), "descriptor heap");
		Check(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)), "fence");

		static_assert(sizeof(org::vsm::VsmFrameInfo) <= 768);
		Make(Frame, 768);
		const D3D12_CONSTANT_BUFFER_VIEW_DESC view{ buffers[Frame]->GetGPUVirtualAddress(), 768 };
		device->CreateConstantBufferView(&view, Handle(Frame));
		Structured(ClipmapInfo, org::vsm::VsmMaxSliceCount, sizeof(org::vsm::VsmClipmapInfo), false);
		Structured(SliceCameras, org::vsm::VsmMaxSliceCount, sizeof(org::vsm::VsmSliceCamera), false);
		Structured(Bounds, 1, sizeof(BoundsInput), false);
		Structured(DirtyFlags, kPages, sizeof(uint32_t), true);
		Structured(Metadata, kPages, sizeof(org::vsm::VsmPhysicalPageInfo), true);
		Structured(Stats, 1, sizeof(org::vsm::VsmStats), true);

		D3D12_HEAP_PROPERTIES properties{};
		properties.Type = D3D12_HEAP_TYPE_DEFAULT;
		D3D12_RESOURCE_DESC table{};
		table.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
		table.Width = kTable;
		table.Height = kTable;
		table.DepthOrArraySize = static_cast<UINT16>(org::vsm::VsmMaxSliceCount);
		table.MipLevels = 1;
		table.Format = DXGI_FORMAT_R32_UINT;
		table.SampleDesc.Count = 1;
		table.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
		Check(device->CreateCommittedResource(&properties, D3D12_HEAP_FLAG_NONE, &table, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, nullptr,
				  IID_PPV_ARGS(&buffers[PageTable])),
			"page table");
		D3D12_UNORDERED_ACCESS_VIEW_DESC tableView{};
		tableView.Format = DXGI_FORMAT_R32_UINT;
		tableView.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2DARRAY;
		tableView.Texture2DArray.ArraySize = org::vsm::VsmMaxSliceCount;
		device->CreateUnorderedAccessView(buffers[PageTable].Get(), nullptr, &tableView, Handle(PageTable));
	}

	template <class T>
	T* Memory(Slot slot) const { return reinterpret_cast<T*>(memory[slot]); }

	// Compiles `entry` of the test's shader and dispatches it.
	void Run(const wchar_t* entry, const Constants& constants, uint32_t groupsX, uint32_t groupsY) {
		const std::vector<uint8_t> shader = slab_gpu_test::CompileComputeShader(VSM_REVIEW_SHADER,
			std::vector<std::wstring>{ VSM_REVIEW_STUB_DIR, GPU_TEST_INCLUDE_DIR, MODULE_ABI_INCLUDE_DIR },
			std::vector<std::wstring>{ std::wstring(entry) + L"=CSMain" }, nullptr, L"cs_6_6");
		D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
		desc.pRootSignature = root.Get();
		desc.CS = { shader.data(), shader.size() };
		ComPtr<ID3D12PipelineState> pipeline;
		Check(device->CreateComputePipelineState(&desc, IID_PPV_ARGS(&pipeline)), "pipeline");
		ComPtr<ID3D12CommandAllocator> allocator;
		Check(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_COMPUTE, IID_PPV_ARGS(&allocator)), "allocator");
		ComPtr<ID3D12GraphicsCommandList> list;
		Check(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_COMPUTE, allocator.Get(), pipeline.Get(), IID_PPV_ARGS(&list)), "list");
		ID3D12DescriptorHeap* heaps[] = { heap.Get() };
		list->SetDescriptorHeaps(1, heaps);
		list->SetComputeRootSignature(root.Get());
		list->SetComputeRoot32BitConstants(0, kRootConstants, constants.data(), 0);
		list->Dispatch(groupsX, groupsY, 1);
		Check(list->Close(), "close");
		ID3D12CommandQueue* const queue = slab_gpu_test::TestQueue(device);
		ID3D12CommandList* lists[] = { list.Get() };
		queue->ExecuteCommandLists(1, lists);
		Check(queue->Signal(fence.Get(), ++fenceValue), "signal");
		HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
		Check(fence->SetEventOnCompletion(fenceValue, event), "event");
		if (WaitForSingleObject(event, 25000) != WAIT_OBJECT_0) {
			std::fputs("GPU work did not finish within 25 s\n", stderr);
			std::fflush(stderr);
			std::_Exit(2);
		}
		CloseHandle(event);
		Check(device->GetDeviceRemovedReason(), "device removed");
	}

	bool isWarp = false;

private:
	D3D12_CPU_DESCRIPTOR_HANDLE Handle(uint32_t index) const {
		D3D12_CPU_DESCRIPTOR_HANDLE handle = heap->GetCPUDescriptorHandleForHeapStart();
		handle.ptr += size_t{ index } * device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
		return handle;
	}

	// A zeroed buffer the CPU and the GPU both write.
	void Make(Slot slot, size_t bytes) {
		D3D12_HEAP_PROPERTIES properties{};
		properties.Type = D3D12_HEAP_TYPE_CUSTOM;
		properties.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_WRITE_BACK;
		properties.MemoryPoolPreference = D3D12_MEMORY_POOL_L0;
		D3D12_RESOURCE_DESC desc{};
		desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
		desc.Width = bytes;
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
		std::memset(mapped, 0, bytes);
		memory[slot] = static_cast<uint8_t*>(mapped);
	}

	void Structured(Slot slot, uint32_t count, uint32_t stride, bool unorderedAccess) {
		Make(slot, size_t{ count } * stride);
		if (unorderedAccess) {
			D3D12_UNORDERED_ACCESS_VIEW_DESC view{};
			view.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
			view.Buffer.NumElements = count;
			view.Buffer.StructureByteStride = stride;
			device->CreateUnorderedAccessView(buffers[slot].Get(), nullptr, &view, Handle(slot));
			return;
		}
		D3D12_SHADER_RESOURCE_VIEW_DESC view{};
		view.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
		view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
		view.Buffer.NumElements = count;
		view.Buffer.StructureByteStride = stride;
		device->CreateShaderResourceView(buffers[slot].Get(), &view, Handle(slot));
	}

	ID3D12Device* device = nullptr;
	ComPtr<ID3D12RootSignature> root;
	ComPtr<ID3D12DescriptorHeap> heap;
	ComPtr<ID3D12Fence> fence;
	uint64_t fenceValue = 0;
	std::array<ComPtr<ID3D12Resource>, SlotCount> buffers;
	std::array<uint8_t*, SlotCount> memory{};
};

struct Freed {
	uint32_t total = 0;    // pages the invalidation freed
	uint32_t expected = 0; // of the nine under the sphere
};

// Invalidates the sphere with the clip scrolled to the given page offsets, on a table whose pages are all resident.
Freed Invalidate(Gpu& gpu, uint32_t offsetX, uint32_t offsetY) {
	constexpr float kPageNdc = 2.0f / static_cast<float>(kTable);
	auto& camera = gpu.Memory<org::vsm::VsmSliceCamera>(SliceCameras)[0];
	camera.viewProjection = DirectX::XMMatrixIdentity();
	camera.isOrtho = 1;
	auto& info = gpu.Memory<org::vsm::VsmClipmapInfo>(ClipmapInfo)[0];
	info = org::vsm::VsmClipmapInfo{};
	info.pageOffsetX = offsetX;
	info.pageOffsetY = offsetY;
	info.flags = org::vsm::VsmClipmapValidFlag;
	// The middle of page (64, 64), a page's width in radius: up to the middles of pages 63 and 65.
	*gpu.Memory<BoundsInput>(Bounds) = { { 0.5f * kPageNdc, -0.5f * kPageNdc, 0.5f, kPageNdc }, 1u, 0u, 0u, 0u };
	auto* pages = gpu.Memory<org::vsm::VsmPhysicalPageInfo>(Metadata);
	for (uint32_t page = 0; page < kPages; ++page) {
		pages[page] = org::vsm::VsmPhysicalPageInfo{};
		pages[page].meta.ownerVirtualAddress = page;
		pages[page].meta.flags = org::vsm::VsmPhysicalPageResidentFlag;
	}
	gpu.Run(L"ReviewFillPageTableCSMain", Constants{}, kTable / 8u, kTable / 8u);

	// ORGVirtualShadowMaps/RootConstants/vsmInvalidateRootConstants.h; no local faces.
	Constants constants{};
	constants[2] = ClipmapInfo;
	constants[3] = PageTable;
	constants[4] = DirtyFlags;
	constants[5] = Metadata;
	constants[6] = 1; // clips
	constants[7] = kTable;
	constants[9] = Stats;
	constants[10] = Bounds;
	constants[11] = 1; // bounds
	gpu.Run(L"VsmInvalidateBoundsCSMain", constants, 1u, 1u);

	const auto resident = [&](uint32_t page) { return (pages[page].meta.flags & org::vsm::VsmPhysicalPageResidentFlag) != 0u; };
	Freed freed;
	for (uint32_t page = 0; page < kPages; ++page) freed.total += resident(page) ? 0u : 1u;
	for (uint32_t y = 63; y <= 65; ++y) {
		for (uint32_t x = 63; x <= 65; ++x) {
			const uint32_t storedX = (x + kTable - offsetX) % kTable, storedY = (y + kTable - offsetY) % kTable; // VsmWrapPageCoord
			freed.expected += resident(storedY * kTable + storedX) ? 0u : 1u;
		}
	}
	return freed;
}

} // namespace

int main() {
	try {
		Gpu gpu;
		std::printf("device: %s\n", gpu.isWarp ? "WARP" : "hardware");
		for (const uint32_t offset : { 0u, 32u }) {
			const Freed control = Invalidate(gpu, offset, offset);
			if (control.total != 9u || control.expected != 9u) {
				std::printf("CONTROL failed: page offset %u, away from the seam: %u pages freed, %u of the 9 under the sphere\n", offset, control.total,
					control.expected);
				return 2;
			}
		}
		std::puts("CONTROL ok: away from the table's seam the sphere frees the 9 pages under it");
		bool bug = false;
		for (const auto& [x, y] : { std::array{ 64u, 0u }, std::array{ 0u, 64u }, std::array{ 64u, 64u } }) {
			const Freed freed = Invalidate(gpu, x, y);
			if (freed.total == 9u && freed.expected == 9u) continue;
			std::printf("BUG vsm-1: expected the 9 pages under the sphere freed with page offset (%u, %u), got %u pages freed, %u of those 9\n", x, y,
				freed.total, freed.expected);
			bug = true;
		}
		if (bug) return 1;
		std::puts("PASS vsm-1");
		return 0;
	} catch (const std::exception& e) {
		std::fprintf(stderr, "setup failed: %s\n", e.what());
		return 2;
	}
}
