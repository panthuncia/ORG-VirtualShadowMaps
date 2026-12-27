# ORG-VirtualShadowMaps

Virtual shadow maps for [OpenRenderGraph](https://github.com/panthuncia/OpenRenderGraph) hosts.

The library owns the page tables, the physical page atlases, page management and invalidation, and the receiver lookup. It
knows nothing of the geometry that draws into it: geometry systems are *writers* (`vsm::IWriter`, `include/ORGVirtualShadowMaps/VsmWriter.h`)
that add their cull and raster passes at the VSM's anchors and write depth through the `vsm.writer` shader contract.
ClusterLOD (ORG-ClusterLOD) is one writer; others are hosts' own (grass, strand hair).

## Status

The writer contract is here: `vsm::IWriter`, `vsm::WriterContext`, `vsm::WriterRegistry`, `vsm::InvalidationQueue`,
`vsm::State` (resolution configuration and the sun's clipmap classification) and the anchors `vsm.prepare`,
`vsm.raster.begin`, `vsm.raster.end` and `vsm.finalize`. So are the VSM's shaders (`shaders/`: page management and the
`vsm.writer` contract, `vsmWriter.hlsli`; the `vsm.receiver` lookup, `vsmReceiver.hlsli`, with
`vsm::DeclareReceiverReads`, the receiver settings `ORGVirtualShadowMaps/VsmSettings.h` and the debug views `ORGVirtualShadowMaps/VsmDebugViews.h`) and the
pass constant headers they share with the passes
(`include/ORGVirtualShadowMaps/RootConstants/`), the page management passes (`src/PageManagement/`) and the graph extension that runs
them (`vsm::Extension` over a per-build `vsm::Build`, `include/ORGVirtualShadowMaps/VsmExtension.h`). The extension gathers every
writer's passes, CLod's shadow variant included: it is a plain `vsm::IWriter` whose raster is CLod's culling and raster
chain.

## Settings

The settings service is optional. The module declares its settings (`src/VsmSettings.cpp`, ids in `ORGVirtualShadowMaps/VsmSettingNames.h`), and
that declaration is the only place a default is written: a host without the service, or one that refuses a setting, gets the
declared default. Reading an id nobody declared is an error that names it.

## A light that turns

Pages are cached across frames, so they agree only if they were all rendered from one light direction. The setup pass
compares the direction of this frame's clipmap cameras with the one the cached pages were rendered from, and starts the cache
over when they differ by more than float noise. A host that builds its cameras from a turning light's true direction gets
correct shadows and renders every page again on every frame.

`ORGVirtualShadowMaps/VsmLightDirection.h` avoids that cost: `vsm::HoldShadowDirection` returns a direction that stays still until the light has
turned a step from it, then takes the light's true direction at that moment (a jump takes effect at once). The caller keeps
one `ShadowDirectionHold` per light and makes it new for another light and when the graph is made again.

- Build the light's clipmap cameras, and any culling or invalidation of your own for them, from the held direction. The module
  takes it from the cameras for marking, page rendering and the receiver (`VsmFrameInfo::directionalLightDirection`).
- Scale the whole clip ladder by `2^bias`, the bias being `ReadResolutionConfig(services).directionalLodBias`
  (never below 0; 3.2 with the default settings). Receivers read a clip only up to its half extent times `VsmClipReadReach(bias)`, about a
  ninth of it at the default. The setup pass uses the same function to find the clips that animate within `Frame::deformationShadowRadius`.
- Shade (N.L, the BRDF, the sky) and trace rays with the true direction.
- The step is the setting `clodDirectionalVirtualShadowLightStepDegrees`: 0.25 degrees by default, 0 to follow the light
  exactly, at most 10. BasicRenderer's `LightManager` is an example.

## Shaders

A host compiles the shaders at run time. `vsm_stage_module_shaders(<target> <dir>)` copies them into `<dir>` (the shaders,
`VSM/RootConstants/` and the OMS module ABI headers under `ORGModuleServices/Modules/`); a build registers `<dir>` as the
VSM's shader root, the `VsmShaders/` include prefix (`vsm::kShaderPrefix`), when the host passes it as
`BuildOptions::shaderDirectory`, and every include among them is spelled through it. The page management includes one host
file, `VsmHost/vsm_view.hlsli`, through the prefix the host registers for its implementation (`vsm::kHostShaderPrefix`): the host view interface, one accessor for the primary view's
linear depth (`VsmIn::View::PrimaryLinearDepth`, `ORGVirtualShadowMaps/VsmNames.h`). Everything else a frame needs reaches the VSM on the CPU
as a `vsm::Frame` (`ORGVirtualShadowMaps/VsmFrame.h`) the host carries in each frame's host data (`ORGModuleServices/Modules/HostFrame.h`),
and is written into `Vsm::Frame`.

## Building

As a subdirectory of a host that already has `OpenRenderGraph::OpenRenderGraph` and `ORGModuleServices::ORGModuleServices`, or on its own:

```powershell
cmake -S . -B build -DORG_MODULE_SERVICES_DIR=<ORGModuleServices> -DCMAKE_TOOLCHAIN_FILE=<vcpkg>/scripts/buildsystems/vcpkg.cmake
```

OpenRenderGraph, BasicRHI, BasicTelemetry and tree-sitter-hlsl are looked for beside ORGModuleServices. When they are elsewhere, name them with
`ORG_OPENRENDERGRAPH_DIR`, `ORG_BASICRHI_DIR`, `ORG_BASIC_TELEMETRY_DIR` and `ORG_MODULE_SERVICES_TREE_SITTER_HLSL_DIR`. These variables are the same
for every ORG module, and work in a host's build too. All of them are at `https://github.com/panthuncia/<name>`. Their packages, as vcpkg names them: spdlog,
flecs, boost-container-hash, directxmath, directx-headers, vulkan-headers (also with the Vulkan backend off), tracy, tbb and tree-sitter.

Targets: `VsmCore` (`ORGVirtualShadows::Core`). `ORGVSM_BUILD_TESTS` builds the test `VsmModuleBoundaryAudit`: on by default on its own, off in a
host.
