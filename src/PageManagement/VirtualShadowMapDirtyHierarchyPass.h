#pragma once

#include <ORGVirtualShadowMaps/VsmServices.h>
#include <ORGVirtualShadowMaps/VsmTypes.h>
#include <memory>
#include <vector>

#include <ORGModuleServices/Modules/ModulePipelineService.h>
#include "RenderPasses/Base/TypedRenderGraphPass.h"
#include <ORGModuleServices/Modules/RecordHelpers.h>

namespace org { class Buffer; }
namespace org { class PixelBuffer; }

namespace org::vsm {

struct VirtualShadowMapDirtyHierarchyBindings {
    org::modules::ModulePipeline pipeline;
    org::DeclaredViewToken pageTable;
    std::vector<org::DeclaredViewToken> hierarchy;
    org::DeclaredViewToken clipmapInfo;
};

struct VirtualShadowMapDirtyHierarchyFrame {
    uint32_t pageTableResolution = 0;
    uint32_t activeSliceCount = 0; // the page table slices in use: the clipmaps' and the active local faces'
};

class VirtualShadowMapDirtyHierarchyPass final : public org::TypedRenderGraphPass<VirtualShadowMapDirtyHierarchyPass,
    VirtualShadowMapDirtyHierarchyFrame, VirtualShadowMapDirtyHierarchyBindings> {
public:
    VirtualShadowMapDirtyHierarchyPass(
        org::vsm::Services services,
        // The VSM's state: the frame's active local light faces.
        std::shared_ptr<org::vsm::State> state,
        std::shared_ptr<org::PixelBuffer> pageTableTexture,
        std::shared_ptr<org::PixelBuffer> dirtyHierarchyTexture,
        std::shared_ptr<org::Buffer> clipmapInfoBuffer);

    VirtualShadowMapDirtyHierarchyBindings Declare(org::PassBuilder& builder);
    VirtualShadowMapDirtyHierarchyFrame Prepare(const VirtualShadowMapDirtyHierarchyBindings&,
        const org::PassPrepareContext& preparation) const;
    static void Record(const VirtualShadowMapDirtyHierarchyBindings&,
        const VirtualShadowMapDirtyHierarchyFrame&, org::PassRecordContext&);

private:
    org::vsm::Services m_services;
    std::shared_ptr<org::vsm::State> m_state;
    std::shared_ptr<org::PixelBuffer> m_pageTableTexture;
    std::shared_ptr<org::PixelBuffer> m_dirtyHierarchyTexture;
    std::shared_ptr<org::Buffer> m_clipmapInfoBuffer;
};

} // namespace org::vsm
