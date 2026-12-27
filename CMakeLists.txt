# ORGVirtualShadows: virtual shadow maps for OpenRenderGraph hosts. This directory is the root of the ORG-VirtualShadowMaps
# repository: it builds as a subdirectory of a host (BasicRenderer adds it) or on its own against OpenRenderGraph.
#
# What lives here so far is the writer contract (include/ORGVirtualShadowMaps/VsmWriter.h): how a geometry system draws its casters into the
# VSM (vsm::IWriter, vsm::WriterContext), the invalidation queue, the configuration and frame state writers read
# (vsm::State) and the anchors writers order their passes against; the atlas, layout, manifest and services the page
# management uses; and the shaders (shaders/, staged by vsm_stage_module_shaders). The page management passes (src/PageManagement/)
# run in the VirtualShadows graph extension (ORGVirtualShadowMaps/VsmExtension.h).
#
# The VSM knows nothing of the geometry that draws into it: nothing here includes a host's or a writer's headers
# (VsmModuleBoundaryAudit, below).
cmake_minimum_required(VERSION 3.21)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(ORGVirtualShadows LANGUAGES C CXX)
    enable_testing()
endif()

# OpenRenderGraph and ORGModuleServices: the host's targets, or the source trees ORG_OPENRENDERGRAPH_DIR and ORG_MODULE_SERVICES_DIR
# name (the same two variables for every ORG module).
if(NOT TARGET ORGModuleServices::ORGModuleServices)
    set(ORG_MODULE_SERVICES_DIR "" CACHE PATH "ORGModuleServices source tree")
    if(NOT EXISTS "${ORG_MODULE_SERVICES_DIR}/cmake/OrgModule.cmake")
        message(FATAL_ERROR "ORGVirtualShadows needs ORGModuleServices, and there is no target ORGModuleServices::ORGModuleServices. Either add "
            "OpenRenderGraph and ORGModuleServices to the build before ORGVirtualShadows, or set ORG_MODULE_SERVICES_DIR to its source tree "
            "(https://github.com/panthuncia/ORGModuleServices); it is \"${ORG_MODULE_SERVICES_DIR}\".")
    endif()
    set(ORG_MODULE_SERVICES_CMAKE_DIR "${ORG_MODULE_SERVICES_DIR}/cmake")
endif()
include("${ORG_MODULE_SERVICES_CMAKE_DIR}/OrgModule.cmake")
org_module_dependencies(ORGVirtualShadows)

add_library(VsmCore STATIC
    include/ORGVirtualShadowMaps/VsmTypes.h
    include/ORGVirtualShadowMaps/VsmUpgrades.h
    include/ORGVirtualShadowMaps/VsmFrame.h
    include/ORGVirtualShadowMaps/VsmWriter.h
    include/ORGVirtualShadowMaps/VsmNames.h
    include/ORGVirtualShadowMaps/VsmLayout.h
    include/ORGVirtualShadowMaps/VsmMath.h
    include/ORGVirtualShadowMaps/VsmLightDirection.h
    include/ORGVirtualShadowMaps/VsmSettingNames.h
    include/ORGVirtualShadowMaps/VsmRootConstants.h
    include/ORGVirtualShadowMaps/VsmServices.h
    include/ORGVirtualShadowMaps/VsmAtlas.h
    include/ORGVirtualShadowMaps/VsmBuildOptions.h
    include/ORGVirtualShadowMaps/VsmManifest.h
    include/ORGVirtualShadowMaps/VsmExtension.h
    include/ORGVirtualShadowMaps/VsmSettings.h
    include/ORGVirtualShadowMaps/VsmReceiver.h
    include/ORGVirtualShadowMaps/VsmDebugViews.h
    include/ORGVirtualShadowMaps/RootConstants/vsmAdmitPagesRootConstants.h
    include/ORGVirtualShadowMaps/RootConstants/vsmAllocateRootConstants.h
    include/ORGVirtualShadowMaps/RootConstants/vsmApplyUpgradesRootConstants.h
    include/ORGVirtualShadowMaps/RootConstants/vsmBuildActiveBlocksRootConstants.h
    include/ORGVirtualShadowMaps/RootConstants/vsmBuildMarkTilesRootConstants.h
    include/ORGVirtualShadowMaps/RootConstants/vsmBuildPageListsRootConstants.h
    include/ORGVirtualShadowMaps/RootConstants/vsmClearDirtyBitsRootConstants.h
    include/ORGVirtualShadowMaps/RootConstants/vsmClearRootConstants.h
    include/ORGVirtualShadowMaps/RootConstants/vsmComposeRootConstants.h
    include/ORGVirtualShadowMaps/RootConstants/vsmDeduplicatePredictedPagesRootConstants.h
    include/ORGVirtualShadowMaps/RootConstants/vsmDirtyHierarchyRootConstants.h
    include/ORGVirtualShadowMaps/RootConstants/vsmExpandPredictedPagesRootConstants.h
    include/ORGVirtualShadowMaps/RootConstants/vsmFreeWrappedRootConstants.h
    include/ORGVirtualShadowMaps/RootConstants/vsmGatherStatsRootConstants.h
    include/ORGVirtualShadowMaps/RootConstants/vsmInvalidateRootConstants.h
    include/ORGVirtualShadowMaps/RootConstants/vsmMarkBlocksRootConstants.h
    include/ORGVirtualShadowMaps/RootConstants/vsmResolveMarkedBlocksRootConstants.h
    include/ORGVirtualShadowMaps/RootConstants/vsmSetupRootConstants.h
    include/ORGVirtualShadowMaps/RootConstants/vsmBuildDispatchArgsRootConstants.h
    include/ORGVirtualShadowMaps/RootConstants/vsmClearUintBufferRootConstants.h
    src/VsmWriter.cpp
    src/VsmServices.cpp
    src/VsmSettings.cpp
    src/VsmReceiver.cpp
    src/VsmAtlas.cpp
    src/VsmManifest.cpp
    src/VsmExtension.cpp
    src/PageManagement/VirtualShadowMapAdmitPagesPass.cpp
    src/PageManagement/VirtualShadowMapAdmitPagesPass.h
    src/PageManagement/VirtualShadowMapAllocatePagesPass.cpp
    src/PageManagement/VirtualShadowMapAllocatePagesPass.h
    src/PageManagement/VirtualShadowMapBuildActiveBlocksPass.cpp
    src/PageManagement/VirtualShadowMapBuildActiveBlocksPass.h
    src/PageManagement/VirtualShadowMapBuildDispatchArgsPass.cpp
    src/PageManagement/VirtualShadowMapBuildDispatchArgsPass.h
    src/PageManagement/VirtualShadowMapBuildMarkTilesPass.cpp
    src/PageManagement/VirtualShadowMapBuildMarkTilesPass.h
    src/PageManagement/VirtualShadowMapBuildPageListsPass.cpp
    src/PageManagement/VirtualShadowMapBuildPageListsPass.h
    src/PageManagement/VirtualShadowMapClearDirtyBitsPass.cpp
    src/PageManagement/VirtualShadowMapClearDirtyBitsPass.h
    src/PageManagement/VirtualShadowMapClearPagesPass.cpp
    src/PageManagement/VirtualShadowMapClearPagesPass.h
    src/PageManagement/VirtualShadowMapComposePagesPass.cpp
    src/PageManagement/VirtualShadowMapComposePagesPass.h
    src/PageManagement/VirtualShadowMapDeduplicatePredictedPagesPass.cpp
    src/PageManagement/VirtualShadowMapDeduplicatePredictedPagesPass.h
    src/PageManagement/VirtualShadowMapDirtyHierarchyPass.cpp
    src/PageManagement/VirtualShadowMapDirtyHierarchyPass.h
    src/PageManagement/VirtualShadowMapExpandPredictedPagesPass.cpp
    src/PageManagement/VirtualShadowMapExpandPredictedPagesPass.h
    src/PageManagement/VirtualShadowMapFreeWrappedPagesPass.cpp
    src/PageManagement/VirtualShadowMapFreeWrappedPagesPass.h
    src/PageManagement/VirtualShadowMapGatherStatsPass.cpp
    src/PageManagement/VirtualShadowMapGatherStatsPass.h
    src/PageManagement/VirtualShadowMapInvalidatePagesPass.cpp
    src/PageManagement/VirtualShadowMapInvalidatePagesPass.h
    src/PageManagement/VirtualShadowMapMarkPagesPass.cpp
    src/PageManagement/VirtualShadowMapMarkPagesPass.h
    src/PageManagement/VirtualShadowMapResolveMarkedBlocksPass.cpp
    src/PageManagement/VirtualShadowMapResolveMarkedBlocksPass.h
    src/PageManagement/VirtualShadowMapSetupHistory.h
    src/PageManagement/VirtualShadowMapSetupPass.cpp
    src/PageManagement/VirtualShadowMapSetupPass.h
)
add_library(ORGVirtualShadows::Core ALIAS VsmCore)
set_target_properties(VsmCore PROPERTIES CXX_STANDARD 23 CXX_STANDARD_REQUIRED ON)
target_include_directories(VsmCore PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include" PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
# ORGModuleServices for the scene contracts the VSM's frame reads (ORGVirtualShadowMaps/VsmFrame.h: org::modules::scene::Camera).
target_link_libraries(VsmCore PUBLIC OpenRenderGraph::OpenRenderGraph ORGModuleServices::ORGModuleServices)
if(MSVC)
    target_compile_options(VsmCore PRIVATE /Zc:preprocessor /EHsc)
endif()

# The shaders are compiled at run time by the host, from a directory it chooses and registers as the "VsmShaders/" include
# prefix; every include between them is spelled through that prefix:
#   <dir>/                             the VSM's shaders (shaders/*.hlsl, *.hlsli): page management (vsmPageManagement.hlsl) and
#                                      the writer contract writers include (vsmWriter.hlsli)
#   <dir>/VSM/RootConstants/           the pass constant headers the shaders share with the passes (include/ORGVirtualShadowMaps/RootConstants)
#   <dir>/ORGModuleServices/Modules/   the OMS module ABI headers the shaders include
# The page management also includes the host's view interface, "VsmHost/vsm_view.hlsli", from the host's shader root
# (the contract is documented in BasicRenderer's copy, shaders/host/vsm/vsm_view.hlsli).
set(VSM_SHADER_SOURCE_DIR "${CMAKE_CURRENT_LIST_DIR}/shaders")
set(VSM_ORG_MODULE_SHADER_DIR "${ORG_MODULE_SERVICES_SHADER_DIR}")
set(VSM_SHADER_FILES
    "${VSM_SHADER_SOURCE_DIR}/vsmClipmap.hlsli"
    "${VSM_SHADER_SOURCE_DIR}/vsmDepth.hlsli"
    "${VSM_SHADER_SOURCE_DIR}/vsmPageManagement.hlsl"
    "${VSM_SHADER_SOURCE_DIR}/vsmPageManagement.hlsli"
    "${VSM_SHADER_SOURCE_DIR}/vsmReceiver.hlsli"
    "${VSM_SHADER_SOURCE_DIR}/vsmReceiverRequests.hlsli"
    "${VSM_SHADER_SOURCE_DIR}/vsmWave.hlsli"
    "${VSM_SHADER_SOURCE_DIR}/vsmWriter.hlsli")
set(VSM_SHADER_ROOT_CONSTANT_HEADERS
    "${CMAKE_CURRENT_LIST_DIR}/include/ORGVirtualShadowMaps/RootConstants/vsmAdmitPagesRootConstants.h"
    "${CMAKE_CURRENT_LIST_DIR}/include/ORGVirtualShadowMaps/RootConstants/vsmAllocateRootConstants.h"
    "${CMAKE_CURRENT_LIST_DIR}/include/ORGVirtualShadowMaps/RootConstants/vsmApplyUpgradesRootConstants.h"
    "${CMAKE_CURRENT_LIST_DIR}/include/ORGVirtualShadowMaps/RootConstants/vsmBuildActiveBlocksRootConstants.h"
    "${CMAKE_CURRENT_LIST_DIR}/include/ORGVirtualShadowMaps/RootConstants/vsmBuildMarkTilesRootConstants.h"
    "${CMAKE_CURRENT_LIST_DIR}/include/ORGVirtualShadowMaps/RootConstants/vsmBuildPageListsRootConstants.h"
    "${CMAKE_CURRENT_LIST_DIR}/include/ORGVirtualShadowMaps/RootConstants/vsmClearDirtyBitsRootConstants.h"
    "${CMAKE_CURRENT_LIST_DIR}/include/ORGVirtualShadowMaps/RootConstants/vsmClearRootConstants.h"
    "${CMAKE_CURRENT_LIST_DIR}/include/ORGVirtualShadowMaps/RootConstants/vsmComposeRootConstants.h"
    "${CMAKE_CURRENT_LIST_DIR}/include/ORGVirtualShadowMaps/RootConstants/vsmDeduplicatePredictedPagesRootConstants.h"
    "${CMAKE_CURRENT_LIST_DIR}/include/ORGVirtualShadowMaps/RootConstants/vsmDirtyHierarchyRootConstants.h"
    "${CMAKE_CURRENT_LIST_DIR}/include/ORGVirtualShadowMaps/RootConstants/vsmExpandPredictedPagesRootConstants.h"
    "${CMAKE_CURRENT_LIST_DIR}/include/ORGVirtualShadowMaps/RootConstants/vsmFreeWrappedRootConstants.h"
    "${CMAKE_CURRENT_LIST_DIR}/include/ORGVirtualShadowMaps/RootConstants/vsmGatherStatsRootConstants.h"
    "${CMAKE_CURRENT_LIST_DIR}/include/ORGVirtualShadowMaps/RootConstants/vsmInvalidateRootConstants.h"
    "${CMAKE_CURRENT_LIST_DIR}/include/ORGVirtualShadowMaps/RootConstants/vsmMarkBlocksRootConstants.h"
    "${CMAKE_CURRENT_LIST_DIR}/include/ORGVirtualShadowMaps/RootConstants/vsmResolveMarkedBlocksRootConstants.h"
    "${CMAKE_CURRENT_LIST_DIR}/include/ORGVirtualShadowMaps/RootConstants/vsmSetupRootConstants.h"
    "${CMAKE_CURRENT_LIST_DIR}/include/ORGVirtualShadowMaps/RootConstants/vsmBuildDispatchArgsRootConstants.h"
    "${CMAKE_CURRENT_LIST_DIR}/include/ORGVirtualShadowMaps/RootConstants/vsmClearUintBufferRootConstants.h")
set(VSM_SHADER_ORG_MODULE_FILES
    "${VSM_ORG_MODULE_SHADER_DIR}/Modules/orgModuleAbi.hlsli"
    "${VSM_ORG_MODULE_SHADER_DIR}/Modules/orgSceneContracts.hlsli"
    "${VSM_ORG_MODULE_SHADER_DIR}/Modules/orgLoadingUtils.hlsli"
    "${VSM_ORG_MODULE_SHADER_DIR}/Modules/orgWaveIntrinsics.hlsli"
    "${VSM_ORG_MODULE_SHADER_DIR}/Modules/orgDispatch.hlsli"
    "${VSM_ORG_MODULE_SHADER_DIR}/Modules/orgRtasArgs.hlsli")
target_sources(VsmCore PRIVATE ${VSM_SHADER_FILES})
set_source_files_properties(${VSM_SHADER_FILES} PROPERTIES HEADER_FILE_ONLY ON)

org_module_shader_files(Vsm "" ${VSM_SHADER_FILES})
org_module_shader_files(Vsm "VSM/RootConstants" ${VSM_SHADER_ROOT_CONSTANT_HEADERS})
org_module_shader_files(Vsm "ORGModuleServices/Modules" ${VSM_SHADER_ORG_MODULE_FILES})

# vsm_stage_module_shaders(<target> <stage dir>): stages the VSM's shaders into <stage dir> before <target> builds.
function(vsm_stage_module_shaders target stage_dir)
    org_module_stage_shaders(Vsm "${target}" "${stage_dir}")
endfunction()

# The boundary: nothing here includes a host's or another module's headers, or names a host resource.
org_module_switch(ORGVSM_BUILD_TESTS "Build ORGVirtualShadows's tests")
if(ORGVSM_BUILD_TESTS)
    org_module_boundary_audit(VsmModuleBoundaryAudit INCLUDE_PREFIX ORGVirtualShadowMaps/ SHADER_PREFIXES VsmShaders/ ORGModuleServices/ VsmHost/vsm_)
endif()
