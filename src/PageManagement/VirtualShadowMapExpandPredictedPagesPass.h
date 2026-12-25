#pragma once

#include <ORGVirtualShadowMaps/VsmServices.h>
#include <array>
#include <memory>

#include <ORGModuleServices/Modules/ModulePipelineService.h>
#include "RenderPasses/Base/TypedRenderGraphPass.h"
#include <ORGModuleServices/Modules/RecordHelpers.h>

namespace org { class Buffer; }
namespace org { class PixelBuffer; }

namespace org::vsm {

struct VirtualShadowMapExpandPredictedPagesBindings {
    org::modules::ModulePipeline stampContentGenerationPipeline, expandPipeline, resetCandidateCountPipeline;
    org::DeclaredViewToken candidates, candidateCount, rawPages, rawCount, clipmapInfo;
    org::DeclaredViewToken scratch, stats, pageTable, pageMetadata, writersIncomplete, dirtyFlags;
    uint32_t physicalPageCount = 0;
};

class VirtualShadowMapExpandPredictedPagesPass final : public org::TypedRenderGraphPass<VirtualShadowMapExpandPredictedPagesPass,
    org::EmptyPassFrameData, VirtualShadowMapExpandPredictedPagesBindings> {
public:
    VirtualShadowMapExpandPredictedPagesPass(
        org::vsm::Services services,
        std::shared_ptr<org::Buffer> predictiveCandidatesBuffer,
        std::shared_ptr<org::Buffer> predictiveCandidateCountBuffer,
        std::shared_ptr<org::Buffer> predictiveRawPagesBuffer,
        std::shared_ptr<org::Buffer> predictiveRawPageCountBuffer,
        std::shared_ptr<org::Buffer> clipmapInfoBuffer,
        std::shared_ptr<org::Buffer> scratchBitsetBuffer,
        std::shared_ptr<org::Buffer> statsBuffer,
        std::shared_ptr<org::PixelBuffer> pageTableTexture,
        std::shared_ptr<org::Buffer> pageMetadataBuffer,
        uint32_t physicalPageCount,
        // Nonzero when a writer could not draw everything this frame (Resources::writersIncomplete).
        std::shared_ptr<org::Buffer> writersIncompleteBuffer,
        std::shared_ptr<org::Buffer> dirtyFlagsBuffer);

    VirtualShadowMapExpandPredictedPagesBindings Declare(org::PassBuilder& builder);
    static void Record(const VirtualShadowMapExpandPredictedPagesBindings&, org::PassRecordContext&);

private:
    org::vsm::Services m_services;
    std::shared_ptr<org::Buffer> m_predictiveCandidatesBuffer;
    std::shared_ptr<org::Buffer> m_predictiveCandidateCountBuffer;
    std::shared_ptr<org::Buffer> m_predictiveRawPagesBuffer;
    std::shared_ptr<org::Buffer> m_predictiveRawPageCountBuffer;
    std::shared_ptr<org::Buffer> m_clipmapInfoBuffer;
    std::shared_ptr<org::Buffer> m_scratchBitsetBuffer;
    std::shared_ptr<org::Buffer> m_statsBuffer;
    std::shared_ptr<org::PixelBuffer> m_pageTableTexture;
    std::shared_ptr<org::Buffer> m_pageMetadataBuffer;
    uint32_t m_physicalPageCount = 0u;
    std::shared_ptr<org::Buffer> m_writersIncompleteBuffer;
    std::shared_ptr<org::Buffer> m_dirtyFlagsBuffer;
};

} // namespace org::vsm
