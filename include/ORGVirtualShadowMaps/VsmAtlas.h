#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "Resources/TextureDescription.h"

namespace org { class Buffer; class Resource; }

// The directional virtual shadow map's persistent atlas: what outlives a frame graph, so every graph binds the same objects
// and a rebuilt graph neither dematerializes them nor makes a second atlas. A host keeps one (BasicRenderer:
// ProducerPersistentState::directionalVsm) and hands it to each build (VirtualShadowMapBuildOptions::directionalVsm).
namespace org::vsm {

struct Services;
struct SetupHistory; // the page management's own

struct DirectionalAtlas {
    std::shared_ptr<org::Resource> contract;
    // What the VSM writes each frame and receivers in other epochs' graphs read (a host's deferred shading, a transparent
    // pass): the clipmap and camera tables, the page view info, the page metadata (made again with the physical pages) and
    // the statistics. Not aliased.
    std::shared_ptr<org::Resource> clipmapInfo;
    std::shared_ptr<org::Resource> frame; // org::vsm::res::Frame
    std::shared_ptr<org::Resource> shadowCameras;
    std::shared_ptr<org::Resource> pageMetadata;
    std::shared_ptr<org::Resource> stats;
    // org::vsm::res::ReceiverRequests: what this frame's transparent receivers write for the next frame's page marking. Not aliased.
    std::shared_ptr<org::Resource> receiverRequests;
    // With receiver telemetry (AtlasReceiverOptions::telemetry): org::vsm::res::ReceiverHistory, each receiver pixel's outcome at the render
    // size, two slices ping-ponged by frame. Made again (a new object) for another render size; null with the telemetry off.
    std::shared_ptr<org::Resource> receiverHistory;
    uint32_t receiverHistoryWidth = 0;
    uint32_t receiverHistoryHeight = 0;
    // The page table and the dynamic and static physical pages. Not aliased. Made again (new objects) only when the backing
    // resolution or the page count changes; the old ones go with the graphs that hold them. A new graph
    // continues what they hold (setupHistory).
    std::shared_ptr<org::Resource> pageTable;
    std::shared_ptr<org::Resource> physicalPages;
    std::shared_ptr<org::Resource> staticPhysicalPages;
    // What the setup pass remembers of the frames those pages were rendered in; made again with them.
    std::shared_ptr<SetupHistory> setupHistory;
    uint32_t backingResolution = 0;
    uint32_t physicalPageCount = 0;
    // Upload-heap slots a writer maps from its own thread for page upgrade invalidations (CLod streaming). Persistent, so the
    // slots it holds stay the same across graphs.
    std::vector<std::shared_ptr<org::Resource>> upgradeUploadSlots;
    uint64_t generation = 0;

    void InvalidateGpuState() {
        contract.reset(); clipmapInfo.reset(); frame.reset(); shadowCameras.reset();
        pageMetadata.reset(); stats.reset(); pageTable.reset(); physicalPages.reset();
        staticPhysicalPages.reset(); setupHistory.reset(); upgradeUploadSlots.clear(); receiverHistory.reset(); receiverRequests.reset();
        backingResolution = 0; physicalPageCount = 0; receiverHistoryWidth = 0; receiverHistoryHeight = 0;
        ++generation;
    }
};

// What the atlas makes for the host's receivers.
struct AtlasReceiverOptions {
    // The host's receivers record telemetry (VSM_RECEIVER_TELEMETRY, vsmReceiver.hlsli): make org::vsm::res::ReceiverHistory.
    bool telemetry = false;
    // The primary view's render size, which the history matches.
    uint32_t renderWidth = 0;
    uint32_t renderHeight = 0;
};

// Render thread, before a build that makes the VSM: the atlas for the resolution settings the host's settings service holds.
// Makes what is missing, and the physical pages and their metadata again when the backing resolution or the page count changed;
// the receiver history as receivers asks, again for another render size.
void EnsureDirectionalAtlas(DirectionalAtlas& atlas, const Services& services, const AtlasReceiverOptions& receivers = {});

// How many upgrade upload slots there are: one per frame in flight (the host's numFramesInFlight setting) plus one, at most 8.
uint32_t UpgradeUploadSlotCount(const Services& services);

// An unmaterialized device-local structured buffer for the VSM's own use. Aliasing is allowed only for a buffer with unordered
// access (allowAlias and unorderedAccess): a read-only one is filled by an upload before its first reader, which the alias
// planner cannot see.
std::shared_ptr<org::Buffer> MakeStructuredBuffer(uint32_t elements, uint32_t stride, bool unorderedAccess = true,
    bool unorderedAccessCounter = false, bool nonShaderVisibleUnorderedAccess = false, bool allowAlias = true);

// org::vsm::res::Frame: a device-local constant buffer holding one VsmFrameInfo, which the setup pass uploads each frame. Never aliased.
std::shared_ptr<org::Buffer> MakeFrameBuffer();

// The atlas textures: the page table and the dirty page hierarchy (one slice per page table slice) and the physical pages for a
// backing resolution and page count.
org::TextureDescription PageTableDescription();
org::TextureDescription PhysicalPagesDescription(uint32_t backingResolution, uint32_t maxPhysicalPages);
org::TextureDescription DirtyHierarchyDescription();
// org::vsm::res::ReceiverHistory: RGBA32_UINT, two slices, unordered access only.
org::TextureDescription ReceiverHistoryDescription(uint32_t width, uint32_t height);

} // namespace org::vsm
