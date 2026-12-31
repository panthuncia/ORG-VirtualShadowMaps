#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <mutex>

#include <ORGVirtualShadowMaps/VsmMath.h>

#include <ORGVirtualShadowMaps/VsmLayout.h>
#include <ORGVirtualShadowMaps/VsmLightDirection.h>

namespace org::vsm {

// What the setup pass remembers of the frames it set up: the clipmaps, light, atlas layout and local faces the page table and
// physical pages were last written for. It describes the atlas's contents, so it lives with them (DirectionalAtlas::
// setupHistory), not with a graph: a rebuilt graph binds the same atlas and continues its cache instead of rendering every
// page again. A graph that makes its own atlas (no persistent one matches its settings) has its own history.
//
// Only the setup pass of the graph that runs a frame reads and writes it (its Update, on the render thread); the mutex guards
// a host that runs two graphs' setups on one atlas. EnsureDirectionalAtlas makes a new history with new physical pages. The
// next setup also starts over when the memory behind the page table or the pages changed, and when its frame does not follow
// the last one set up: the frames between ran no page management, so casters that moved in them (reported once, to the frame's
// writers) invalidated nothing.
struct SetupHistory {
    struct LocalFace {
        bool valid = false;
        uint32_t lightIndex = 0;
        bool dynamicSkinned = false;
        bool deformationAtRest = false;
        DirectX::XMFLOAT4X4 viewProjection{};
        // Frames since the face's light last moved; UINT32_MAX for one that has not moved since it got the face.
        uint32_t framesSinceMoved = UINT32_MAX;
    };

    std::mutex mutex;
    // The backing generations (BackedResource::GetBackingGeneration) of the page table, the dynamic and static pages and the page
    // info at the last frame set up.
    std::array<uint64_t, 4> backings{};
    // The host frame index (vsm::Frame::frameIndex) of the last frame set up.
    uint32_t frameIndex = 0;
    bool clipmapInfosValid = false;
    std::array<VsmClipmapInfo, VsmMaxSupportedClipmapCount> clipmapInfos{};
    std::array<int64_t, VsmMaxSupportedClipmapCount> clipmapPageOffsetX{};
    std::array<int64_t, VsmMaxSupportedClipmapCount> clipmapPageOffsetY{};
    CachedPagesDirection cachedPagesDirection;
    DirectX::XMUINT2 renderResolution{};
    bool renderResolutionValid = false;
    uint32_t pendingRenderResolutionResetFrames = 0u;
    // The fixed atlas layout (virtual and page table resolutions, physical pages wide and high) the last frame used.
    std::array<uint32_t, 4> atlasLayout{};
    // What each local light face rendered last frame. A face whose light or camera changed has its slices invalidated.
    std::array<LocalFace, VsmMaxLocalFaceCount> localFaces{};
    // The page table slices the last frame could mark pages in (VsmActiveSliceCount): the next setup visits them all, those of
    // released faces too, or their pages would count as visited for good and never be reused.
    uint32_t sliceCount = 0u;

    // Nothing remembered: the next setup starts over.
    void Forget() {
        clipmapInfosValid = false;
        cachedPagesDirection = {};
        renderResolutionValid = false;
        pendingRenderResolutionResetFrames = 0u;
        atlasLayout = {};
        localFaces = {};
    }
};

inline std::shared_ptr<SetupHistory> MakeSetupHistory() { return std::make_shared<SetupHistory>(); }

} // namespace org::vsm
