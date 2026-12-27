#pragma once

#include <string_view>

#include "ORGVirtualShadowMaps/VsmWriter.h"

// The names the virtual shadow map goes by in a host's graph: its passes ("Vsm::*"), the passes behind its anchors, and the
// logical names of the resources writers and receivers read ("Vsm::*", in C++ and in shaders' ResourceDescriptorIndex). A host
// maps the logical names to its own through org::ModuleBindings.
namespace org::vsm {

	// The prefix the VSM's shaders are named and included under: its shader root.
	inline constexpr std::string_view kShaderPrefix = "VsmShaders/";
	// The prefix of the host's implementation of the VSM's view interface (vsm_view.hlsli): the VSM's shaders include it under
	// it, and the host registers it for the folder its implementation is in.
	inline constexpr std::string_view kHostShaderPrefix = "VsmHost/";

	// Every VSM pass is named "Vsm::<suffix>".
	inline constexpr std::string_view kPassPrefix = "Vsm::";

	// The concrete pass behind one of the VSM's anchors (VsmWriter.h), or "" for a name that is not one. A module that orders
	// a pass of its own against the VSM binds the anchor to this in its org::ModuleBindings.
	inline constexpr std::string_view AnchorPassName(std::string_view anchor) {
		if (anchor == kAnchorPrepare) return "Vsm::FreeWrappedPagesPass";
		if (anchor == kAnchorRasterBegin) return "Vsm::DirtyHierarchyPass";
		if (anchor == kAnchorRasterEnd) return "Vsm::FinalizeFallbackPagesPass";
		if (anchor == kAnchorFinalize) return "Vsm::ComposePagesPass";
		return {};
	}

} // namespace org::vsm

// The VSM's resources by logical name.
namespace org::vsm::res {
	inline constexpr std::string_view ClipmapInfo = "Vsm::ClipmapInfo";
	inline constexpr std::string_view PhysicalPages = "Vsm::PhysicalPages";
	inline constexpr std::string_view PageTable = "Vsm::PageTable";
	inline constexpr std::string_view PhysicalPageInfo = "Vsm::PhysicalPageInfo";
	inline constexpr std::string_view Stats = "Vsm::Stats";
	// With receiver telemetry: each receiver pixel's outcome, two slices ping-ponged by frame (RGBA32_UINT, render size).
	inline constexpr std::string_view ReceiverHistory = "Vsm::ReceiverHistory";
	// The depths, by mark tile, of receivers that are not in the primary linear depth (transparent surfaces): written while they
	// shade (vsmReceiverRequests.hlsli), marked by the next frame (uint, VsmReceiverRequestWordCount of them).
	inline constexpr std::string_view ReceiverRequests = "Vsm::ReceiverRequests";
	// The frame as the VSM sees it (VsmFrameInfo, a constant buffer): frame index, configuration, the primary camera.
	inline constexpr std::string_view Frame = "Vsm::Frame";
	// The camera of each page table slice (VsmSliceCamera).
	inline constexpr std::string_view SliceCameras = "Vsm::SliceCameras";
	// The first slice each camera buffer index renders, or VsmInvalidSlice (uint, VsmMaxViewRowCount of them).
	inline constexpr std::string_view ViewSlices = "Vsm::ViewSlices";
} // namespace org::vsm::res

// What the VSM's page management reads from the host's views (the rest of the frame comes in org::vsm::Frame) (the VSM host view interface,
// shaders/host/vsm/vsm_view.hlsli). A host binds each to its own resource through org::ModuleBindings.
namespace org::vsm::in::view {
	// The primary view's linear depth, which page marking reads.
	inline constexpr std::string_view PrimaryLinearDepth = "VsmIn::View::PrimaryLinearDepth";
} // namespace org::vsm::in::view
