#pragma once

#include <cstdint>

namespace org::vsm {

// The virtual shadow map's settings, by the ids a host registers them under (BasicRenderer registers them with its own
// settings). The VSM reads them through its host's settings service (ORGVirtualShadowMaps/VsmServices.h). The names keep their CLod prefix
// until the VSM's settings are renamed.

inline constexpr const char* VsmDisableVirtualShadowPageCachingSettingName = "clodDisableVirtualShadowPageCaching";
inline constexpr const char* VsmDirectionalMaxBackingResolutionSettingName = "clodDirectionalVirtualShadowMaxBackingResolution";
inline constexpr const char* VsmDirectionalMaxPhysicalPagesSettingName = "clodDirectionalVirtualShadowMaxPhysicalPages";
inline constexpr const char* VsmDirectionalLodBiasSettingName = "clodDirectionalVirtualShadowLodBias";
inline constexpr const char* VsmDirectionalAutoLodBiasSettingName = "clodDirectionalVirtualShadowAutoLodBias";
inline constexpr const char* VsmDirectionalAutoLodBiasScaleSettingName = "clodDirectionalVirtualShadowAutoLodBiasScale";
inline constexpr const char* VsmDirectionalPredictiveLodInvalidationSettingName = "clodDirectionalVirtualShadowPredictiveLodInvalidation";
inline constexpr const char* VsmDirectionalPageRenderBudgetSettingName = "clodDirectionalVirtualShadowPageRenderBudget";
inline constexpr const char* VsmDirectionalUpgradePageRenderBudgetSettingName = "clodDirectionalVirtualShadowUpgradePageRenderBudget";
// Frames a page waits after it was last rendered before a streaming upgrade may render it again. The upgrade stays
// pending meanwhile, so refinements that arrive in the wait share one re-render and none are lost. 0 disables.
inline constexpr const char* VsmUpgradeCooldownFramesSettingName = "clodVirtualShadowUpgradeCooldownFrames";
// The light whose virtual shadow map the VSM debug views show, by light buffer index; 0xFFFFFFFF is the sun. A light
// that no longer has a virtual shadow map falls back to the sun.
inline constexpr const char* VsmDebugLightSettingName = "clodVirtualShadowDebugLight";
// The lights that have a virtual shadow map this frame, for choosing one: their light buffer indices and labels, in
// the same order. Published by the renderer when they change.
inline constexpr const char* VsmDebugLightIndicesSettingName = "clodVirtualShadowDebugLightIndices";
inline constexpr const char* VsmDebugLightLabelsSettingName = "clodVirtualShadowDebugLightLabels";
inline constexpr const char* VsmDirectionalReceiverSubpageModeSettingName = "clodDirectionalVirtualShadowReceiverSubpageMode";
inline constexpr uint32_t VsmReceiverSubpageModeOff = 0u;
inline constexpr uint32_t VsmReceiverSubpageMode4x4 = 4u;
inline constexpr uint32_t VsmReceiverSubpageMode8x8 = 8u;
inline constexpr const char* VsmDirectionalDynamicContentFilterSettingName = "clodDirectionalVirtualShadowDynamicContentFilter";
// How far the sun turns, in degrees, before its cached shadow pages are rendered again from its new direction; 0 follows it
// exactly. Read by the host, which holds the direction (ORGVirtualShadowMaps/VsmLightDirection.h).
inline constexpr const char* VsmDirectionalLightStepDegreesSettingName = "clodDirectionalVirtualShadowLightStepDegrees";
inline constexpr const char* VsmDirectionalSourceAngleDegreesSettingName = "clodDirectionalVirtualShadowSourceAngleDegrees";
// How many local light faces (a spot light is one, a point light six) get virtual shadow maps at once, at most
// VsmMaxLocalFaceCount. 0 shadows no spot or point light.
inline constexpr const char* VsmLocalMaxFacesSettingName = "clodLocalVirtualShadowMaxFaces";
// Added to the mip a local light face's receivers request: positive is coarser.
inline constexpr const char* VsmLocalLodBiasSettingName = "clodLocalVirtualShadowLodBias";
// Added to VsmLocalLodBias for a face whose light moved in the last VsmLocalMovingHoldFrames
// frames. A moving light's faces start over every frame, so every page they need renders every frame: drawing them
// coarser keeps that bounded. The finer pages follow once the light stops.
inline constexpr const char* VsmLocalMovingLodBiasSettingName = "clodLocalVirtualShadowMovingLodBias";
// Diagnostic: every local light face starts over every frame and counts as moving, as if its light moved. Measures the
// cost of moving lights repeatably with the lights held still.
inline constexpr const char* VsmLocalForceInvalidateSettingName = "clodLocalVirtualShadowForceInvalidate";
inline constexpr const char* VsmDirectionalSmrtRayCountDirectionalSettingName = "clodDirectionalVirtualShadowSmrtRayCountDirectional";
inline constexpr const char* VsmDirectionalSmrtSamplesPerRayDirectionalSettingName = "clodDirectionalVirtualShadowSmrtSamplesPerRayDirectional";
inline constexpr const char* VsmDirectionalSmrtMaxRayAngleFromLightDegreesSettingName = "clodDirectionalVirtualShadowSmrtMaxRayAngleFromLightDegrees";
inline constexpr const char* VsmDirectionalSmrtRayLengthScaleDirectionalSettingName = "clodDirectionalVirtualShadowSmrtRayLengthScaleDirectional";
inline constexpr const char* VsmDirectionalSmrtMaxTraceDistanceWorldSettingName = "clodDirectionalVirtualShadowSmrtMaxTraceDistanceWorld";
inline constexpr const char* VsmDirectionalSmrtMaxLateralTexelsSettingName = "clodDirectionalVirtualShadowSmrtMaxLateralTexels";
inline constexpr const char* VsmDirectionalReceiverTraceEnabledSettingName = "clodDirectionalVirtualShadowReceiverTraceEnabled";
inline constexpr const char* VsmDirectionalReceiverTraceSampleCountSettingName = "clodDirectionalVirtualShadowReceiverTraceSampleCount";
inline constexpr const char* VsmDirectionalReceiverTraceMaxDistanceWorldSettingName = "clodDirectionalVirtualShadowReceiverTraceMaxDistanceWorld";
inline constexpr const char* VsmDirectionalReceiverTraceUncertaintyScaleSettingName = "clodDirectionalVirtualShadowReceiverTraceUncertaintyScale";
inline constexpr const char* VsmDirectionalReceiverTraceDepthSafetyScaleSettingName = "clodDirectionalVirtualShadowReceiverTraceDepthSafetyScale";
inline constexpr const char* VsmSkinnedShadowDynamicClipmapCountOverrideSettingName = "clodSkinnedShadowDynamicClipmapCountOverride";

} // namespace org::vsm
