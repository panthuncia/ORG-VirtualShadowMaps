// A transparent surface is not in the linear depth page marking reads, so its fragments leave their depths for the next frame's
// marking (vsmReceiverRequests.hlsli). Runs the receiver's write, VsmBuildMarkTilesCSMain and VsmMarkBlocksCSMain as consecutive frames,
// without a graph. Harness as in vsm_kernels_gpu.cpp; runs from the renderer's runtime directory.
//   Sky      glass in front of the sky: its page is requested in the next frame, and only then
//   Scroll   the clips scroll between the two frames: the page requested is the one the glass reads after it
//   Layers   two panes far apart in one tile: a page for each, none for the depths between
//   Stale    requests of a frame that is not the last one, or of another render size, are dropped
// Returns 0 pass, 1 bug, 2 broken control or setup.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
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

// Vsm::Slot in glass_receiver_requests_test.hlsl.
enum Slot : uint32_t { Frame, ClipmapInfo, SliceCameras, ReceiverRequests, TileWork, TileCount, Mask, List, Count, Cases, Results, Depth, SlotCount };
constexpr uint32_t kSrv = 32;

constexpr uint32_t kTiles = 4; // a side of the screen
constexpr uint32_t kScreen = kTiles * org::vsm::VsmMarkTileSize;
constexpr uint32_t kBlocks = org::vsm::VsmMaxBlocksPerClipmap * org::vsm::VsmMaxSliceCount;
constexpr uint32_t kCaseCount = 16; // one group of the test's entries
constexpr float kNear = 0.1f;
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

		Constant(Frame, 768); // VsmFrameInfo, rounded up to a constant buffer view's 256 bytes
		static_assert(sizeof(org::vsm::VsmFrameInfo) <= 768);
		Structured(ClipmapInfo, org::vsm::VsmMaxSliceCount, sizeof(org::vsm::VsmClipmapInfo));
		Structured(SliceCameras, org::vsm::VsmMaxSliceCount, sizeof(org::vsm::VsmSliceCamera));
		Structured(ReceiverRequests, org::vsm::VsmReceiverRequestWordCount, sizeof(uint32_t));
		Structured(TileWork, 2 * kTiles * kTiles, sizeof(org::vsm::VsmMarkTileWorkItem));
		Structured(TileCount, 1, sizeof(uint32_t));
		Structured(Mask, kBlocks, sizeof(uint32_t));
		Structured(List, kBlocks, sizeof(uint32_t));
		Structured(Count, 1, sizeof(uint32_t));
		Structured(Cases, kCaseCount, sizeof(XMFLOAT4));
		Structured(Results, kCaseCount, sizeof(Result));
		DepthTexture();
	}

	template <class T>
	T* Memory(Slot slot) const { return reinterpret_cast<T*>(memory[slot]); }

	// Compiles `entry` of glass_receiver_requests_test.hlsl and runs groupsX by groupsY groups of it.
	void Run(const wchar_t* entry, const Constants& constants = {}, uint32_t groupsX = 1, uint32_t groupsY = 1) {
		const std::vector<uint8_t> shader = slab_gpu_test::CompileComputeShader(VSM_GLASS_SHADER,
			std::vector<std::wstring>{ VSM_GLASS_STUB_DIR, GPU_TEST_INCLUDE_DIR, MODULE_ABI_INCLUDE_DIR },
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

	// The shaders name the clip rows and slice cameras by slot, as shader resources; the rest have their unordered access view there and
	// their shader resource view kSrv further on.
	void Structured(Slot slot, uint32_t count, uint32_t stride) {
		Make(slot, size_t{ count } * stride);
		const bool named = slot == ClipmapInfo || slot == SliceCameras;
		if (!named) {
			D3D12_UNORDERED_ACCESS_VIEW_DESC view{};
			view.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
			view.Buffer.NumElements = count;
			view.Buffer.StructureByteStride = stride;
			device->CreateUnorderedAccessView(buffers[slot].Get(), nullptr, &view, Handle(slot));
		}
		D3D12_SHADER_RESOURCE_VIEW_DESC view{};
		view.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
		view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
		view.Buffer.NumElements = count;
		view.Buffer.StructureByteStride = stride;
		device->CreateShaderResourceView(buffers[slot].Get(), &view, Handle(named ? slot : slot + kSrv));
	}

	// The linear depth: written at its slot, read at the heap index the host stub names. Simultaneous access lets it be both without
	// barriers between the submissions.
	void DepthTexture() {
		D3D12_HEAP_PROPERTIES properties{};
		properties.Type = D3D12_HEAP_TYPE_DEFAULT;
		D3D12_RESOURCE_DESC desc{};
		desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
		desc.Width = kScreen;
		desc.Height = kScreen;
		desc.DepthOrArraySize = 1;
		desc.MipLevels = 1;
		desc.Format = DXGI_FORMAT_R32_FLOAT;
		desc.SampleDesc.Count = 1;
		desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS | D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS;
		Check(device->CreateCommittedResource(&properties, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&buffers[Depth])),
			"depth texture");
		device->CreateUnorderedAccessView(buffers[Depth].Get(), nullptr, nullptr, Handle(Depth));
		device->CreateShaderResourceView(buffers[Depth].Get(), nullptr, Handle(63));
	}

	ID3D12Device* device = nullptr;
	ComPtr<ID3D12RootSignature> root;
	ComPtr<ID3D12DescriptorHeap> heap;
	ComPtr<ID3D12Fence> fence;
	uint64_t fenceValue = 0;
	std::array<ComPtr<ID3D12Resource>, SlotCount> buffers;
	std::array<uint8_t*, SlotCount> memory{};
};

// A pixel's view depth, in a camera at `eye` that looks along -Z.
struct Fragment {
	uint32_t x, y;
	float depth;
};

XMFLOAT3 WorldPosition(const Fragment& fragment, float eyeX) {
	const float tanHalfFov = std::tan(XM_PI / 6.0f);
	const float ndcX = 2.0f * (static_cast<float>(fragment.x) + 0.5f) / kScreen - 1.0f;
	const float ndcY = 1.0f - 2.0f * (static_cast<float>(fragment.y) + 0.5f) / kScreen;
	return { eyeX + ndcX * tanHalfFov * fragment.depth, 1.7f + ndcY * tanHalfFov * fragment.depth, -fragment.depth };
}

// Frame `index`: the primary camera at eyeX, the last frame's at previousEyeX, and the clips of a sun straight overhead scrolled by
// scrollPages of their pages along x.
void SetFrame(Gpu& gpu, uint32_t index, float eyeX, float previousEyeX, uint32_t scrollPages, uint32_t screen = kScreen) {
	const auto viewAt = [](float x) {
		return XMMatrixLookToRH(XMVectorSet(x, 1.7f, 0.0f, 1.0f), XMVectorSet(0.0f, 0.0f, -1.0f, 0.0f), XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f));
	};
	const XMMATRIX projection = XMMatrixPerspectiveFovRH(XM_PI / 3.0f, 1.0f, 10000.0f, kNear); // reversed depth, as the renderer's
	auto& frame = *gpu.Memory<org::vsm::VsmFrameInfo>(Frame);
	frame.frameIndex = index;
	frame.directionalClipmapCount = org::vsm::VsmDefaultClipmapCount;
	frame.renderWidth = frame.renderHeight = screen;
	frame.primaryZNear = kNear;
	XMStoreFloat4(&frame.primary.positionWorldSpace, XMVectorSet(eyeX, 1.7f, 0.0f, 1.0f));
	frame.primary.view = viewAt(eyeX);
	frame.primary.viewInverse = XMMatrixInverse(nullptr, viewAt(eyeX));
	frame.primary.markDepthViewInverse = XMMatrixInverse(nullptr, viewAt(previousEyeX));
	frame.primary.projectionInverse = frame.primary.markDepthProjectionInverse = XMMatrixInverse(nullptr, projection);

	for (uint32_t clip = 0; clip < org::vsm::VsmDefaultClipmapCount; ++clip) {
		const float extent = 10.0f * static_cast<float>(1u << clip);
		const float pageSize = 2.0f * extent / static_cast<float>(org::vsm::VsmMaxPageTableResolution);
		auto& camera = gpu.Memory<org::vsm::VsmSliceCamera>(SliceCameras)[clip];
		camera.view = XMMatrixLookToRH(XMVectorSet(static_cast<float>(scrollPages) * pageSize, 1.7f + 5.0f * extent, 0.0f, 1.0f),
			XMVectorSet(0.0f, -1.0f, 0.0f, 0.0f), XMVectorSet(0.0f, 0.0f, -1.0f, 0.0f));
		camera.projection = XMMatrixOrthographicOffCenterRH(-extent, extent, -extent, extent, 0.01f * extent, 10.0f * extent);
		camera.viewProjection = camera.view * camera.projection;
		camera.isOrtho = 1;
		auto& info = gpu.Memory<org::vsm::VsmClipmapInfo>(ClipmapInfo)[clip];
		info = org::vsm::VsmClipmapInfo{};
		info.texelWorldSize = 2.0f * extent / static_cast<float>(org::vsm::VsmFixedVirtualResolution);
		info.pageTableLayer = info.clipLevel = clip;
		info.pageOffsetX = scrollPages;
		info.unwrappedPageOffsetX = static_cast<int32_t>(scrollPages);
		info.flags = org::vsm::VsmClipmapValidFlag;
	}
}

void SetCases(Gpu& gpu, const std::vector<XMFLOAT4>& cases) {
	std::memset(gpu.Memory<XMFLOAT4>(Cases), 0, sizeof(XMFLOAT4) * kCaseCount);
	std::copy(cases.begin(), cases.end(), gpu.Memory<XMFLOAT4>(Cases));
}

// The frame's linear depth: sky, but for `opaque` when it is given, which also covers the pixels right of and below it.
void DrawDepth(Gpu& gpu, const Fragment* opaque = nullptr) {
	SetCases(gpu, { opaque ? XMFLOAT4(static_cast<float>(opaque->x), static_cast<float>(opaque->y), opaque->depth, 0.0f) : XMFLOAT4(0, 0, 0, 0) });
	gpu.Run(L"TestFillDepthCSMain", {}, kScreen / 8, kScreen / 8);
}

// The frame's transparent pass.
void ShadeGlass(Gpu& gpu, const std::vector<Fragment>& glass) {
	std::vector<XMFLOAT4> cases;
	for (const Fragment& fragment : glass)
		cases.emplace_back(static_cast<float>(fragment.x), static_cast<float>(fragment.y), fragment.depth, 0.0f);
	SetCases(gpu, cases);
	gpu.Run(L"TestShadeCSMain");
}

// The frame's page marking. Returns how many blocks of pages it marked.
uint32_t MarkPages(Gpu& gpu, uint32_t screen = kScreen) {
	*gpu.Memory<uint32_t>(TileCount) = 0;
	*gpu.Memory<uint32_t>(Count) = 0;
	std::memset(gpu.Memory<uint32_t>(Mask), 0, sizeof(uint32_t) * kBlocks);
	// VSM/RootConstants/vsmBuildMarkTilesRootConstants.h, in order.
	Constants build{};
	build[0] = TileWork;
	build[1] = TileCount;
	build[2] = build[3] = screen;
	build[4] = 2 * kTiles * kTiles;
	build[5] = ReceiverRequests;
	const uint32_t groups = (screen + org::vsm::VsmMarkTileSize - 1u) / org::vsm::VsmMarkTileSize;
	gpu.Run(L"VsmBuildMarkTilesCSMain", build, groups, groups);
	// vsmMarkBlocksRootConstants.h, in order: no receiver mask and no local faces.
	Constants mark{};
	mark[0] = TileWork + kSrv;
	mark[1] = TileCount + kSrv;
	mark[2] = mark[3] = screen;
	mark[4] = org::vsm::VsmDefaultClipmapCount;
	mark[5] = ClipmapInfo;
	mark[6] = Mask;
	mark[7] = List;
	mark[8] = Count;
	gpu.Run(L"VsmMarkBlocksCSMain", mark);
	return *gpu.Memory<uint32_t>(Count);
}

// What marking requested for a world position (TestCheckCSMain).
Result PageAt(Gpu& gpu, const XMFLOAT3& position, uint32_t scrolledPages = 0) {
	SetCases(gpu, { XMFLOAT4(position.x, position.y, position.z, static_cast<float>(scrolledPages)) });
	gpu.Run(L"TestCheckCSMain");
	return gpu.Memory<Result>(Results)[0];
}

constexpr Fragment kGlass{ 37, 41, 12.0f };

// An opaque surface at the glass's place gets its page from the linear depth, with or without requests.
bool OpaqueControl(Gpu& gpu) {
	SetFrame(gpu, 1, 0.0f, 0.0f, 0);
	DrawDepth(gpu, &kGlass);
	MarkPages(gpu);
	const Result opaque = PageAt(gpu, WorldPosition(kGlass, 0.0f));
	if (opaque[0] == 0u) {
		std::printf("CONTROL failed: the page under an opaque surface is not marked (clip %u, page x %u)\n", opaque[2], opaque[3]);
		return false;
	}
	std::puts("CONTROL ok: the page under an opaque surface is marked");
	return true;
}

int Sky(Gpu& gpu) {
	if (!OpaqueControl(gpu)) return 2;
	SetFrame(gpu, 10, 0.0f, 0.0f, 0);
	DrawDepth(gpu);
	if (const uint32_t blocks = MarkPages(gpu); blocks != 0u) {
		std::printf("CONTROL failed: a sky without glass marks %u blocks\n", blocks);
		return 2;
	}
	ShadeGlass(gpu, { kGlass });
	SetFrame(gpu, 11, 0.0f, 0.0f, 0);
	const uint32_t blocks = MarkPages(gpu);
	if (PageAt(gpu, WorldPosition(kGlass, 0.0f))[0] == 0u) {
		std::printf("BUG: the page glass reads in front of the sky is not requested in the next frame (%u blocks marked)\n", blocks);
		return 1;
	}
	// No glass was drawn in frame 11.
	SetFrame(gpu, 12, 0.0f, 0.0f, 0);
	if (const uint32_t left = MarkPages(gpu); left != 0u) {
		std::printf("BUG: the request outlives the frame after it: %u blocks marked two frames later\n", left);
		return 1;
	}
	std::puts("PASS Sky");
	return 0;
}

int Scroll(Gpu& gpu) {
	if (!OpaqueControl(gpu)) return 2;
	constexpr uint32_t kScrolled = 40;
	constexpr float kMoved = 0.5f;
	SetFrame(gpu, 10, 0.0f, 0.0f, 0);
	DrawDepth(gpu);
	ShadeGlass(gpu, { kGlass });
	SetFrame(gpu, 11, kMoved, 0.0f, kScrolled);
	MarkPages(gpu);
	const Result page = PageAt(gpu, WorldPosition(kGlass, 0.0f), kScrolled);
	if (page[0] == 0u || page[1] != 0u) {
		std::printf("BUG: after the clips scrolled by %u pages, the glass's page (clip %u, x %u) is %s, and the one with its place before is %s\n",
			kScrolled, page[2], page[3], page[0] ? "marked" : "not marked", page[1] ? "marked" : "not marked");
		return 1;
	}
	std::puts("PASS Scroll");
	return 0;
}

int Layers(Gpu& gpu) {
	if (!OpaqueControl(gpu)) return 2;
	const Fragment nearPane{ 37, 41, 5.0f }, farPane{ 38, 42, 100.0f }, between{ 37, 41, 22.0f };
	SetFrame(gpu, 10, 0.0f, 0.0f, 0);
	DrawDepth(gpu);
	ShadeGlass(gpu, { nearPane, farPane });
	SetFrame(gpu, 11, 0.0f, 0.0f, 0);
	MarkPages(gpu);
	const uint32_t nearMarked = PageAt(gpu, WorldPosition(nearPane, 0.0f))[0];
	const uint32_t farMarked = PageAt(gpu, WorldPosition(farPane, 0.0f))[0];
	const uint32_t betweenMarked = PageAt(gpu, WorldPosition(between, 0.0f))[0];
	if (nearMarked == 0u || farMarked == 0u || betweenMarked != 0u) {
		std::printf("BUG: expected pages for both panes and none between, got near %u, far %u, between %u\n", nearMarked, farMarked, betweenMarked);
		return 1;
	}
	std::puts("PASS Layers");
	return 0;
}

int Stale(Gpu& gpu) {
	if (!OpaqueControl(gpu)) return 2;
	SetFrame(gpu, 10, 0.0f, 0.0f, 0);
	DrawDepth(gpu);
	ShadeGlass(gpu, { kGlass });
	SetFrame(gpu, 13, 0.0f, 0.0f, 0); // two frames without shadow maps
	if (const uint32_t blocks = MarkPages(gpu); blocks != 0u) {
		std::printf("BUG: requests of three frames ago mark %u blocks\n", blocks);
		return 1;
	}
	// The dropped request is gone: a new one elsewhere does not bring it back.
	const Fragment other{ 5, 60, 6.0f };
	ShadeGlass(gpu, { other });
	SetFrame(gpu, 14, 0.0f, 0.0f, 0);
	MarkPages(gpu);
	const uint32_t oldMarked = PageAt(gpu, WorldPosition(kGlass, 0.0f))[0];
	const uint32_t newMarked = PageAt(gpu, WorldPosition(other, 0.0f))[0];
	if (oldMarked != 0u || newMarked == 0u) {
		std::printf("BUG: after a dropped request, its page is %s and the new request's is %s\n", oldMarked ? "marked" : "not marked",
			newMarked ? "marked" : "not marked");
		return 1;
	}
	ShadeGlass(gpu, { kGlass });
	constexpr uint32_t kSmaller = kScreen - org::vsm::VsmMarkTileSize;
	SetFrame(gpu, 15, 0.0f, 0.0f, 0, kSmaller);
	if (const uint32_t blocks = MarkPages(gpu, kSmaller); blocks != 0u) {
		std::printf("BUG: requests of another render size mark %u blocks\n", blocks);
		return 1;
	}
	std::puts("PASS Stale");
	return 0;
}

} // namespace

int main(int argc, char** argv) {
	try {
		const std::string id = argc > 1 ? argv[1] : "";
		if (id != "Sky" && id != "Scroll" && id != "Layers" && id != "Stale") {
			std::fprintf(stderr, "usage: Sky | Scroll | Layers | Stale\n");
			return 2;
		}
		Gpu gpu;
		std::printf("device: %s\n", gpu.isWarp ? "WARP" : "hardware");
		if (id == "Sky") return Sky(gpu);
		if (id == "Scroll") return Scroll(gpu);
		if (id == "Layers") return Layers(gpu);
		return Stale(gpu);
	} catch (const std::exception& e) {
		std::fprintf(stderr, "setup failed: %s\n", e.what());
		return 2;
	}
}
