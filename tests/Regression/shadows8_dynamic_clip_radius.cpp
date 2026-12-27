// Review round 8, finding shadows-2: the number of sun clips that take animated (skinned, wind) casters is found from the clips' half
// extents, but receivers leave a clip well before its edge: at 126/128 of the half extent over 2^bias. Between that distance and the
// requested radius receivers read a static clip, where the casters stand in their bind pose.
//
// The setup pass (VirtualShadowMapSetupPass) runs its real Update over one directional light of 22 clips, sized as
// setupDirectionalClipmaps does for a scene extent of 237000 units, with the harness of tests/Regression/vsm_setup_cpu.cpp: a WARP device
// for the descriptor slots, nothing submitted. The clip a receiver reads is VsmSelectClipmapIndex (shaders/vsmClipmap.hlsli) in C++.
// Expected value: Frame::deformationShadowRadius (VsmFrame.h) is "the world-space distance from the camera within which deformed casters
// animate in shadows", so the clip read just within that distance must be one of the dynamic ones.
// Controls: a radius of 0 gives no dynamic clip; with the radius, a receiver at a sixteenth of it reads a dynamic one.
// Returns 0 pass, 1 bug, 2 broken control or setup, 77 without WARP.
#include "PageManagement/VirtualShadowMapSetupPass.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <memory>
#include <span>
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

constexpr uint32_t kClips = org::vsm::VsmDefaultClipmapCount;
constexpr float kSceneExtent = 237000.0f; // a terrain of 41 by 41 cells of 4096 units
constexpr float kRadius = 10000.0f;       // proceduralWindOuterRadius's default (RendererSettings.cpp)

// The renderer scales the whole ladder by 2^bias (LightManager.cpp, setupDirectionalClipmaps).
float HalfExtent(uint32_t clip, float lodBias) {
	return kSceneExtent * std::exp2(lodBias + static_cast<float>(clip) - static_cast<float>(kClips - 1u));
}

// VsmSelectClipmapIndex of shaders/vsmClipmap.hlsli.
uint32_t ClipReadAt(float distance, float lodBias) {
	const float pages = static_cast<float>(org::vsm::VsmFixedVirtualPageCountPerAxis);
	const float base = HalfExtent(0, lodBias) * (pages - 2.0f) / pages;
	const float level = std::log2((std::max)(distance / base, 1.0f)) + lodBias;
	return static_cast<uint32_t>(std::ceil(std::clamp(level, 0.0f, static_cast<float>(kClips - 1u))));
}

std::shared_ptr<const org::vsm::Frame> MakeFrame(uint32_t frameIndex, float radius, float lodBias) {
	auto frame = std::make_shared<org::vsm::Frame>();
	frame->frameIndex = frameIndex;
	frame->renderWidth = 1920;
	frame->renderHeight = 1080;
	frame->deformationShadowRadius = radius;
	frame->directionalClipmapCount = kClips;
	org::vsm::DirectionalLight sun;
	sun.direction[2] = -1.0f;
	for (uint32_t clip = 0; clip < kClips; ++clip) {
		org::vsm::FrameView view;
		view.id = 100u + clip;
		view.cameraBufferIndex = 10u + clip;
		view.camera.view = view.camera.viewInverse = Identity();
		view.camera.jitteredProjection = view.camera.projectionInverse = Identity();
		view.camera.viewProjection = view.camera.unjitteredProjection = Identity();
		view.camera.unjitteredProjection.m[0][0] = view.camera.unjitteredProjection.m[1][1] = 1.0f / HalfExtent(clip, lodBias);
		view.camera.isOrtho = true;
		view.camera.zNear = 0.1f;
		view.camera.zFar = 10.0f * HalfExtent(clip, lodBias);
		frame->views.push_back(view);
		sun.viewIds.push_back(view.id);
	}
	auto lights = std::make_shared<org::vsm::ShadowLights>();
	lights->directional.push_back(std::move(sun));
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

	// The number of clips the pass made dynamic.
	uint32_t Run(uint32_t frameIndex, float radius, float lodBias) {
		Host host;
		host.frames.Put<org::vsm::Frame>(MakeFrame(frameIndex, radius, lodBias));
		org::UpdateExecutionContext update;
		update.hostData = &host;
		pass->Update(update);
		return state->Counters().effectiveDynamicClipmapCount.load(std::memory_order_relaxed);
	}

	std::shared_ptr<org::vsm::State> state;
	std::shared_ptr<NullUploads> uploads; // the pass holds it weakly
	std::unique_ptr<org::vsm::VirtualShadowMapSetupPass> pass;
};

int DynamicClipRadius() {
	org::vsm::Services services; // no settings service: the declared defaults
	const org::vsm::VsmResolutionConfig config = org::vsm::ReadResolutionConfig(services);
	const float bias = config.directionalLodBias;
	Setup setup(services, config.maxPhysicalPages);
	const uint32_t none = setup.Run(1, 0.0f, bias);
	const uint32_t dynamicClips = setup.Run(2, kRadius, bias);
	const uint32_t nearClip = ClipReadAt(kRadius / 16.0f, bias);
	if (none != 0u || dynamicClips == 0u || nearClip >= dynamicClips) {
		std::printf("CONTROL failed: %u dynamic clips without a radius (expected 0), %u with it, clip %u read at a sixteenth of it\n", none,
			dynamicClips, nearClip);
		return 2;
	}
	std::printf("CONTROL ok: %u dynamic clips, a receiver at %g units reads clip %u\n", dynamicClips, kRadius / 16.0f, nearClip);
	const uint32_t farClip = ClipReadAt(0.99f * kRadius, bias);
	if (farClip >= dynamicClips) {
		std::printf("BUG shadows-2: expected the clip read %g units from the camera (%u) to be dynamic for a radius of %g, got dynamic clips 0 to %u\n",
			0.99f * kRadius, farClip, kRadius, dynamicClips - 1u);
		return 1;
	}
	std::puts("PASS shadows-2");
	return 0;
}

} // namespace

int main() {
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
		return DynamicClipRadius();
	} catch (const std::exception& e) {
		std::fprintf(stderr, "setup failed: %s\n", e.what());
	}
	return 2;
}
