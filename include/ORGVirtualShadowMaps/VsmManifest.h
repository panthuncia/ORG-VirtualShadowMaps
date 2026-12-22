#pragma once

namespace org { struct ModuleManifest; }

namespace org::vsm {

// The VSM extension's manifest ("VirtualShadows"): the host views it imports (org::vsm::in::view::*, ORGVirtualShadowMaps/VsmNames.h), the host anchor it
// places its first pass against (kHostAnchorFrameBegin) and the anchors it gives writers (ORGVirtualShadowMaps/VsmWriter.h). The passes writers
// add under its scope bring their own imports.
const org::ModuleManifest& Manifest();

} // namespace org::vsm
