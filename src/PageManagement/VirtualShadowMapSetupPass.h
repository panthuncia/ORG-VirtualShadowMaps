#pragma once

#include <ORGVirtualShadowMaps/VsmLightDirection.h>
#include <ORGVirtualShadowMaps/VsmServices.h>
#include <ORGVirtualShadowMaps/VsmTypes.h>
#include <ORGVirtualShadowMaps/VsmFrame.h>

#include <array>
#include <cstdint>
#include <memory>

#include <ORGVirtualShadowMaps/VsmMath.h>

#include <ORGVirtualShadowMaps/VsmLayout.h>
#include <ORGModuleServices/Modules/ModulePipelineService.h>
#include "RenderPasses/Base/TypedRenderGraphPass.h"
#include <ORGModuleServices/Modules/RecordHelpers.h>
#include "PageManagement/VirtualShadowMapSetupHistory.h"

namespace org { class Buffer; }
namespace org { class PixelBuffer; }
namespace org::vsm { class WriterRegistry; }

namespace org::vsm {

struct VirtualShadowMapSetupBindings {
    org::modules::ModulePipeline pipeline;
    org::DeclaredViewToken pageTable, pageMetadata, allocationCount, dirtyFlags;
    org::DeclaredViewToken clipmapInfo, stats, fallbackCandidateCount;
};
struct VirtualShadowMapSetupFrame {
    uint32_t pageTableResolution = 0;
    uint32_t sliceCount = 0; // the slices in use this frame or the last
    uint32_t packedConfig0 = 0, packedConfig1 = 0;
    uint32_t packedFlags = 0;
    float autoBiasScale = 0.0f;
};

class VirtualShadowMapSetupPass final : public org::TypedRenderGraphPass<VirtualShadowMapSetupPass,
    VirtualShadowMapSetupFrame, VirtualShadowMapSetupBindings> {
public:
    VirtualShadowMapSetupPass(
        org::vsm::Services services,
        // The VSM's state: this pass publishes or reads its frame counters.
        std::shared_ptr<org::vsm::State> state,
        std::shared_ptr<org::PixelBuffer> pageTableTexture,
        std::shared_ptr<org::Buffer> pageMetadataBuffer,
        std::shared_ptr<org::Buffer> allocationCountBuffer,
        std::shared_ptr<org::Buffer> dirtyPageFlagsBuffer,
        std::shared_ptr<org::Buffer> clipmapInfoBuffer,
        // org::vsm::res::Frame, uploaded here each frame.
        std::shared_ptr<org::Buffer> frameBuffer,
        std::shared_ptr<org::Buffer> sliceCameraBuffer,
        std::shared_ptr<org::Buffer> viewSliceBuffer,
        std::shared_ptr<org::Buffer> statsBuffer,
        std::shared_ptr<org::Buffer> fallbackCandidateCountBuffer,
        // Cleared here each frame; writers set it when they could not draw everything.
        std::shared_ptr<org::Buffer> writersIncompleteBuffer,
        std::shared_ptr<org::vsm::WriterRegistry> virtualShadowCasters,
        std::shared_ptr<org::vsm::SetupHistory> history,
        std::shared_ptr<org::PixelBuffer> physicalPagesTexture,
        std::shared_ptr<org::PixelBuffer> staticPhysicalPagesTexture);

    VirtualShadowMapSetupBindings Declare(org::PassBuilder& builder);
    void Initialize();
    void Update(const org::UpdateExecutionContext& executionContext) override;
    VirtualShadowMapSetupFrame Prepare(const VirtualShadowMapSetupBindings&,
        const org::PassPrepareContext& preparation) const;
    static void Record(const VirtualShadowMapSetupBindings&,
        const VirtualShadowMapSetupFrame&, org::PassRecordContext&);
    void ShutdownPass();

private:
    org::vsm::Services m_services;
    std::shared_ptr<org::vsm::State> m_state;
    std::shared_ptr<org::PixelBuffer> m_pageTableTexture;
    std::shared_ptr<org::Buffer> m_pageMetadataBuffer;
    std::shared_ptr<org::Buffer> m_allocationCountBuffer;
    std::shared_ptr<org::Buffer> m_dirtyPageFlagsBuffer;
    std::shared_ptr<org::Buffer> m_clipmapInfoBuffer;
    std::shared_ptr<org::Buffer> m_frameBuffer;
    std::shared_ptr<org::Buffer> m_sliceCameraBuffer;
    std::shared_ptr<org::Buffer> m_viewSliceBuffer;
    std::shared_ptr<org::Buffer> m_statsBuffer;
    std::shared_ptr<org::Buffer> m_fallbackCandidateCountBuffer;
    std::shared_ptr<org::Buffer> m_writersIncompleteBuffer;
    std::shared_ptr<org::vsm::WriterRegistry> m_virtualShadowCasters;
    bool m_resetResources = false;
    bool m_resetReasonForced = false;
    bool m_resetReasonNoPreviousState = false;
    bool m_resetReasonStructureMismatch = false;
    bool m_resetReasonLightDirectionChanged = false;
    bool m_feedbackRecoveryRefresh = false;

    std::shared_ptr<org::PixelBuffer> m_physicalPagesTexture;       // read for its backing generation alone
    std::shared_ptr<org::PixelBuffer> m_staticPhysicalPagesTexture; // as the dynamic pages
    std::shared_ptr<org::vsm::SetupHistory> m_history;
    uint32_t m_sliceCount = VsmFirstLocalSlice;
    bool m_firstSetup = true;
    // The graph's: its first frame has no linear depth of the frame before.
    bool m_previousMarkCameraValid = false;
    bool m_warnedViewRowOverflow = false;
};

} // namespace org::vsm
