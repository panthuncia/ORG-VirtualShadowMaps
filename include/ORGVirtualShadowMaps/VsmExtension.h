#pragma once

#include <ORGVirtualShadowMaps/VsmServices.h>
#include <array>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <ORGVirtualShadowMaps/VsmWriter.h>

#include <ORGVirtualShadowMaps/VsmBuildOptions.h>
#include <ORGVirtualShadowMaps/VsmSettingNames.h>

#include "Interfaces/IResourceProvider.h"
#include "Render/RenderGraph/RenderGraphExtension.h"

namespace org { class Buffer; }
namespace org { class PixelBuffer; }

// The directional virtual shadow map's resources for one frame build: the page table and physical atlases, page management's
// working buffers, and what receivers read. The VSM extension runs page management over them; writers draw into them.
namespace org::vsm {

struct SetupHistory; // the page management's own

struct FrameResources {
    std::shared_ptr<org::PixelBuffer> pageTable;
    std::shared_ptr<org::PixelBuffer> physicalPages;       // the dynamic layer
    std::shared_ptr<org::PixelBuffer> staticPhysicalPages;
    std::shared_ptr<org::Buffer> pageMetadata;
    std::vector<std::shared_ptr<org::Buffer>> upgradeUploadBuffers;
    // Fallback candidates writers append (pages drawn without their final geometry), and their expansion into page lists.
    std::shared_ptr<org::Buffer> predictiveCandidates;
    std::shared_ptr<org::Buffer> predictiveCandidateCount;
    std::shared_ptr<org::Buffer> predictiveRawPages;
    std::shared_ptr<org::Buffer> predictiveRawPageCount;
    std::shared_ptr<org::Buffer> predictedScratchBitset;
    std::shared_ptr<org::Buffer> predictedPages;
    std::shared_ptr<org::Buffer> predictedPageCount;
    std::shared_ptr<org::Buffer> allocationRequests;
    std::shared_ptr<org::Buffer> allocationCount;
    std::shared_ptr<org::Buffer> allocationIndirectArgs;
    std::shared_ptr<org::Buffer> markTileWork;
    std::shared_ptr<org::Buffer> markTileCount;
    std::shared_ptr<org::Buffer> markTileIndirectArgs;
    std::shared_ptr<org::Buffer> markedBlocksMask;
    std::shared_ptr<org::Buffer> markedBlocksList;
    std::shared_ptr<org::Buffer> markedBlocksCount;
    std::shared_ptr<org::Buffer> receiverSubpageMask; // null unless a receiver subpage mode is set
    // The mode receiverSubpageMask was made for (its stride). Its readers use this, not the live setting: a change to the
    // setting rebuilds the graph, which makes a new mask.
    uint32_t receiverSubpageMode = VsmReceiverSubpageModeOff;
    std::shared_ptr<org::Buffer> activeBlockMetadata;
    std::shared_ptr<org::Buffer> dynamicActiveBlockMetadata;
    std::shared_ptr<org::Buffer> freePhysicalPages;
    std::shared_ptr<org::Buffer> reusablePhysicalPages;
    std::shared_ptr<org::Buffer> pageListHeader;
    std::shared_ptr<org::Buffer> dirtyPageFlags;
    std::shared_ptr<org::PixelBuffer> dirtyPageHierarchy;
    std::shared_ptr<org::Buffer> clipmapInfo;
    std::shared_ptr<org::Buffer> frame; // org::vsm::res::Frame (VsmFrameInfo)
    std::shared_ptr<org::Buffer> sliceCameras;
    std::shared_ptr<org::Buffer> viewSlices;
    std::shared_ptr<org::Buffer> stats;
    std::shared_ptr<org::Buffer> receiverRequests; // org::vsm::res::ReceiverRequests
    // org::vsm::res::ReceiverHistory, the atlas's (DirectionalAtlas::receiverHistory): null without receiver telemetry.
    std::shared_ptr<org::Resource> receiverHistory;
    // Nonzero when a writer could not draw everything this frame (a dropped record or an overflowed queue): then pages that
    // received no depth are not known to be empty, and stay dirty. Cleared at setup; writers set it.
    std::shared_ptr<org::Buffer> writersIncomplete;

    // The sizes, from the build's settings.
    uint32_t backingResolution = 0u;
    uint32_t maxPhysicalPageCount = 0u;

    // What the setup remembers of the pages (DirectionalAtlas::setupHistory), or this graph's own without a matching atlas.
    std::shared_ptr<SetupHistory> setupHistory;
};

// One frame build's virtual shadow map: its resources and its writers, shared by the VSM extension and the CLod shadow
// variant. Whichever is made first makes the resources.
class Build {
public:
    explicit Build(org::vsm::BuildOptions options);

    const org::vsm::BuildOptions& Options() const noexcept { return m_options; }
    // The services of the options' host, looked up once.
    const org::vsm::Services& HostServices() const noexcept { return m_services; }
    // The VSM's state: the options' or the build's own.
    const std::shared_ptr<org::vsm::State>& SharedState() const noexcept { return m_state; }
    // Made on the first call, from the build's settings and the host's persistent atlas.
    const FrameResources& Resources();

    // The passes the VSM's anchors stand for.
    static org::vsm::Anchors Anchors();
    // The writer contract's view of the resources, for the writers' passes.
    org::vsm::WriterContext MakeWriterContext();

private:
    void MakeResources();

    org::vsm::BuildOptions m_options;
    org::vsm::Services m_services;
    std::shared_ptr<org::vsm::State> m_state;
    std::once_flag m_resourcesMade;
    FrameResources m_resources;
};

// The virtual shadow map's page management as its own extension ("VirtualShadows", in the visibility epoch): setup,
// invalidation, marking, allocation, admission, clearing and active blocks before the writers draw; the writers' preparation
// and raster passes, in registration order (CLod's culling and raster first); fallback pages, dirty bits and composition
// after. It provides the resources receivers read. Page upgrades come from org::vsm::BuildOptions::upgrades.
class Extension final : public org::IRenderGraphExtension, public org::IResourceProvider {
public:
    explicit Extension(std::shared_ptr<Build> build);
    ~Extension() override;

    // The VSM's own (org::vsm::Manifest): the host views it imports and its anchors.
    const org::ModuleManifest* GetManifest() const override;
    void PrepareForBuild(org::RenderGraph& rg) override;
    void GatherStructuralPasses(org::RenderGraph& rg, std::vector<org::ExternalPassDesc>& outPasses) override;
    std::shared_ptr<org::Resource> ProvideResource(org::ResourceIdentifier const& key) override;
    std::vector<org::ResourceIdentifier> GetSupportedKeys() override;

private:
    // Setup through the dirty hierarchy, with the writers' preparation passes after the wrapped pages are freed.
    void AppendPrelude(std::vector<org::ExternalPassDesc>& outPasses);
    // The writers' raster passes, from the rasterBegin anchor; returns the last, or the anchor when no writer drew.
    std::string AppendWriterRasterPasses(std::vector<org::ExternalPassDesc>& outPasses);
    void AppendTail(std::vector<org::ExternalPassDesc>& outPasses, const std::string& afterPassName);

    std::shared_ptr<Build> m_build;
};

} // namespace org::vsm
