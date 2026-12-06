#pragma once

namespace org { class RenderPassBuilder; struct ModuleBindings; }

// vsm.receiver.v1 on the C++ side: what a pass whose shaders call vsmReceiver.v1.hlsli declares.
namespace vsm {

struct ReceiverReads {
    // The pass's shaders define VSM_RECEIVER_TELEMETRY: Vsm::Stats and Vsm::ReceiverHistory are written (the history exists
    // only when the atlas was made with AtlasReceiverOptions::telemetry).
    bool telemetry = false;
    // The host's names for the VSM's: the bindings it gave the VSM extension. A host pass declares by the host's names. Null:
    // the VSM's own names.
    const org::ModuleBindings* bindings = nullptr;
};

// Declares the VSM resources a receiver reads: Vsm::Frame (constant buffer), Vsm::ClipmapInfo, Vsm::SliceCameras,
// Vsm::PhysicalPageInfo, Vsm::PhysicalPages and Vsm::PageTable (every slice and mip), plus with telemetry Vsm::Stats and
// Vsm::ReceiverHistory for unordered access. The adaptive receiver trace (VSM_RECEIVER_SCREEN_TRACE) also reads the host's
// primary linear depth (VsmIn::View::PrimaryLinearDepth), which the pass declares itself.
void DeclareReceiverReads(org::RenderPassBuilder& builder, const ReceiverReads& reads);

} // namespace vsm
