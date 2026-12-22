#pragma once

#include <ORGVirtualShadowMaps/VsmServices.h>
#include <ORGVirtualShadowMaps/VsmTypes.h>
#include <memory>

#include <ORGModuleServices/Modules/ModulePipelineService.h>
#include "RenderPasses/Base/TypedRenderGraphPass.h"
#include <ORGModuleServices/Modules/RecordHelpers.h>

namespace org { class Buffer; }
namespace org { class PixelBuffer; }
namespace org::vsm { class InvalidationQueue; }

namespace org::vsm {

struct VirtualShadowMapInvalidatePagesBindings {
    org::modules::ModulePipeline boundsPipeline;
    org::DeclaredViewToken clipmapInfo, bounds;
    org::DeclaredViewToken pageTable, dirtyFlags, pageMetadata, stats;
};
struct VirtualShadowMapInvalidatePagesFrame {
    uint32_t pageTableResolution = 0;
    uint32_t pendingBoundsCount = 0;
    bool invalidateAllActiveClipmaps = false;
    uint32_t activeLocalFaceCount = 0;
};

class VirtualShadowMapInvalidatePagesPass final : public org::TypedRenderGraphPass<VirtualShadowMapInvalidatePagesPass,
    VirtualShadowMapInvalidatePagesFrame, VirtualShadowMapInvalidatePagesBindings> {
public:
    VirtualShadowMapInvalidatePagesPass(
        org::vsm::Services services,
        // The VSM's state: this pass publishes or reads its frame counters.
        std::shared_ptr<org::vsm::State> state,
        std::shared_ptr<org::Buffer> clipmapInfoBuffer,
        std::shared_ptr<org::PixelBuffer> pageTableTexture,
        std::shared_ptr<org::Buffer> dirtyPageFlagsBuffer,
        std::shared_ptr<org::Buffer> pageMetadataBuffer,
        std::shared_ptr<org::Buffer> statsBuffer,
        // The writers' invalidations (bounds a writer's casters moved within, or "everything"). Null: none.
        std::shared_ptr<org::vsm::InvalidationQueue> extensionInvalidations = nullptr);

    VirtualShadowMapInvalidatePagesBindings Declare(org::PassBuilder& builder);
    void Update(const org::UpdateExecutionContext& executionContext) override;
    VirtualShadowMapInvalidatePagesFrame Prepare(const VirtualShadowMapInvalidatePagesBindings&,
        const org::PassPrepareContext& preparation) const;
    static void Record(const VirtualShadowMapInvalidatePagesBindings&,
        const VirtualShadowMapInvalidatePagesFrame&, org::PassRecordContext&);

private:
    org::vsm::Services m_services;
    std::shared_ptr<org::vsm::State> m_state;
    std::shared_ptr<org::Buffer> m_clipmapInfoBuffer;
    std::shared_ptr<org::PixelBuffer> m_pageTableTexture;
    std::shared_ptr<org::Buffer> m_dirtyPageFlagsBuffer;
    std::shared_ptr<org::Buffer> m_pageMetadataBuffer;
    std::shared_ptr<org::Buffer> m_statsBuffer;
    std::shared_ptr<org::Buffer> m_boundsInvalidationBuffer;
    std::shared_ptr<org::vsm::InvalidationQueue> m_extensionInvalidations;
    uint32_t m_pendingBoundsCount = 0u;
    bool m_invalidateAllActiveClipmaps = false;
};

} // namespace org::vsm
