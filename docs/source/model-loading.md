# Model loading

How a model file becomes drawable geometry in the Vulkan engine: the one
loader, the material fields and the texture budget. The readers and the async
path have their own pages, linked below. The history is in `CHANGELOG.md` and git.

## One loader for every format

`GltfLoader` (`scene/GltfLoader.{ixx,cpp}`) loads `.gltf`, `.glb` and `.obj`
into one set of CPU-side arrays; the bridge picks OxidANT's glTF or OBJ reader
by the file's extension. It exposes:

- `parseCpu(path)` — reads and decodes the file into flat arrays
  (`vertices`, `indices`, per-triangle `materialIndex`, `materials`, plus a
  per-mesh `meshRanges` table, see below). Touches no Vulkan, so it can run
  on any thread.
- `uploadParsed()` — builds the Vulkan-side `Model` (buffers, textures, meshes)
  from the last `parseCpu` result. must run on the thread that owns the
  device.
- `adoptParsed(other&&)` — moves another loader's parse results in, so a
  device-owning loader uploads what a device-free worker produced without
  copying the (tens-of-MB) arrays.

`loadModel(path)`, the synchronous path, is `parseCpu` then `uploadParsed`
back-to-back on the calling (device-owning) thread.


- [Model formats](model-formats.md): the OBJ reader and the glTF parser.
- [Async model loading](async-model-loading.md): the parse/upload split and one file with many meshes.
- [Animation](animation.md): what a load keeps of a file with clips, and how a clip moves it.

## What downstream gets for free

Object identity is per mesh, not per model, so splitting a file into
meshes feeds the systems that were already mesh-aware:

- **Object descriptions** — `Scene::add_model` flattens one `ObjectDescription`
  per mesh; `objectIndex` is the flat mesh index (sum of prior models' mesh
  counts + local index), pushed per draw in the forward/deferred/shadow record
  loops.
- **Culling** — the record loops iterate meshes with per-mesh AABBs, so a
  multi-mesh model culls per mesh instead of all-or-nothing. A mesh with
  several places culls each place by itself ([below](#a-mesh-with-several-places)).
- **Acceleration structures** — one BLAS per model with one geometry per
  mesh, one more per run of places
  ([below](#a-mesh-with-several-places)), and one for the meshes a clip moves ([Animation](animation.md)). RT/PT kernels fetch the per-mesh
  material with `instanceCustomIndex (= the BLAS's first-mesh flat index) + gl_GeometryIndexEXT`
  (`GoldenRender.TracedSecondModelResolvesItsOwnMeshAndTextures`). An `addModel`
  or a finished load builds only the new model's BLAS: a BLAS stays while the
  scene holds the model object it was built from at its index (`BlasReuse.hpp`),
  so a reload rebuilds; every scene change builds the TLAS
  (`GoldenRender.AddedModelBuildsOnlyItsOwnBlas`). The TLAS is built with
  `eAllowUpdate`, so an editor move of model 0 rewrites its instances with
  `vkCmdUpdateBuffer` and updates it in place in the next frame's command
  buffer, as it does the punctual-light rows, without a device drain. The move
  restarts the path-traced mean itself, since no descriptor changes
  (`GoldenRender.PathTracingRestartsWhenATransformUpdatesTheTlasInTheFrame`). A
  move that changes the light count, reallocates the cubes or finds no TLAS
  takes the full refresh. It builds the TLAS again. It retires what it replaced,
  as a load does. It does not drain
  (`GoldenRender.PathTracingRebuildsAMissingTlasOnAMove`,
  `GoldenRender.ALightCountChangeOnAMoveRetiresInsteadOfDrainingInForward`).
- **No build waits for the GPU** — one command buffer records the new BLAS and
  the TLAS. A barrier after each BLAS build orders the TLAS build after it. The
  graphics queue runs it without a fence, so every later frame orders after it. A
  timeline semaphore tells when it is done. Then `ASManager::collect`, once a
  frame, frees its scratch, staging and command buffer and the models it read.
  The same submit writes the compacted BLAS sizes into a query pool. A later
  `collect` reads them without a wait. It copies each still BLAS compacted and updates
  the TLAS in place to point at the copies, in one submit. The originals go once
  that submit is done. A reload that drops a BLAS drops its pending compaction too
  (`Integration.ALoadOnARayTracingDeviceBuildsItsAccelerationStructuresWithoutACpuWait`,
  `Integration.ABlasBuildKeepsItsScratchUntilTheGpuIsDone`).

## A mesh with several places

A file can draw one mesh many times: several nodes name it, or a node carries `EXT_mesh_gpu_instancing`. The loader
keeps such a mesh once, with a list of *places*, one matrix each. `GltfLoadOptions::shareMeshes` asks for it and is on.
[Model formats](model-formats.md#the-gltf-parser) says which meshes qualify.

| Part | What a shared mesh has |
| --- | --- |
| Buffers | One vertex and one index buffer. Its vertices are in the mesh's own space |
| Places | `Model::instances`, and on the GPU one buffer of three rows (48 bytes) a place. `MeshRange::firstInstance` and `instanceCount` name a mesh's run. Its primitives share the run |
| Object description | One, so one flat mesh index |
| BLAS | One for the meshes of a run (`BlasParts.hpp`). The TLAS names it once per place, with `model * place` |
| Raster and shadow draws | One instanced draw per run of visible places. The push constant holds the address of the run's first place, and `mesh_instances.slang` reads the rows by `SV_VulkanInstanceID`. With [occlusion culling](occlusion-culling.md#the-draws) each place is a draw |

- Mirrored places come last in their run (`sortByWinding`, `Src/GraphicsEngineVulkan/scene/MeshInstances.hpp`), since a
  draw has one front face. A mesh with places of both kinds takes two draws. So does one whose places are at two
  [levels of detail](levels-of-detail.md). The traced modes need no split: Vulkan
  decides a triangle's facing in the mesh's own space.
- Culling tests the box around all places first, then each place's own. A hidden place ends the draw, and the next
  visible one starts another. The editor counts each place as a mesh, as it counted the copies.
- One draw per place is left where places need their own order or their own last matrix: glTF BLEND, sorted back to
  front, and the [motion picture](post-processing.md#temporal-anti-aliasing).
- Normals go through the inverse transpose and are normalized at each vertex, before they are interpolated. A
  stretched place shades as its copy would.
- A move of the model writes all its TLAS instances in the frame. More than 1024 take several `vkCmdUpdateBuffer`,
  which holds 64 KiB each. A pose moves no place, so it updates the TLAS and leaves the instances as they are.
- A mesh drawn once has no places. Its draw, its BLAS and its TLAS instance are what they were. Only the push constant
  is 12 bytes longer, and the vertex shader tests one flag.

`GoldenRender.MeshesSharedByTheirPlacesDrawAsTheirCopiesInEveryMode` compares OxidANT's `instanced_props.gltf` with a
copy of each mesh, in all four modes. The path tracer gets solid panes for it: which paths meet
[glass](path-tracing.md#glass) goes with the mesh's number, so a copy has other noise.
`GoldenRender.AMeshOfManyPlacesIsStoredBuiltAndDrawnOnce` counts the meshes, the BLAS, the TLAS instances and the draws
of 1089 cubes.

## Material fields and where they come from

`ObjMaterial` (`Src/shared/scene/ObjMaterial.hpp`) is the single struct both
loaders fill and every shader reads. OxidANT's `load_material`
(`third_party/OxidANT/crates/assets/src/gltf_loader.rs`), flattened by `flat.rs` and copied by
`toObjMaterial` (`GltfLoaderRust.cpp`), is the glTF mapping; OxidANT's `third_party/OxidANT/crates/assets/src/obj/flat.rs` and `third_party/OxidANT/crates/assets/src/obj/material.rs` are the `.mtl` mapping, which writes `roughness` itself.
A `—` means that format has no source for the field, so the struct keeps its
default (documented on the member in `ObjMaterial.hpp`). "Read by" names the
shading paths at a glance; the exact per-path expression, or "not read" and
why, is in
[`shader-sharing.md`'s "Which C++ shading path reads which `ObjMaterial`
field"](shader-sharing.md#which-c-shading-path-reads-which-objmaterial-field).

| Member | glTF source | `.mtl` source | Read by |
| --- | --- | --- | --- |
| `diffuse` | `pbrMetallicRoughness.baseColorFactor.rgb`; glTF's default `(1, 1, 1)` if the material has no `pbrMetallicRoughness` block, and for the no-material fallback (owner decision 2026-11-17) | `Kd`; white without it (owner 2026-11-19) | `rasterizer.slang`, `deferred.slang`, `raytrace.rchit.slang`, `path_tracing.slang` (untextured fallback / `base_color()` blend) |
| `emission` | `emissiveFactor`, scaled by `KHR_materials_emissive_strength` when present (`1.0` otherwise) | `Ke`; `(1, 1, 1)` for a `map_Ke` without any `Ke` | all four shading paths, via `Resources/ShadersSlang/common/emission.slang`'s `material_emission()` |
| `shininess` | — (pinned to `1.0`, the OBJ-only fallback `roughness_factor()` falls back to; glTF's `roughness_factor` is not read here) | — (pinned to `1.0`; the reader folds `Ns` into `roughness`) | `material_rules.slang`'s `roughness_factor()`, OBJ materials only |
| `dissolve` | `baseColorFactor.a` | `d` | `material_rules.slang`'s `material_masked_out()` and, for BLEND, `blend_coverage()` |
| `textureID` | dedup'd slot into `getTextures()` (`flat.rs`'s `Slots`, keyed on `(image sources, sampler settings, srgb)`) | dedup'd slot into `getTextures()` (`third_party/OxidANT/crates/assets/src/obj/flat.rs`'s `Slots`, keyed on `(canonical file, srgb)`); `-1` without `map_Kd` or with an unreadable file | all five entry points, via `texture_offset + material.textureID` (see below) |
| `sampler` (not an `ObjMaterial` field — tracked separately, index-parallel with `getTextures()`, via `GltfLoader::getTextureSamplerDescs()`) | `textures[].sampler`'s wrap modes and mag/min/mipmap filters, mapped to `GltfSamplerDesc` (`Src/GraphicsEngineVulkan/vulkan_base/SamplerBuilder.ixx`) | — (OBJ has no sampler concept; every OBJ texture keeps the repeat/linear/linear default) | `Model::addSampler`, when building the texture's `vk::Sampler` |
| `srgb` (not an `ObjMaterial` field — tracked separately, index-parallel with `getTextures()`, via `GltfLoader::getTextureSrgbFlags()`) | `true` for base-colour/emissive views, `false` for the normal and metallic-roughness views | `true` for `map_Kd`/`map_Ke`, `false` for `norm`/`map_Bump`/`map_d` | `Texture::createFromLevels`/`createFromFile`, selecting `eR8G8B8A8Srgb` vs. `eR8G8B8A8Unorm` |
| `alphaCutoff` | `material.alpha_cutoff` when `alphaMode == MASK`, else `-1` (never read then: `alphaMode` decides) | `0.5` with `map_d`, else `-1` | `material_rules.slang`'s `material_masked_out()` |
| `uv_transform_row0` / `uv_transform_row1` | `KHR_texture_transform`'s T\*R\*S rows on the base-colour texture (the extension is per-slot — see the normal/metallic-roughness/emissive row pairs below for the other three); identity rows if the extension is absent on this slot | — | `base_color.slang`'s `base_color_uv()` |
| `metallic` | `pbrMetallicRoughness.metallicFactor`, clamped `[0,1]`; glTF's default `1` without the block and for the no-material fallback | `Pm`, else `0` | `rasterizer.slang`/`raytrace.rchit.slang` (`f0`, `brdf_direct`), `deferred.slang` (G-buffer normal's `.a`), `path_tracing.slang` (`f0` and `brdf_direct`, for NEE and the sampled lobes) |
| `roughness` | `pbrMetallicRoughness.roughnessFactor`, clamped `[0,1]`; glTF's default `1` without the block and for the no-material fallback, so a glTF material never reaches the `-1` ("unauthored") sentinel | `Pr`; without it `Ns` through `sqrt(2/(Ns+2))`, clamped `[0.045, 1]`; without either `1` | `material_rules.slang`'s `roughness_factor()`, then `gltf_material.slang`'s `material_roughness()` |
| `emissiveTextureID` | dedup'd slot into `getTextures()` (same `Slots` key as `textureID` — an emissive view with the same image and sampler settings as the base-colour view lands on the same slot); `-1` if the material has no `emissiveTexture` | dedup'd slot (same `Slots` as `textureID`, sRGB); `-1` without `map_Ke` | all four shading paths, via `Resources/ShadersSlang/common/emission.slang`'s `material_emission()` |
| `normalTextureID` | dedup'd slot into `getTextures()` (same `Slots` key as `textureID`/`emissiveTextureID`); `-1` if the material has no `normalTexture` | dedup'd slot (same `Slots`, linear); `norm` preferred over `map_Bump`/`map_bump`/`bump`; `-1` without either | all four shading paths, via OxidANT's `third_party/OxidANT/shaders/common/gltf_material.slang` (`tangent_space_normal()`, `apply_normal_map()`), using `Vertex::tangent` for the TBN basis |
| `normalScale` | `normalTexture.scale`; `1.0` if the material has no `normalTexture` | the winning normal-directive's own `-bm` option (`norm`'s if present, else `map_Bump`/`map_bump`/`bump`'s); `1.0` if neither directive is present | `gltf_material.slang`'s `tangent_space_normal()` |
| `metallicRoughnessTextureID` | dedup'd slot into `getTextures()` (same `Slots` key as `textureID`/`emissiveTextureID`/`normalTextureID`), uploaded linear; `-1` if the material has no `pbrMetallicRoughness` block or no `metallicRoughnessTexture` | — | `material_rules.slang`'s `material_metallic_roughness()` in all four shading paths; `path_tracing.slang` uses the metallic (`.x`) half only, having no roughness term |
| `normal_uv_transform_row0` / `_row1` | `KHR_texture_transform`'s T\*R\*S rows on the `normalTexture`; identity rows if the extension is absent on this slot | — | the normal sample in all four shading paths, via `base_color.slang`'s `normal_uv()` |
| `metallic_roughness_uv_transform_row0` / `_row1` | `KHR_texture_transform`'s T\*R\*S rows on `pbrMetallicRoughness.metallicRoughnessTexture`; identity rows if the extension is absent on this slot | — | the metallic-roughness sample in all four shading paths, via `base_color.slang`'s `metallic_roughness_uv()` |
| `emissive_uv_transform_row0` / `_row1` | `KHR_texture_transform`'s T\*R\*S rows on `emissiveTexture`; identity rows if the extension is absent on this slot | — | the emissive sample in all four shading paths, via `base_color.slang`'s `emissive_uv()` |
| `unlit` | `1` if the material declares `KHR_materials_unlit`, else `0` | — (`.mtl` has no unlit concept) | all four shading paths return the base colour unshaded when set: `rasterizer.slang`/`raytrace.rchit.slang` return early, `deferred.slang` carries it as OxidANT's `gbuffer.slang` packs it, a metallic of -1, `path_tracing.slang` terminates the path at the hit |
| `alphaTextureID` | — (glTF carries opacity in `baseColorTexture.a`, not a separate texture slot) | dedup'd slot (same `Slots`, linear); `-1` without `map_d` | `rasterizer.slang`, `deferred.slang`, `shadow_map.slang`, `Resources/ShadersSlang/common/alpha_test.slang`, sampled `.r` at the base-colour UV and folded into the alpha `material_rules.slang`'s `material_masked_out()` tests |
| `uv1SlotMask` | bit per slot (0 base colour, 1 metallic-roughness, 2 normal, 3 emissive, 4 occlusion) whose `texCoord` is 1; `KHR_texture_transform`'s `texCoord` overrides the textureInfo's; TEXCOORD_2+ warns and stays on 0 | — (`0`: the OBJ reader copies UV0 into `texture_coords1`, so either set samples the same) | every texture sample, via `base_color.slang`'s `slot_uv()`; `map_d` follows the base-colour bit |
| `alphaMode` | `alphaMode`'s `alpha_mode.slang` code (`ALPHA_OPAQUE`, `ALPHA_MASK`, `ALPHA_BLEND`), across the bridge as `GltfMaterial::alpha_mode` | `ALPHA_MASK` with `map_d`; else `ALPHA_BLEND` when `d` is below 1 or `Tr` above 0; else `ALPHA_OPAQUE` | `material_rules.slang`'s `material_masked_out()` (MASK) and `blend_coverage()` (BLEND, the forward shader's output alpha), `shadow_map.slang`'s MASK guard, `alpha_test.slang`'s `alpha_lets_through()`, `BlasGeometryLimits.hpp`'s any-hit flag |
| `occlusionTextureID` | dedup'd slot into `getTextures()` (same `Slots` key, linear, so an ORM image shares the metallic-roughness slot); `-1` if the material has no `occlusionTexture` | — (`-1`: `.mtl` has no occlusion map) | `material_textures.slang`'s `resolved_occlusion()` in `rasterizer.slang`, `deferred.slang` (into the G-buffer's albedo alpha) and `raytrace.rchit.slang`; it scales the ambient term only |
| `occlusionStrength` | `occlusionTexture.strength`; `1.0` if the material has none | `1.0` | `resolved_occlusion()`, through OxidANT's `material_occlusion()`: `lerp(1, texel.r, strength)` |
| `occlusion_uv_transform_row0` / `_row1` | `KHR_texture_transform`'s T\*R\*S rows on `occlusionTexture`; identity rows if the extension is absent on this slot | identity | `base_color.slang`'s `occlusion_uv()` |
| `dielectric` | `KHR_materials_ior` and `KHR_materials_specular` in one, resolved in OxidANT: rgb the reflectance head on, a the one at grazing angles; `(0.04, 0.04, 0.04, 1)` without them | the default | all four shading paths, through OxidANT's `surface_reflectance()` |
| `lobes` | `KHR_materials_clearcoat`'s factor and roughness, then `KHR_materials_anisotropy`'s strength and rotation; all `0` without them. Their textures are not read, and OxidANT's loader warns | `0` | all four shading paths, through OxidANT's `material_layers()`; `hasLayers()` for the deferred path's second draw |
| `sheen` | `KHR_materials_sheen`'s colour, then its roughness; `0` without it. Its textures are not read, and OxidANT's loader warns | `0` | as `lobes` |
| `glass` | `KHR_materials_transmission`'s factor, `KHR_materials_ior`'s index and `KHR_materials_volume`'s thickness; a factor of `0` lets nothing through, and so has a BLEND material's. Textures as for `lobes` | `(0, 1.5, 0, 0)` | OxidANT's `lay_glass()` in all four shading paths; `isGlass()` for the meshes that raster draws over the picture behind them |
| `absorption` | what `KHR_materials_volume` takes from light a unit of its way, from its attenuation colour and distance | `0` | as `glass` |
| `film` | `KHR_materials_iridescence`'s factor, its film's index and its greatest thickness in nanometres; a factor of `0` is no film | `0` | OxidANT's `lay_film()`; `hasLayers()` |

## Textures, samplers and the slot budget

<!-- max-texture-count: 128 -->

Every texture from every loaded model lands in one flat global array, bound at
`TEXTURES_BINDING`/`SAMPLER_BINDING`. The shaders give it no length. `textureSlotsFor`
(`PhysicalDeviceChoices.hpp`) picks the length for the device, and the log names it:

| Device | Slots |
| --- | --- |
| Has `descriptorBindingPartiallyBound` | What its limits allow, less 64 for the other maps: at most 4096, at least 128. Unused slots stay unwritten |
| Lacks it | `MAX_TEXTURE_COUNT` of `shared_constants.slang`, 128. Unused slots repeat slot 0 |
| Cannot index an array, or lacks `runtimeDescriptorArray` | None: [one texture set per draw](shader-build-pipeline.md#one-texture-set-per-draw-for-the-raspberry-pi-5) |

`KATAGLYPHIS_TEXTURE_SLOTS=128` gives a large device the short array. The loader economises
against the budget:

- **glTF dedup by image, sampler settings and colour space** —
  OxidANT's `flat.rs` (`Slots`) keys each slot on the triple
  `(image, sampler settings, srgb)`, not the material
  or the texture slot (base-colour vs. emissive vs. normal). One
  decode+upload per triple, however many materials or texture slots reference
  it: a material whose base-colour and emissive views name the same PNG shares
  one slot (`textureID == emissiveTextureID`), and so do two equal sampler
  objects. Two textures that share an image but sample it differently, or need
  different colour spaces, still get
  distinct slots; collapsing them would make the second texture's wrap/filter
  settings unobservable, or upload one of the two through the wrong
  `VkFormat`. A base-colour/normal pair sharing one image therefore gets
  two slots, one uploaded sRGB (`Texture.cpp`'s `uploadRgba` picks
  `eR8G8B8A8Srgb`), the other UNORM (`eR8G8B8A8Unorm`): glTF normal maps are
  linear tangent-space data, not gamma-encoded colour.
- **OBJ dedup by file and colour space** — OxidANT's `third_party/OxidANT/crates/assets/src/obj/flat.rs` (`Slots`)
  keys on the resolved file's canonical path and the sRGB flag. Two
  materials naming one file through different `.mtl` spellings (`tex.png` vs
  `./tex.png`) share a slot, and a file used as colour and as a normal map
  gets two. A file that cannot be read gets no slot (-1).
- **A corrupt image gets no slot** — OxidANT drops a slot whose image does not
  decode and renumbers the materials' later ids (`flat::renumber_slots`;
  `GltfParseUnit.ACorruptImageGetsNoSlotAndLaterIdsAreRenumbered`).
- **A failed upload still occupies its slot** — when `Texture::createFromLevels`
  or its batch's submit fails, or stb read no image, `GltfLoader::uploadParsed`'s `addTextureOrDefault` call substitutes
  the default texture instead of skipping the slot. Every later
  `textureID` keeps its meaning.
- Sampler dedup by mip level and glTF sampler description:
  `Model::addSampler` (`Src/GraphicsEngineVulkan/scene/Model.cpp`) keys on a
  `SamplerKey{ mipLevel, GltfSamplerDesc }` via `findSampler`
  (`Src/GraphicsEngineVulkan/vulkan_base/SamplerBuilder.cpp`): N textures share one `vk::Sampler` only
  when both their mip count and their wrap/filter settings match.
- Flattening into the global array: `assignTextureOffsets`
  (`Src/GraphicsEngineVulkan/scene/ObjectDescription.ixx`) stamps each mesh's `texture_offset` with its
  model's running offset into the flattened array, advancing by that model's
  texture count once its meshes are done. `planFlattenedTextureSlots` (same
  module) is the mirror image that builds the array, in model order, capped at
  the device's slots. All five entry
  points (`rasterizer`, `deferred`, `shadow_map`, `path_tracing`,
  `raytrace.rchit`) compute and clamp `textureId` the same way,
  `int(obj.texture_offset) + clamp(textureID, 0, int(obj.last_texture))`. `last_texture` is the model's
  highest id that the array holds, so a model past the budget samples a wrong slot, never an
  unwritten one. The log warns. `AModelWithMoreTexturesThanTheFixedCountDrawsEachOfThem` draws 200.
- The Raspberry Pi 5 cannot index such an array and has none. Each mesh brings
  its own textures there. The budget does not apply. See
  [its section](shader-build-pipeline.md#one-texture-set-per-draw-for-the-raspberry-pi-5).

Both readers fill `Vertex::texture_coords1`, the second UV set (vertex
attribute location 5): the glTF loader reads `TEXCOORD_1` and copies
TEXCOORD_0 where a primitive has none;
the OBJ reader always copies. When a glTF primitive has no `TANGENT`,
the loader builds the frame from the UV set its normal texture samples.

Both readers also emit per-vertex colours (glTF `COLOR_0`; OBJ `v x y z r g b`)
and fill missing normals, differently. The glTF reader gives a primitive
without a `NORMAL` accessor one vertex per triangle corner with its face's
normal. The OBJ reader never shares a corner without a `vn` between faces, so
each such corner takes its own face's flat normal (a file with `vn` on only
some faces keeps those).

## `map_Kd` texture path resolution

OxidANT's OBJ reader resolves every texture an `.mtl` names this way, for both
renderers:

Normalise `\` to `/` in the `map_Kd` value; resolve the result relative to
the directory containing the `.mtl` (tinyobjloader's rule, and the format's);
if that file does not exist, retry under a `textures/` subdirectory of the
same directory; if that misses too, or either path leaves the OBJ's folder,
warn and draw the material untextured (slot -1).

- The `\`-to-`/` normalisation deliberately deviates from "as written in the
  `.mtl`": a Windows-authored relative path (`textures\wood.png`) must still
  resolve on a platform where `\` is just another filename character.
- Relative to the `.mtl` first is what the OBJ/MTL format specifies. The
  `textures/` retry exists because every textured OBJ in `Resources/Models`
  (`VikingRoom`, and the AssetANT scenes `crytek-sponza`, `Pillum` and
  `Sulo`/`WolfStahl`) keeps its textures in a `textures/` sibling directory and
  names them by bare filename, not by the format's convention.
- Every path, the `mtllib` names included, is confined like a glTF's
  (`files::confined_path`, owner 2026-11-24): no drive or scheme, no root,
  no UNC name, no `..` out of the OBJ's folder, regular files only.
- A path that resolves to neither candidate leaves the material untextured
  instead of failing the whole load, with a warning naming the file: the only
  signal a wrong or missing texture leaves.

Where: `obj::texture_source` (`third_party/OxidANT/crates/assets/src/obj/paths.rs` in OxidANT),
which the engine's flat model, the in-memory GLB and `obj2gltf`'s
`convert_file` all call. `convert_file` emits the path relative to the OBJ's
folder as the glTF `uri` and copies the texture to the same place beside the
glTF, never outside its folder.

## Invariants worth preserving

- `parseCpu` leaves the flat `getVertices()`/`getIndices()`/
  `getMaterialIndices()`/`getMaterials()` exactly as before the split: the CPU
  parse tests key on them, and both upload paths read from them.
- Every `MeshRange` must tile the flat arrays contiguously (no gap/overlap),
  and every index in a range must stay inside that range's own vertex block, or
  the `-vertexBase` re-base (`rebaseIndices`) corrupts the mesh. The
  `ObjParseUnit.EachUsemtlRunIsOneMeshRange`/`MultiPrimitive…RecordsPerPrimitiveMeshRanges` parse tests
  assert this at parse level, and `Test/commit/VulkanEngine/meshRangeSliceSuite.cpp`
  unit-tests `rebaseIndices` and `meshRangeFits` directly.
- A model has one material buffer (`Model::setMaterials`), and every mesh's `material_address` is its start. A mesh's
  `materialIndex` holds the file's own numbers.
