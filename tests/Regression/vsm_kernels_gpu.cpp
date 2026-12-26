// Review 2026-12-26, area vsm: the page management's HLSL on the GPU (WARP with BR_GPU_TESTS_WARP=1), without a graph. The
// entries compile from the staged shaders through vsm_kernels_test.hlsl. Harness as in BasicRenderer/tests/RenderingModuleGpuTests.cpp;
// runs from the renderer's runtime directory. Each case is one or two dispatches of one group.
//   F4  mark-gap       one mark tile over a continuous ground plane must mark the pages of every pixel's receiver
//   F5  pool-pressure  a full pool with unserved requests is page pressure
//   F6  behind-face    a sphere behind a cube face touches none of its pages
// Returns 0 pass, 1 bug, 2 broken control or setup.
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

#include "SlabGpuHarness.h"

#include <DirectXMath.h>

#include <ORGVirtualShadowMaps/VsmLayout.h>

namespace {

using slab_gpu_test::Check;
using slab_gpu_test::ComPtr;
using namespace DirectX;

constexpr uint32_t kRootConstants = 48; // MiscUintRootConstants (orgModuleAbi.hlsli)
using Constants = std::array<uint32_t, kRootConstants>;

// Vsm::Slot in vsm_kernels_test.hlsl.
enum Slot : uint32_t { Frame, ClipmapInfo, SliceCameras, TileWork, TileCount, Mask, List, Count, Cases, Results, SlotCount };

constexpr uint32_t kCaseCount = 16; // one group of the test's entries
using Result = std::array<uint32_t, 4>;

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

		constexpr uint32_t kBlocks = org::vsm::VsmMaxBlocksPerClipmap * org::vsm::VsmMaxSliceCount;
		Constant(Frame, 768); // VsmFrameInfo, rounded up to a constant buffer view's 256 bytes
		static_assert(sizeof(org::vsm::VsmFrameInfo) <= 768);
		Structured(ClipmapInfo, org::vsm::VsmMaxSliceCount, sizeof(org::vsm::VsmClipmapInfo), false);
		Structured(SliceCameras, org::vsm::VsmMaxSliceCount, sizeof(org::vsm::VsmSliceCamera), false);
		Structured(TileWork, 1, sizeof(org::vsm::VsmMarkTileWorkItem), false);
		Structured(TileCount, 1, sizeof(uint32_t), false);
		Structured(Mask, kBlocks, sizeof(uint32_t), true);
		Structured(List, kBlocks, sizeof(uint32_t), true);
		Structured(Count, 1, sizeof(uint32_t), true);
		Structured(Cases, kCaseCount, sizeof(XMFLOAT4), false);
		Structured(Results, kCaseCount, sizeof(Result), true);
	}

	template <class T>
	T* Memory(Slot slot) const { return reinterpret_cast<T*>(memory[slot]); }

	// Compiles `entry` of vsm_kernels_test.hlsl and runs one group of it.
	void Run(const wchar_t* entry, const Constants& constants) {
		const std::vector<uint8_t> shader = slab_gpu_test::CompileComputeShader(VSM_REGRESSION_SHADER,
			std::vector<std::wstring>{ VSM_REGRESSION_STUB_DIR, GPU_TEST_INCLUDE_DIR, MODULE_ABI_INCLUDE_DIR },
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

	bool isWarp = false;

private:
	D3D12_CPU_DESCRIPTOR_HANDLE Handle(uint32_t index) const {
		D3D12_CPU_DESCRIPTOR_HANDLE handle = heap->GetCPUDescriptorHandleForHeapStart();
		handle.ptr += size_t{ index } * device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
		return handle;
	}

	// A zeroed buffer the CPU and the GPU both write (SharedBuffer in RenderingModuleGpuTests.cpp).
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

	void Constant(Slot slot, uint32_t bytes) {
		Make(slot, bytes);
		const D3D12_CONSTANT_BUFFER_VIEW_DESC view{ buffers[slot]->GetGPUVirtualAddress(), bytes };
		device->CreateConstantBufferView(&view, Handle(slot));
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

// Expected value: docs/lighting.md, "Marking": the pages the visible receivers sample are requested. The receiver looks in the
// clip it prefers and the two coarser ones, and is unshadowed when none has its page (vsmReceiver.hlsli).
int MarkGap(Gpu& gpu) {
	constexpr float kWidth = 1920.0f, kHeight = 1080.0f, kEyeHeight = 1.7f;
	constexpr uint32_t kTileX = 60, kTileY = 34, kTileSize = 16; // the first tile whole under the horizon (rows 544 to 559)
	const float tanHalfFov = std::tan(XM_PI / 6.0f);
	const XMVECTOR eye = XMVectorSet(0.0f, kEyeHeight, 0.0f, 1.0f);
	const XMMATRIX view = XMMatrixLookToRH(eye, XMVectorSet(0.0f, 0.0f, -1.0f, 0.0f), XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f));
	const XMMATRIX projection = XMMatrixPerspectiveFovRH(XM_PI / 3.0f, kWidth / kHeight, 10000.0f, 0.1f); // reversed depth, as the renderer's

	auto& frame = *gpu.Memory<org::vsm::VsmFrameInfo>(Frame);
	frame.directionalClipmapCount = org::vsm::VsmDefaultClipmapCount;
	frame.renderWidth = static_cast<uint32_t>(kWidth);
	frame.renderHeight = static_cast<uint32_t>(kHeight);
	XMStoreFloat4(&frame.primary.positionWorldSpace, eye);
	frame.primary.view = view;
	frame.primary.viewInverse = frame.primary.markDepthViewInverse = XMMatrixInverse(nullptr, view);
	frame.primary.projectionInverse = frame.primary.markDepthProjectionInverse = XMMatrixInverse(nullptr, projection);

	// The sun straight overhead: the clips setupDirectionalClipmaps makes (Utilities.cpp), clip 0 reaching 10 units.
	for (uint32_t clip = 0; clip < org::vsm::VsmDefaultClipmapCount; ++clip) {
		const float extent = 10.0f * static_cast<float>(1u << clip);
		auto& camera = gpu.Memory<org::vsm::VsmSliceCamera>(SliceCameras)[clip];
		camera.view = XMMatrixLookToRH(XMVectorSet(0.0f, kEyeHeight + 5.0f * extent, 0.0f, 1.0f), XMVectorSet(0.0f, -1.0f, 0.0f, 0.0f),
			XMVectorSet(0.0f, 0.0f, -1.0f, 0.0f));
		camera.projection = XMMatrixOrthographicOffCenterRH(-extent, extent, -extent, extent, 0.01f * extent, 10.0f * extent);
		camera.viewProjection = camera.view * camera.projection;
		camera.isOrtho = 1;
		auto& info = gpu.Memory<org::vsm::VsmClipmapInfo>(ClipmapInfo)[clip];
		info = org::vsm::VsmClipmapInfo{};
		info.texelWorldSize = 2.0f * extent / static_cast<float>(org::vsm::VsmFixedVirtualResolution);
		info.pageTableLayer = info.clipLevel = clip;
		info.flags = org::vsm::VsmClipmapValidFlag;
	}

	// The ground under each pixel row of the tile's middle column.
	std::array<float, kTileSize> depths{};
	for (uint32_t row = 0; row < kTileSize; ++row) {
		const float u = (static_cast<float>(kTileX * kTileSize) + 8.5f) / kWidth;
		const float v = (static_cast<float>(kTileY * kTileSize + row) + 0.5f) / kHeight;
		depths[row] = kEyeHeight / ((2.0f * v - 1.0f) * tanHalfFov);
		gpu.Memory<XMFLOAT4>(Cases)[row] = XMFLOAT4(u, v, depths[row], 0.0f);
	}
	auto& tile = *gpu.Memory<org::vsm::VsmMarkTileWorkItem>(TileWork);
	tile.tileCoordX = kTileX;
	tile.tileCoordY = kTileY;
	tile.minDepthBits = std::bit_cast<uint32_t>(depths.back());
	tile.maxDepthBits = std::bit_cast<uint32_t>(depths.front());
	// As VsmBuildMarkTilesCSMain fills them (VsmMarkDepthBin).
	const float octaves = std::log2(depths.front() / depths.back());
	for (const float depth : depths) {
		const float bin = std::clamp(std::log2(depth / depths.back()) / octaves, 0.0f, 1.0f) * static_cast<float>(org::vsm::VsmMarkDepthBinCount);
		tile.depthBins |= 1u << std::min(static_cast<uint32_t>(bin), org::vsm::VsmMarkDepthBinCount - 1u);
	}
	*gpu.Memory<uint32_t>(TileCount) = 1;

	// VSM/RootConstants/vsmMarkBlocksRootConstants.h, in order: no receiver mask and no local faces.
	Constants constants{};
	constants[0] = TileWork;
	constants[1] = TileCount;
	constants[2] = static_cast<uint32_t>(kWidth);
	constants[3] = static_cast<uint32_t>(kHeight);
	constants[4] = org::vsm::VsmDefaultClipmapCount;
	constants[5] = ClipmapInfo;
	constants[6] = Mask;
	constants[7] = List;
	constants[8] = Count;
	gpu.Run(L"VsmMarkBlocksCSMain", constants);
	gpu.Run(L"ReviewCheckMarksCSMain", Constants{});

	const Result* results = gpu.Memory<Result>(Results);
	const auto describe = [&](uint32_t row) {
		std::printf("  row %u, depth %.1f: clip %u, page (%u, %u), marked %u%u%u (that clip and two coarser)\n", row, depths[row], results[row][0],
			results[row][2], results[row][3], results[row][1] & 1u, (results[row][1] >> 1u) & 1u, (results[row][1] >> 2u) & 1u);
	};
	if ((results[0][1] & 1u) == 0u || (results[kTileSize - 1u][1] & 1u) == 0u) {
		std::puts("CONTROL failed: the pages of the tile's farthest and nearest pixels are not marked");
		describe(0);
		describe(kTileSize - 1u);
		return 2;
	}
	std::puts("CONTROL ok: the pages of the tile's farthest and nearest pixels are marked");
	uint32_t missing = 0;
	for (uint32_t row = 0; row < kTileSize; ++row) {
		if (results[row][1] != 0u) continue;
		++missing;
		describe(row);
	}
	if (missing != 0u) {
		std::printf("BUG F4: expected a marked page for every pixel row of the ground, got none in any clip its receiver looks in for %u of %u rows\n",
			missing, kTileSize);
		return 1;
	}
	std::puts("PASS F4");
	return 0;
}

// Expected value: as MarkGap, for a local light's face. The tile's rays cross the face where it is a unit wide, and the span of
// depths that is marked at once is a quarter of the light's range of 10, so both ends of the span lie outside the face.
int NarrowFace(Gpu& gpu) {
	constexpr float kWidth = 1920.0f, kHeight = 1080.0f;
	constexpr uint32_t kTileX = 60, kTileY = 33, kTileSize = 16;
	const XMVECTOR eye = XMVectorSet(0.4f, 0.0f, 10.0f, 1.0f);
	const XMMATRIX view = XMMatrixLookToRH(eye, XMVectorSet(0.0f, 0.0f, -1.0f, 0.0f), XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f));
	const XMMATRIX projection = XMMatrixPerspectiveFovRH(XM_PI / 3.0f, kWidth / kHeight, 10000.0f, 0.1f); // reversed depth, as the renderer's
	auto& frame = *gpu.Memory<org::vsm::VsmFrameInfo>(Frame);
	frame.directionalClipmapCount = org::vsm::VsmDefaultClipmapCount; // the sun's clips stay invalid
	frame.renderWidth = static_cast<uint32_t>(kWidth);
	frame.renderHeight = static_cast<uint32_t>(kHeight);
	XMStoreFloat4(&frame.primary.positionWorldSpace, eye);
	frame.primary.view = view;
	frame.primary.viewInverse = frame.primary.markDepthViewInverse = XMMatrixInverse(nullptr, view);
	frame.primary.projectionInverse = frame.primary.markDepthProjectionInverse = XMMatrixInverse(nullptr, projection);

	auto& camera = gpu.Memory<org::vsm::VsmSliceCamera>(SliceCameras)[org::vsm::VsmFirstLocalSlice]; // at the origin, looking along +X
	camera.view = XMMatrixLookToRH(XMVectorSet(0.0f, 0.0f, 0.0f, 1.0f), XMVectorSet(1.0f, 0.0f, 0.0f, 0.0f), XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f));
	camera.projection = XMMatrixPerspectiveFovRH(XM_PIDIV2, 1.0f, 0.05f, 10.0f);
	camera.viewProjection = camera.view * camera.projection;
	auto& info = gpu.Memory<org::vsm::VsmClipmapInfo>(ClipmapInfo)[org::vsm::VsmFirstLocalSlice];
	info = org::vsm::VsmClipmapInfo{};
	info.texelWorldSize = 2.0f / static_cast<float>(org::vsm::VsmFixedVirtualResolution);
	info.pageTableLayer = org::vsm::VsmFirstLocalSlice;
	info.flags = org::vsm::VsmClipmapValidFlag | org::vsm::VsmClipmapLocalFlag | org::vsm::VsmClipmapCubeFlag;
	info.directionalLodBias = -5.0f; // mips of many pages, so that a wrong rectangle misses some
	info.depthNear = 0.05f;
	info.depthRange = 9.95f;

	// Constants as MarkGap's, with one local face.
	Constants constants{};
	constants[0] = TileWork;
	constants[1] = TileCount;
	constants[2] = static_cast<uint32_t>(kWidth);
	constants[3] = static_cast<uint32_t>(kHeight);
	constants[4] = org::vsm::VsmDefaultClipmapCount;
	constants[5] = ClipmapInfo;
	constants[6] = Mask;
	constants[7] = List;
	constants[8] = Count;
	constants[11] = 1;
	*gpu.Memory<uint32_t>(TileCount) = 1;
	// Receivers at the tile's centre, 9.7 to 10.3 units away; the face is there from about 9.5 to 10.5. Returns how many have no page.
	const auto missingWithTile = [&](float minDepth, float maxDepth) {
		for (uint32_t i = 0; i < kCaseCount; ++i) {
			gpu.Memory<XMFLOAT4>(Cases)[i] = XMFLOAT4((static_cast<float>(kTileX) + 0.5f) * kTileSize / kWidth,
				(static_cast<float>(kTileY) + 0.5f) * kTileSize / kHeight, 9.7f + 0.6f * static_cast<float>(i) / (kCaseCount - 1u), 0.0f);
		}
		auto& tile = *gpu.Memory<org::vsm::VsmMarkTileWorkItem>(TileWork);
		tile.tileCoordX = kTileX;
		tile.tileCoordY = kTileY;
		tile.minDepthBits = std::bit_cast<uint32_t>(minDepth);
		tile.maxDepthBits = std::bit_cast<uint32_t>(maxDepth);
		tile.depthBins = 0xFFFFFFFFu;
		std::memset(gpu.Memory<uint32_t>(Mask), 0, sizeof(uint32_t) * org::vsm::VsmMaxBlocksPerClipmap * org::vsm::VsmMaxSliceCount);
		*gpu.Memory<uint32_t>(Count) = 0;
		gpu.Run(L"VsmMarkBlocksCSMain", constants);
		gpu.Run(L"ReviewCheckFaceMarksCSMain", Constants{});
		uint32_t missing = 0;
		for (uint32_t i = 0; i < kCaseCount; ++i) missing += gpu.Memory<Result>(Results)[i][0] == 0u ? 1u : 0u;
		return missing;
	};
	if (const uint32_t missing = missingWithTile(9.7f, 10.3f); missing != 0u) {
		std::printf("CONTROL failed: a tile wholly inside the face has no page for %u of %u receivers\n", missing, kCaseCount);
		return 2;
	}
	std::puts("CONTROL ok: a tile wholly inside the face has all its pages");
	if (const uint32_t missing = missingWithTile(9.0f, 11.5f); missing != 0u) {
		std::printf("BUG: a tile that crosses the face between its ends has no page for %u of %u receivers inside the face\n", missing, kCaseCount);
		return 1;
	}
	std::puts("PASS NarrowFace");
	return 0;
}

// Expected value: the automatic bias is there to bring the needed pages within the pool ("Automatic directional VSM LOD bias from
// the page budget", VsmSettings.cpp). A pool with no free or reusable page and requests left over needs more pages than it has.
int PoolPressure(Gpu& gpu) {
	auto* cases = gpu.Memory<XMFLOAT4>(Cases); // requests, free, reusable, pool size
	cases[0] = XMFLOAT4(6000.0f, 4096.0f, 0.0f, 4096.0f);
	cases[1] = XMFLOAT4(1000.0f, 4096.0f, 0.0f, 4096.0f);
	cases[2] = XMFLOAT4(1900.0f, 0.0f, 0.0f, 4096.0f);
	gpu.Run(L"ReviewPressureCSMain", Constants{});
	const Result* results = gpu.Memory<Result>(Results);
	const auto bias = [&](uint32_t i) { return std::bit_cast<float>(results[i][1]); };
	if (!(bias(0) > 0.0f) || bias(1) != 0.0f) {
		std::printf("CONTROL failed: empty pool of 4096 pages: 6000 requests bias %g (expected above 0), 1000 requests bias %g (expected 0)\n", bias(0), bias(1));
		return 2;
	}
	std::printf("CONTROL ok: empty pool of 4096 pages: 6000 requests bias %g, 1000 requests bias %g\n", bias(0), bias(1));
	if (!(bias(2) > 0.0f)) {
		std::printf("BUG F5: expected a bias above 0 for a full pool of 4096 pages with 1900 requests it cannot serve, got %g (measured load %g)\n", bias(2),
			std::bit_cast<float>(results[2][0]));
		return 1;
	}
	std::puts("PASS F5");
	return 0;
}

// Expected value: VsmProjectSphereToLocalFaceUvBounds's own comment, "false when the face cannot see it".
int BehindFace(Gpu& gpu) {
	auto& camera = gpu.Memory<org::vsm::VsmSliceCamera>(SliceCameras)[0]; // a cube face at the origin, looking along +X
	camera.view = XMMatrixLookToRH(XMVectorSet(0.0f, 0.0f, 0.0f, 1.0f), XMVectorSet(1.0f, 0.0f, 0.0f, 0.0f), XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f));
	camera.projection = XMMatrixPerspectiveFovRH(XM_PIDIV2, 1.0f, 0.05f, 50.0f);
	camera.viewProjection = camera.view * camera.projection;
	auto* spheres = gpu.Memory<XMFLOAT4>(Cases);
	spheres[0] = XMFLOAT4(5.0f, 0.0f, 0.0f, 0.5f);   // in front
	spheres[1] = XMFLOAT4(0.2f, 0.0f, 0.0f, 0.5f);   // across the near plane
	spheres[2] = XMFLOAT4(1.0f, 20.0f, 0.0f, 0.5f);  // in front of the near plane, outside the face's side
	spheres[3] = XMFLOAT4(-5.0f, 0.0f, 0.0f, 0.5f);  // wholly behind
	gpu.Run(L"ReviewFaceBoundsCSMain", Constants{});
	const Result* results = gpu.Memory<Result>(Results);
	const auto width = [&](uint32_t i) { return std::bit_cast<float>(results[i][1]); };
	if (results[0][0] != 1u || !(width(0) > 0.0f && width(0) < 0.5f) || results[1][0] != 1u || width(1) != 1.0f || results[2][0] != 0u) {
		std::printf("CONTROL failed: in front seen %u width %g, across the near plane seen %u width %g, outside the side seen %u\n", results[0][0], width(0),
			results[1][0], width(1), results[2][0]);
		return 2;
	}
	std::printf("CONTROL ok: in front covers %g of the face, across the near plane all of it, outside its side none\n", width(0));
	if (results[3][0] != 0u) {
		std::printf("BUG F6: expected a sphere wholly behind the face not to be seen, got seen, covering %g of the face\n", width(3));
		return 1;
	}
	std::puts("PASS F6");
	return 0;
}

} // namespace

int main(int argc, char** argv) {
	try {
		const std::string id = argc > 1 ? argv[1] : "";
		if (id != "F4" && id != "F5" && id != "F6" && id != "NarrowFace") {
			std::fprintf(stderr, "usage: F4 | F5 | F6 | NarrowFace\n");
			return 2;
		}
		Gpu gpu;
		std::printf("device: %s\n", gpu.isWarp ? "WARP" : "hardware");
		if (id == "F4") return MarkGap(gpu);
		if (id == "F5") return PoolPressure(gpu);
		if (id == "NarrowFace") return NarrowFace(gpu);
		return BehindFace(gpu);
	} catch (const std::exception& e) {
		std::fprintf(stderr, "setup failed: %s\n", e.what());
		return 2;
	}
}
