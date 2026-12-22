#pragma once

#include <array>
#include <cstdint>
#include <string_view>

// The debug views of a receiver's lookup: the kVsmDebugView* values of vsmReceiver.hlsli (VsmReceiverDebugColor) and their
// names, for a host's output menu. A host maps its own output types to these.
namespace org::vsm {

enum class DebugView : uint32_t {
    PreferredClipmap = 0,
    SampledClipmap = 1,
    PageState = 2,
    PhysicalPage = 3,  // an id to colour (VsmReceiverDebugPhysicalPageId), not a colour
    RerenderedThisFrame = 4,
    CachedBasisCorrection = 5,
    PageLocalTexel = 6,
    DepthMargin = 7,
    ClipComparison = 8,
    ClipGridOffset = 9,
    TraceFootprint = 10,
};

inline constexpr uint32_t kDebugViewCount = 11u;

inline constexpr std::array<std::string_view, kDebugViewCount> kDebugViewNames = {
    "VSM Preferred Clipmap",
    "VSM Sampled Clipmap",
    "VSM Page State / Sample Result",
    "VSM Physical Page",
    "VSM Static Re-rendered This Frame",
    "VSM Cached Basis Correction",
    "VSM Page-local Texel",
    "VSM Depth-test Margin",
    "VSM Adjacent Clip Comparison",
    "VSM Adjacent Clip Grid Offset",
    "VSM Trace Footprint",
};

inline constexpr std::string_view DebugViewName(DebugView view)
{
    return kDebugViewNames[static_cast<uint32_t>(view)];
}

} // namespace org::vsm
