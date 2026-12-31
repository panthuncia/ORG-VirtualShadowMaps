#pragma once

#include <cstdint>
#include <memory>
#include <vector>

#include <ORGModuleServices/Modules/HostFrame.h>
#include <ORGModuleServices/Modules/SceneContracts.h>

namespace org::vsm {

// One view of the host's frame, as the VSM reads it: the primary camera (whose depth marks the pages receivers need) and the
// shadow views of the lights (a directional light's clipmap levels, a local light's faces).
struct FrameView {
    uint64_t id = 0;
    uint32_t cameraBufferIndex = 0;     // the view's row in the host's camera buffer
    bool primary = false;
    org::modules::scene::Camera camera{};
    // A clipmap level's page offset this frame, from the same snapshot as its camera (a clip scrolls in whole pages).
    int64_t pageOffsetX = 0;
    int64_t pageOffsetY = 0;
};

// The shadowed lights: each names its shadow views (FrameView::id), one per clipmap level or face.
// A directional light's cameras look along the direction its shadows are rendered from, and the VSM takes it from them: when it
// changes, every cached page is rendered again. A host whose light turns slowly holds it (ORGVirtualShadowMaps/VsmLightDirection.h).
struct DirectionalLight {
    float direction[3] = {0.0f, 0.0f, 0.0f};  // the cameras' direction; informative
    std::vector<uint64_t> viewIds;
};
struct LocalLight {
    uint32_t lightIndex = 0;  // the light's row in the host's light table
    uint32_t firstFace = 0;
    std::vector<uint64_t> viewIds;
};
struct ShadowLights {
    std::vector<DirectionalLight> directional;
    std::vector<LocalLight> local;
};

// What the VSM reads of the host's frame. The host makes one per frame, when it makes the frame's host data, and carries it
// there (ORGModuleServices/Modules/HostFrame.h: its IHostExecutionData answers Get<std::shared_ptr<const org::vsm::Frame>>()).
// The VSM's passes read it with ReadFrame.
struct Frame {
    // The host's frame index, increasing by one per frame. Page metadata stamps it (allocation, clear epochs, cooldowns).
    uint32_t frameIndex = 0;
    uint32_t renderWidth = 0;
    uint32_t renderHeight = 0;
    std::vector<FrameView> views;
    // Null when the host published no light table for the frame.
    std::shared_ptr<const ShadowLights> lights;
    // The world-space distance from the camera within which deformed (skinned, wind-animated) casters animate in shadows, as
    // the host has it: not clamped. The clipmap levels receivers read within it take the dynamic layer.
    float deformationShadowRadius = 0.0f;
    // Nothing deforms the casters that only the scene's wind moves: they stand where their stored positions are. Their writers may
    // cache them like rigid casters; a change of this redraws the slices with a dynamic layer.
    bool deformationAtRest = false;
    // How many clipmap levels the directional light's map has this frame (the host's cascade count). Page marking and
    // resolve walk this many; more than VsmMaxSupportedClipmapCount is clamped.
    uint32_t directionalClipmapCount = 0;
};

// The frame an update, preparation or execution context's host data carries; null when there is none. Any thread.
inline std::shared_ptr<const Frame> ReadFrame(const org::IHostExecutionData* hostData) {
    return org::modules::ReadHostFrame<Frame>(hostData);
}

} // namespace org::vsm
