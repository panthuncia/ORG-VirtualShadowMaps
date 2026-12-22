#include "PageManagement/VirtualShadowMapAdmitPagesPass.h"
#include "Render/PassBuilders.h"

#include <ORGModuleServices/Modules/ModulePipelineService.h>
#include <ORGVirtualShadowMaps/VsmLayout.h>
#include <ORGVirtualShadowMaps/VsmRootConstants.h>
#include <ORGVirtualShadowMaps/VsmSettingNames.h>
#include <ORGVirtualShadowMaps/VsmNames.h>
#include "Resources/Buffers/Buffer.h"
#include "Resources/PixelBuffer.h"
#include <algorithm>
#include <tracy/Tracy.hpp>

#include <ORGVirtualShadowMaps/RootConstants/vsmAdmitPagesRootConstants.h>
#include <ORGVirtualShadowMaps/RootConstants/vsmApplyUpgradesRootConstants.h>

namespace org::vsm {

VirtualShadowMapAdmitPagesPass::VirtualShadowMapAdmitPagesPass(
    org::vsm::Services services,
    std::shared_ptr<org::vsm::State> state,
    std::shared_ptr<org::PixelBuffer> pageTableTexture,
    std::shared_ptr<org::Buffer> dirtyPageFlagsBuffer,
    std::vector<std::shared_ptr<org::Buffer>> upgradeInputBuffers,
    std::shared_ptr<org::Buffer> pageMetadataBuffer,
    std::shared_ptr<org::Buffer> clipmapInfoBuffer,
    std::shared_ptr<org::Buffer> sliceCamerasBuffer,
    std::shared_ptr<org::Buffer> statsBuffer,
    org::vsm::UpgradeQueue upgradeQueue)
    : m_services(services)
    , m_state(std::move(state))
    , m_pageTableTexture(std::move(pageTableTexture))
    , m_dirtyPageFlagsBuffer(std::move(dirtyPageFlagsBuffer))
    , m_upgradeInputBuffers(std::move(upgradeInputBuffers))
    , m_pageMetadataBuffer(std::move(pageMetadataBuffer))
    , m_clipmapInfoBuffer(std::move(clipmapInfoBuffer))
    , m_sliceCamerasBuffer(std::move(sliceCamerasBuffer))
    , m_statsBuffer(std::move(statsBuffer))
    , m_upgradeQueue(std::move(upgradeQueue))
{
}

VirtualShadowMapAdmitPagesBindings VirtualShadowMapAdmitPagesPass::Declare(org::PassBuilder& declaration)
{
    declaration.PreferQueue(org::QueueKind::Compute).AutomaticQueueAssignment();
    declaration.ConstantBuffer(org::vsm::res::Frame);
    VirtualShadowMapAdmitPagesBindings bindings{
        m_services.Pipelines().DeclarePipeline(org::modules::ComputePipeline(L"VsmShaders/vsmPageManagement.hlsl",
            L"VsmAdmitPagesCSMain", "CLod.VirtualShadow.AdmitPages.PSO")),
        m_services.Pipelines().DeclarePipeline(org::modules::ComputePipeline(L"VsmShaders/vsmPageManagement.hlsl",
            L"VsmApplyExactUpgradesCSMain", "CLod.VirtualShadow.ApplyUpgrades.PSO")),
        declaration.UnorderedAccess(m_pageTableTexture, {static_cast<uint32_t>(org::UAVViewType::Texture2DArrayFull)}),
        declaration.UnorderedAccess(m_dirtyPageFlagsBuffer),
        declaration.UnorderedAccess(m_pageMetadataBuffer),
        declaration.ShaderResource(m_clipmapInfoBuffer),
        declaration.ShaderResource(m_sliceCamerasBuffer),
        declaration.UnorderedAccess(m_statsBuffer)};
    bindings.upgradeInputs.reserve(m_upgradeInputBuffers.size());
    for (const auto& buffer : m_upgradeInputBuffers) {
        bindings.upgradeInputs.push_back(declaration.ShaderResource(buffer));
    }
    return bindings;
}

VirtualShadowMapAdmitPagesFrame VirtualShadowMapAdmitPagesPass::Prepare(
    const VirtualShadowMapAdmitPagesBindings&, const org::PassPrepareContext& preparation) const
{
    VirtualShadowMapAdmitPagesFrame frame{};
    const auto upgrades = m_upgradeQueue.Pending();
    frame.pageTableResolution = org::vsm::ResolveResolutionConfig(org::vsm::ReadResolutionSettings(m_services)).pageTableResolution;
    frame.normalBudget = static_cast<uint32_t>(m_services.GetInt(VsmDirectionalPageRenderBudgetSettingName));
    frame.upgradeBudget = static_cast<uint32_t>(m_services.GetInt(VsmDirectionalUpgradePageRenderBudgetSettingName));
    frame.upgradeCooldownFrames = static_cast<uint32_t>(m_services.GetInt(VsmUpgradeCooldownFramesSettingName));
    frame.upgrades.reserve(upgrades.size());
    for (const auto& entry : upgrades) {
        const auto& work = entry->work;
        if (!work.buffer || !work.inputCount) throw std::logic_error("Invalid shadow upgrade publication");
        const auto found = std::find(m_upgradeInputBuffers.begin(), m_upgradeInputBuffers.end(), work.buffer);
        if (found == m_upgradeInputBuffers.end()) throw std::logic_error("Undeclared shadow upgrade input buffer");
        frame.upgrades.push_back({static_cast<uint32_t>(std::distance(m_upgradeInputBuffers.begin(), found)), work.inputCount});
    }
    m_upgradeQueue.Reserve(upgrades, preparation);
    frame.activeSliceCount = VsmActiveSliceCount(m_state->Counters().activeLocalFaceCount.load(std::memory_order_relaxed));
    return frame;
}

void VirtualShadowMapAdmitPagesPass::Record(const VirtualShadowMapAdmitPagesBindings& bindings,
    const VirtualShadowMapAdmitPagesFrame& frame, org::PassRecordContext& recording) {
    const uint32_t pageTable = recording.Index(bindings.pageTable);
    const uint32_t dirtyPageFlags = recording.Index(bindings.dirtyPageFlags);
    const uint32_t stats = recording.Index(bindings.stats);
    const uint32_t pageMetadata = recording.Index(bindings.pageMetadata);
    // A step with zero groups still binds and pushes; only its dispatch is skipped. Every step ends in a UAV barrier.
    const auto step = [&](const org::modules::ModulePipeline& pipeline, const org::modules::record::MiscConstants& constants, uint32_t groups) {
        recording.BindComputePipeline(pipeline);
        org::modules::record::PushMiscConstants(recording, constants);
        if (groups != 0) recording.Commands().Dispatch(groups, 1, 1);
        recording.UavBarrier();
    };
    for (const auto& upgrade : frame.upgrades) {
        org::modules::record::MiscConstants c{};
        c[VSM_APPLY_UPGRADES_INPUTS_DESCRIPTOR_INDEX] = recording.Index(bindings.upgradeInputs[upgrade.inputIndex]);
        c[VSM_APPLY_UPGRADES_INPUT_COUNT] = upgrade.inputCount;
        c[VSM_APPLY_UPGRADES_PAGE_TABLE_DESCRIPTOR_INDEX] = pageTable;
        c[VSM_APPLY_UPGRADES_DIRTY_FLAGS_DESCRIPTOR_INDEX] = dirtyPageFlags;
        c[VSM_APPLY_UPGRADES_STATS_DESCRIPTOR_INDEX] = stats;
        c[VSM_APPLY_UPGRADES_PAGE_METADATA_DESCRIPTOR_INDEX] = pageMetadata;
        c[VSM_APPLY_UPGRADES_CLIPMAP_COUNT] = VsmMaxSliceCount;
        step(bindings.applyUpgradesPipeline, c, (upgrade.inputCount + 63u) / 64u);
    }
    const uint32_t pageGroups = (frame.pageTableResolution * frame.pageTableResolution + 63u) / 64u;
    // Slice order is admission priority: the sun's clips fine to coarse, then local light faces.
    const uint32_t sliceCount = frame.activeSliceCount;
    for (uint32_t phaseIteration = 0; phaseIteration < 2; ++phaseIteration) {
        for (uint32_t clipmapIndex = 0; clipmapIndex < sliceCount; ++clipmapIndex) {
            org::modules::record::MiscConstants c{};
            c[VSM_ADMIT_PAGE_TABLE_DESCRIPTOR_INDEX] = pageTable;
            c[VSM_ADMIT_DIRTY_FLAGS_DESCRIPTOR_INDEX] = dirtyPageFlags;
            c[VSM_ADMIT_STATS_DESCRIPTOR_INDEX] = stats;
            c[VSM_ADMIT_PAGE_TABLE_RESOLUTION] = frame.pageTableResolution;
            c[VSM_ADMIT_CLIPMAP_INDEX] = clipmapIndex;
            c[VSM_ADMIT_NORMAL_BUDGET] = frame.normalBudget;
            c[VSM_ADMIT_UPGRADE_BUDGET] = frame.upgradeBudget;
            c[VSM_ADMIT_UPGRADE_COOLDOWN_FRAMES] = frame.upgradeCooldownFrames;
            c[VSM_ADMIT_PAGE_METADATA_DESCRIPTOR_INDEX] = pageMetadata;
            c[VSM_ADMIT_UPGRADE_PHASE] = 1u - phaseIteration;
            step(bindings.admitPipeline, c, pageGroups);
        }
    }
}

} // namespace org::vsm
