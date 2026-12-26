// Review 2026-12-26, area vsm: the setup pass (VirtualShadowMapSetupPass) without a device. The pass runs its real Update and
// Prepare over unmaterialized resources and an upload service that drops everything; what is checked is the dispatch it
// prepares.
//   F2  released-faces       a face's slices must still be visited in the frame after the face is released
//   F3  page-count-setting   the prepared page count must not exceed what the pass's own buffers were made for
// Returns 0 pass, 1 bug, 2 broken control or setup.
#include "PageManagement/VirtualShadowMapSetupPass.h"

#include <cstdint>
#include <cstdio>
#include <exception>
#include <memory>
#include <span>
#include <string>
#include <typeindex>
#include <utility>
#include <vector>

#include <directx/d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <rhi_interop_dx12.h>
#include <OpenRenderGraph/Runtime.h>
#include <ORGModuleServices/Async/SchedulerTaskService.h>
#include <ORGModuleServices/Async/TbbScheduler.h>
#include <ORGModuleServices/Modules/DefaultModuleHost.h>
#include <ORGModuleServices/Modules/HostFrame.h>
#include <ORGVirtualShadowMaps/RootConstants/vsmSetupRootConstants.h>
#include <ORGVirtualShadowMaps/VsmAtlas.h>
#include <ORGVirtualShadowMaps/VsmFrame.h>
#include <ORGVirtualShadowMaps/VsmLayout.h>
#include <ORGVirtualShadowMaps/VsmSettingNames.h>
#include <ORGVirtualShadowMaps/VsmSettings.h>

#include "Render/PassExecutionContext.h"
#include "Render/PreparedPass.h"
#include "Render/Runtime/IUploadService.h"
#include "Resources/Buffers/Buffer.h"
#include "Resources/PixelBuffer.h"

namespace {

// As NullUploads in BasicRenderer/tests/ModulePublicationTests.cpp.
class NullUploads final : public org::runtime::IUploadService {
public:
	void PostTextureSubresources(org::runtime::UploadTarget, rhi::Format, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t,
		std::shared_ptr<const std::vector<rhi::helpers::SubresourceData>>, std::shared_ptr<const void>, const char*, int) override {}
	void Initialize() override {}
	void SetUploadResolveContext(org::runtime::UploadResolveContext) override {}
	std::shared_ptr<org::RenderPass> GetUploadPass() const override { return nullptr; }
	void UploadData(const void*, size_t, org::runtime::UploadTarget, size_t, const char*, int) override {}
	void UploadTextureSubresources(org::runtime::UploadTarget, rhi::Format, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t,
		const rhi::helpers::SubresourceData*, uint32_t, const char*, int) override {}
	void QueueResourceCopy(const std::shared_ptr<org::Resource>&, const std::shared_ptr<org::Resource>&, size_t) override {}
	void ProcessDeferredReleases(uint32_t) override {}
	std::shared_ptr<org::TrackedUploadTicket> QueueTrackedStreamingUploadSegments(std::span<const org::StreamingUploadSegment>, size_t,
		org::WorkerOwnedDestination, size_t) override { return nullptr; }
	void Cleanup() override {}
};

struct Host final : org::IHostExecutionData {
	org::modules::HostFrames frames;
	const void* TryGet(std::type_index type) const noexcept override { return frames.TryGet(type); }
};

org::modules::scene::Float4x4 Identity() {
	org::modules::scene::Float4x4 matrix{};
	for (int i = 0; i < 4; ++i) matrix.m[i][i] = 1.0f;
	return matrix;
}

// One frame with one point light holding `faces` faces (none without), its views' cameras all alike.
std::shared_ptr<const org::vsm::Frame> MakeFrame(uint32_t frameIndex, uint32_t faces) {
	auto frame = std::make_shared<org::vsm::Frame>();
	frame->frameIndex = frameIndex;
	frame->renderWidth = 1920;
	frame->renderHeight = 1080;
	auto lights = std::make_shared<org::vsm::ShadowLights>();
	if (faces != 0u) {
		org::vsm::LocalLight light;
		light.lightIndex = 3;
		light.firstFace = 0;
		for (uint32_t face = 0; face < faces; ++face) {
			org::vsm::FrameView view;
			view.id = 100u + face;
			view.cameraBufferIndex = 10u + face;
			view.camera.view = view.camera.viewInverse = Identity();
			view.camera.jitteredProjection = view.camera.projectionInverse = Identity();
			view.camera.viewProjection = view.camera.unjitteredProjection = Identity();
			view.camera.zNear = 0.1f;
			view.camera.zFar = 10.0f;
			frame->views.push_back(view);
			light.viewIds.push_back(view.id);
		}
		lights->local.push_back(std::move(light));
	}
	frame->lights = std::move(lights);
	return frame;
}

// The setup pass over resources made for `physicalPages` pages, as the VSM's build and EnsureDirectionalAtlas size them.
struct Setup {
	Setup(const org::vsm::Services& services, uint32_t physicalPages)
		: state(std::make_shared<org::vsm::State>()), uploads(std::make_shared<NullUploads>()) {
		const auto buffer = [](uint32_t elements, uint32_t stride) {
			return org::Buffer::CreateUnmaterializedStructuredBuffer(rhi::ContentLifetime::Persistent, elements, stride, true);
		};
		const auto physical = [&] {
			return org::PixelBuffer::CreateSharedUnmaterialized(
				org::vsm::PhysicalPagesDescription(org::vsm::VsmDefaultBackingResolution, physicalPages));
		};
		pass = std::make_unique<org::vsm::VirtualShadowMapSetupPass>(services, state,
			org::PixelBuffer::CreateSharedUnmaterialized(org::vsm::PageTableDescription()),
			buffer(physicalPages, sizeof(org::vsm::VsmPhysicalPageInfo)),
			buffer(1, 4), buffer((physicalPages + 31u) / 32u, 4),
			buffer(org::vsm::VsmMaxSliceCount, sizeof(org::vsm::VsmClipmapInfo)),
			buffer(1, sizeof(org::vsm::VsmFrameInfo)),
			buffer(org::vsm::VsmMaxSliceCount, sizeof(org::vsm::VsmSliceCamera)),
			buffer(org::vsm::VsmMaxViewRowCount, 4),
			buffer(1, sizeof(org::vsm::VsmStats)), buffer(1, 4), buffer(1, 4),
			nullptr, org::vsm::MakeSetupHistory(), physical(), physical());
		pass->ConfigureRuntimeServices(uploads, nullptr);
	}

	org::vsm::VirtualShadowMapSetupFrame Run(uint32_t frameIndex, uint32_t faces) {
		Host host;
		host.frames.Put<org::vsm::Frame>(MakeFrame(frameIndex, faces));
		org::UpdateExecutionContext update;
		update.hostData = &host;
		pass->Update(update);
		org::FramePreparationContext preparation;
		preparation.preparationData = &host;
		return pass->Prepare(org::vsm::VirtualShadowMapSetupBindings{}, preparation);
	}

	std::shared_ptr<org::vsm::State> state;
	std::shared_ptr<NullUploads> uploads; // the pass holds it weakly
	std::unique_ptr<org::vsm::VirtualShadowMapSetupPass> pass;
};

uint32_t PreparedPageCount(const org::vsm::VirtualShadowMapSetupFrame& frame) {
	return (frame.packedConfig0 >> VSM_SETUP_PHYSICAL_PAGE_COUNT_SHIFT) & VSM_SETUP_PHYSICAL_PAGE_COUNT_MASK;
}

// Expected value: VsmSetupCSMain is the only pass that clears a page table entry's Visited bit, one Z group per slice, and
// VsmBuildPageListsCSMain neither frees nor reuses a page whose entry has it. The slices visited last frame therefore have to be
// in the next dispatch, whether or not their face still exists.
int ReleasedFaces() {
	org::vsm::Services services; // no settings service: the declared defaults
	Setup setup(services, org::vsm::ResolveResolutionConfig(org::vsm::ReadResolutionSettings(services)).maxPhysicalPages);
	constexpr uint32_t kFaces = 6;
	const uint32_t withFaces = org::vsm::VsmFirstLocalSlice + kFaces * org::vsm::VsmLocalSlicesPerFace;
	setup.Run(1, kFaces);
	const uint32_t steady = setup.Run(2, kFaces).sliceCount;
	if (steady != withFaces) {
		std::printf("CONTROL failed: %u faces dispatch %u slices, expected %u\n", kFaces, steady, withFaces);
		return 2;
	}
	std::printf("CONTROL ok: %u faces dispatch %u slices\n", kFaces, steady);
	const uint32_t released = setup.Run(3, 0).sliceCount;
	if (released < withFaces) {
		std::printf("BUG F2: expected the setup after the faces' release to cover their slices (at least %u), got %u: pages visited in "
			"slices %u to %u stay Visited and never return to the pool\n", withFaces, released, released, withFaces - 1u);
		return 1;
	}
	std::puts("PASS F2");
	return 0;
}

// Expected value: the page metadata, the dirty flags and the atlas the pass holds were made for 4096 pages, and nothing rebuilds
// the graph when the setting changes, so no pass may address more than that.
int PageCountSetting() {
	constexpr uint32_t kBuilt = 4096, kChanged = 8192;
	org::modules::DefaultSettingsService settings;
	org::vsm::Services services;
	services.settings = &settings;
	org::vsm::RegisterSettings(services);
	const auto set = [&](uint32_t pages) {
		return settings.SetSetting(org::vsm::VsmDirectionalMaxPhysicalPagesSettingName, org::modules::SettingValue{ static_cast<int64_t>(pages) });
	};
	if (!set(kBuilt)) {
		std::puts("CONTROL failed: the page count setting was refused");
		return 2;
	}
	services.pagePool = org::vsm::PagePoolSize{ org::vsm::VsmDefaultBackingResolution, kBuilt }; // as org::vsm::Build gives its passes
	Setup setup(services, kBuilt);
	setup.Run(1, 0);
	const uint32_t before = PreparedPageCount(setup.Run(2, 0));
	if (before != kBuilt) {
		std::printf("CONTROL failed: prepared for %u pages, expected %u\n", before, kBuilt);
		return 2;
	}
	std::printf("CONTROL ok: prepared for %u pages\n", before);
	if (!set(kChanged)) {
		std::puts("CONTROL failed: the changed page count was refused");
		return 2;
	}
	const uint32_t after = PreparedPageCount(setup.Run(3, 0));
	if (after > kBuilt) {
		std::printf("BUG F3: expected at most the %u pages the pass's buffers hold after the setting changed under the graph, got %u\n", kBuilt, after);
		return 1;
	}
	std::puts("PASS F3");
	return 0;
}

} // namespace

int main(int argc, char** argv) {
	try {
		// The resources reserve descriptor slots, so a runtime has to exist: on WARP, and nothing is submitted.
		Microsoft::WRL::ComPtr<IDXGIFactory6> factory;
		Microsoft::WRL::ComPtr<IDXGIAdapter> warp;
		rhi::DevicePtr device;
		rhi::DeviceCreateInfo create{};
		create.backend = rhi::Backend::D3D12;
		create.framesInFlight = 2;
		if (FAILED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory))) || FAILED(factory->EnumWarpAdapter(IID_PPV_ARGS(&warp)))) return 77;
		create.nativeAdapter = warp.Get();
		if (rhi::Failed(rhi::CreateD3D12Device(create, device)) || !device) return 77;
		org::async::TbbScheduler scheduler({ .workers = 2 });
		const auto runtime = org::Runtime::Create({ .device = device.Get(), .backend = rhi::Backend::D3D12,
			.tasks = org::async::CreateSchedulerTaskService(scheduler) });
		const std::string id = argc > 1 ? argv[1] : "";
		if (id == "F2") return ReleasedFaces();
		if (id == "F3") return PageCountSetting();
		std::fprintf(stderr, "usage: F2 | F3\n");
	} catch (const std::exception& e) {
		std::fprintf(stderr, "setup failed: %s\n", e.what());
	}
	return 2;
}
