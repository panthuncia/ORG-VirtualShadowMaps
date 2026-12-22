#include "ORGVirtualShadowMaps/VsmManifest.h"

#include <string>

#include "Render/RenderGraph/ModuleBindings.h"

#include "ORGVirtualShadowMaps/VsmNames.h"
#include "ORGVirtualShadowMaps/VsmWriter.h"

namespace org::vsm {

const org::ModuleManifest& Manifest()
{
    static const org::ModuleManifest manifest = [] {
        org::ModuleManifest m;
        m.module = "VirtualShadows";
        m.imports = {
            { .logical = std::string(org::vsm::in::view::PrimaryLinearDepth), .required = true, .kind = org::ResourceKind::Texture },
        };
        m.anchorsUsed = { std::string(kHostAnchorFrameBegin) };
        m.anchorsExported = { std::string(kAnchorPrepare), std::string(kAnchorRasterBegin), std::string(kAnchorRasterEnd),
            std::string(kAnchorFinalize) };
        org::ValidateModuleManifest(m);
        return m;
    }();
    return manifest;
}

} // namespace org::vsm
