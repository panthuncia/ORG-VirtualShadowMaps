#include "ORGVirtualShadowMaps/VsmAtlas.h"

#include <algorithm>
#include <string>

#include <spdlog/spdlog.h>

#include "Render/MemoryIntrospectionAPI.h"
#include "Render/Runtime/OpenRenderGraphSettings.h"
#include "Resources/Buffers/Buffer.h"
#include "Resources/PixelBuffer.h"

#include "ORGVirtualShadowMaps/VsmLayout.h"
#include "ORGVirtualShadowMaps/VsmServices.h"
#include "PageManagement/VirtualShadowMapSetupHistory.h"

namespace org::vsm {

namespace {

constexpr const char* kUsageHint = "Cluster LOD virtual shadow maps";

std::string ResourceName(std::string_view suffix)
{
    return "VSM " + std::string(suffix);
}

// A structured buffer that is never aliased: receivers in other graphs read what the VSM wrote.
std::shared_ptr<org::Buffer> MakePersistentBuffer(uint32_t elements, uint32_t stride, std::string_view name)
{
    auto buffer = MakeStructuredBuffer(elements, stride, true, false, false, false);
    buffer->SetName(ResourceName(name));
    org::memory::SetResourceUsageHint(*buffer, kUsageHint);
    return buffer;
}

} // namespace

std::shared_ptr<org::Buffer> MakeFrameBuffer()
{
    constexpr uint32_t size = (sizeof(VsmFrameInfo) + 255u) & ~255u;
    auto buffer = org::Buffer::CreateShared(rhi::ContentLifetime::Persistent, rhi::HeapType::DeviceLocal, size, false);
    buffer->SetName(ResourceName("Frame"));
    org::BufferBase::DescriptorRequirements views{};
    views.createCBV = true;
    views.cbvDesc = { .byteOffset = 0, .byteSize = size };
    buffer->SetDescriptorRequirements(views);
    buffer->RefreshDescriptorContents();
    org::memory::SetResourceUsageHint(*buffer, kUsageHint);
    return buffer;
}

std::shared_ptr<org::Buffer> MakeStructuredBuffer(uint32_t elements, uint32_t stride, bool unorderedAccess,
    bool unorderedAccessCounter, bool nonShaderVisibleUnorderedAccess, bool allowAlias)
{
    // One the graph may alias is written before it is read every frame. The others carry pages, requests or counts to later frames.
    const bool aliased = allowAlias && unorderedAccess;
    auto buffer = org::Buffer::CreateUnmaterializedStructuredBuffer(
        aliased ? rhi::ContentLifetime::Transient : rhi::ContentLifetime::Persistent, elements, stride, unorderedAccess, unorderedAccessCounter, nonShaderVisibleUnorderedAccess, rhi::HeapType::DeviceLocal);
    buffer->SetAllowAlias(aliased);
    return buffer;
}

uint32_t UpgradeUploadSlotCount(const Services& services)
{
    (void)services;
    // ORG's frames in flight, which the host sets for ORG's own uploads.
    return std::min<uint32_t>((std::max)(org::runtime::GetOpenRenderGraphSettings().numFramesInFlight, 1u) + 1u, 8u);
}

void EnsureDirectionalAtlas(DirectionalAtlas& atlas, const Services& services, const AtlasReceiverOptions& receivers)
{
    const ResolutionSettings settings = ReadResolutionSettings(services);
    const uint32_t backingResolution = ConfiguredBackingResolution(settings);
    const uint32_t physicalPageCount = ConfiguredMaxPhysicalPageCapacity(settings);

    if (!atlas.pageTable) {
        auto pageTable = org::PixelBuffer::CreateSharedUnmaterialized(PageTableDescription());
        pageTable->SetName(ResourceName("Page Table"));
        org::memory::SetResourceUsageHint(*pageTable, kUsageHint);
        atlas.pageTable = std::move(pageTable);
    }
    if (!atlas.physicalPages || !atlas.staticPhysicalPages || atlas.backingResolution != backingResolution ||
        atlas.physicalPageCount != physicalPageCount) {
        if (atlas.physicalPages) {
            spdlog::info("VSM: new physical page atlas ({} -> {} backing resolution, {} -> {} pages)", atlas.backingResolution,
                backingResolution, atlas.physicalPageCount, physicalPageCount);
        }
        // New objects, never a resize: a graph still running holds the old ones until it retires.
        auto physicalPages = org::PixelBuffer::CreateSharedUnmaterialized(PhysicalPagesDescription(backingResolution, physicalPageCount));
        physicalPages->SetName(ResourceName("Physical Pages"));
        org::memory::SetResourceUsageHint(*physicalPages, kUsageHint);
        auto staticPhysicalPages = org::PixelBuffer::CreateSharedUnmaterialized(PhysicalPagesDescription(backingResolution, physicalPageCount));
        staticPhysicalPages->SetName(ResourceName("Static Physical Pages"));
        org::memory::SetResourceUsageHint(*staticPhysicalPages, kUsageHint);
        atlas.physicalPages = std::move(physicalPages);
        atlas.staticPhysicalPages = std::move(staticPhysicalPages);
        atlas.setupHistory = MakeSetupHistory();
        // The physical page info describes the physical pages: made again with them.
        atlas.pageMetadata = MakePersistentBuffer(physicalPageCount, sizeof(VsmPhysicalPageInfo), "Physical Page Info Buffer");
        atlas.backingResolution = backingResolution;
        atlas.physicalPageCount = physicalPageCount;
        ++atlas.generation;
    }
    // What receivers in other epochs' graphs read: the same objects in every graph, so a graph built without the writers' epoch
    // binds what the running one writes. Fixed sizes, made once.
    const auto makeBuffer = [&](std::shared_ptr<org::Resource>& slot, uint32_t elements, uint32_t stride, const char* name) {
        if (!slot) slot = MakePersistentBuffer(elements, stride, name);
    };
    // One row per slice.
    makeBuffer(atlas.clipmapInfo, VsmMaxSliceCount, sizeof(VsmClipmapInfo), "Clipmap Info Buffer");
    if (!atlas.frame) atlas.frame = MakeFrameBuffer();
    // One per slice; both slices of a local face hold that face's camera.
    makeBuffer(atlas.shadowCameras, VsmMaxSliceCount, sizeof(VsmSliceCamera),
        "Slice Camera Buffer");
    makeBuffer(atlas.stats, 1, sizeof(VsmStats), "Stats Buffer");
    makeBuffer(atlas.receiverRequests, VsmReceiverRequestWordCount, sizeof(uint32_t), "Receiver Requests Buffer");
    const uint32_t slotCount = UpgradeUploadSlotCount(services);
    if (atlas.upgradeUploadSlots.size() != slotCount) {
        atlas.upgradeUploadSlots.clear();
        for (uint32_t slotIndex = 0u; slotIndex < slotCount; ++slotIndex) {
            auto buffer = org::Buffer::CreateUnmaterializedStructuredBuffer(
                rhi::ContentLifetime::Transient,
                VsmMaxInvalidationInputs,
                sizeof(VsmUpgradeInvalidationInput),
                false,
                false,
                false,
                rhi::HeapType::Upload);
            buffer->SetName(ResourceName("Upgrade Upload Slot " + std::to_string(slotIndex)));
            org::memory::SetResourceUsageHint(*buffer, kUsageHint);
            atlas.upgradeUploadSlots.push_back(std::move(buffer));
        }
    }
    if (receivers.telemetry && receivers.renderWidth != 0u && receivers.renderHeight != 0u) {
        if (!atlas.receiverHistory || atlas.receiverHistoryWidth != receivers.renderWidth ||
            atlas.receiverHistoryHeight != receivers.renderHeight) {
            // New objects, never a resize, as for the physical pages.
            auto history = org::PixelBuffer::CreateSharedUnmaterialized(ReceiverHistoryDescription(receivers.renderWidth, receivers.renderHeight));
            history->SetName(ResourceName("Receiver History"));
            org::memory::SetResourceUsageHint(*history, kUsageHint);
            atlas.receiverHistory = std::move(history);
            atlas.receiverHistoryWidth = receivers.renderWidth;
            atlas.receiverHistoryHeight = receivers.renderHeight;
        }
    } else {
        atlas.receiverHistory.reset();
        atlas.receiverHistoryWidth = atlas.receiverHistoryHeight = 0u;
    }
}

org::TextureDescription ReceiverHistoryDescription(uint32_t width, uint32_t height)
{
    org::TextureDescription desc;
    desc.contentLifetime = rhi::ContentLifetime::History; // one slice a frame: the other holds the last frame
    desc.channels = 4;
    desc.format = rhi::Format::R32G32B32A32_UInt;
    desc.hasSRV = false;
    desc.hasUAV = true;
    desc.isArray = true;
    desc.arraySize = 2;
    desc.imageDimensions.emplace_back(width, height, 0, 0);
    return desc;
}

org::TextureDescription PageTableDescription()
{
    org::TextureDescription desc;
    desc.contentLifetime = rhi::ContentLifetime::Persistent; // cached pages
    org::ImageDimensions dims;
    dims.width = VsmMaxPageTableResolution;
    dims.height = VsmMaxPageTableResolution;
    dims.rowPitch = static_cast<uint64_t>(dims.width) * sizeof(uint32_t);
    dims.slicePitch = dims.rowPitch * static_cast<uint64_t>(dims.height);
    desc.imageDimensions.push_back(dims);
    desc.channels = 1;
    desc.format = rhi::Format::R32_UInt;
    desc.hasSRV = true;
    desc.srvFormat = rhi::Format::R32_UInt;
    desc.hasUAV = true;
    desc.uavFormat = rhi::Format::R32_UInt;
    desc.isArray = true;
    desc.arraySize = VsmMaxSliceCount;
    return desc;
}

org::TextureDescription PhysicalPagesDescription(uint32_t backingResolution, uint32_t maxPhysicalPages)
{
    org::TextureDescription desc;
    desc.contentLifetime = rhi::ContentLifetime::Persistent; // cached pages
    org::ImageDimensions dims;
    const uint32_t sanitizedBackingResolution = VsmSanitizeBackingResolution(backingResolution);
    const uint32_t atlasPagesWide = (std::max)(
        1u,
        VsmPhysicalAtlasPagesWideFromPhysicalPageCount(maxPhysicalPages, sanitizedBackingResolution));
    const uint32_t atlasPagesHigh = (std::max)(
        1u,
        VsmPhysicalAtlasPagesHighFromPhysicalPageCount(maxPhysicalPages, sanitizedBackingResolution));
    dims.width = atlasPagesWide * VsmPhysicalPageSize;
    dims.height = atlasPagesHigh * VsmPhysicalPageSize;
    dims.rowPitch = static_cast<uint64_t>(dims.width) * sizeof(uint32_t);
    dims.slicePitch = dims.rowPitch * static_cast<uint64_t>(dims.height);
    desc.imageDimensions.push_back(dims);
    desc.channels = 1;
    desc.format = rhi::Format::R32_UInt;
    desc.hasSRV = true;
    desc.srvFormat = rhi::Format::R32_UInt;
    desc.hasUAV = true;
    desc.uavFormat = rhi::Format::R32_UInt;
    return desc;
}

org::TextureDescription DirtyHierarchyDescription()
{
    org::TextureDescription desc;
    desc.contentLifetime = rhi::ContentLifetime::Transient; // built from the dirty page flags every frame
    org::ImageDimensions dims;
    dims.width = VsmMaxPageTableResolution;
    dims.height = VsmMaxPageTableResolution;
    dims.rowPitch = static_cast<uint64_t>(dims.width) * sizeof(uint32_t);
    dims.slicePitch = dims.rowPitch * static_cast<uint64_t>(dims.height);
    desc.imageDimensions.push_back(dims);
    desc.channels = 1;
    desc.format = rhi::Format::R32_UInt;
    desc.hasSRV = true;
    desc.srvFormat = rhi::Format::R32_UInt;
    desc.hasUAV = true;
    desc.uavFormat = rhi::Format::R32_UInt;
    desc.isArray = true;
    desc.arraySize = VsmMaxSliceCount;
    desc.generateMipMaps = true;
    return desc;
}

} // namespace org::vsm
