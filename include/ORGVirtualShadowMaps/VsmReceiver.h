#pragma once

namespace org { class RenderPassBuilder; struct ModuleBindings; }

// vsm.receiver on the C++ side: what a pass whose shaders call vsmReceiver.hlsli declares.
namespace org::vsm {

struct ReceiverReads {
    // The pass's shaders define VSM_RECEIVER_TELEMETRY: org::vsm::res::Stats and org::vsm::res::ReceiverHistory are written (the history exists
    // only when the atlas was made with AtlasReceiverOptions::telemetry).
    bool telemetry = false;
    // The host's names for the VSM's: the bindings it gave the VSM extension. A host pass declares by the host's names. Null:
    // the VSM's own names.
    const org::ModuleBindings* bindings = nullptr;
};

// Declares the VSM resources a receiver reads: org::vsm::res::Frame (constant buffer), org::vsm::res::ClipmapInfo, org::vsm::res::SliceCameras,
// org::vsm::res::PhysicalPageInfo, org::vsm::res::PhysicalPages and org::vsm::res::PageTable (every slice and mip), plus with telemetry org::vsm::res::Stats and
// org::vsm::res::ReceiverHistory for unordered access. The adaptive receiver trace (VSM_RECEIVER_SCREEN_TRACE) also reads the host's
// primary linear depth (org::vsm::in::view::PrimaryLinearDepth), which the pass declares itself.
void DeclareReceiverReads(org::RenderPassBuilder& builder, const ReceiverReads& reads);

} // namespace org::vsm
