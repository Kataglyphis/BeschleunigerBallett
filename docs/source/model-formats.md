# Model formats: the OBJ and glTF readers

What each reader in OxidANT's bridge turns into the arrays [`GltfLoader`](model-loading.md) hands on. The loader picks the reader by the file's extension.

## The OBJ reader

An `.obj` goes through the same bridge call to OxidANT's OBJ reader
(`kataglyphis_assets::obj::load_obj_flat`), the one the WebGPU renderer opens
OBJ through too. It is tolerant like tinyobjloader, which it replaced. A malformed or unsupported line is skipped and logged. A number
that does not parse or is not finite reads 0. Relative indices resolve. A face over 2048 corners is skipped, and only a file without a drawable face fails.
Polygons split as tinyobjloader split them (a quad along its shorter diagonal,
larger ones through its ear clipper). Each `usemtl` run is one `MeshRange`. A run ends where its `o`/`g` group or its material does, so
Sponza draws 385 meshes (`ObjLoader` drew 373, one per group). The `.mtl`
files and textures are confined to the OBJ's folder like a glTF's buffers and
images. Textures arrive decoded, as glTF's do (below). A
file that cannot be read or lies outside the folder leaves its slot at -1. Tangents are
the glTF path's, generated from UV0 per run. The material rules are the
owner's. `d` below 1 or `Tr` above 0 is BLEND. A `map_Ke`
without any `Ke` glows at factor 1 (an authored `Ke 0 0 0` stays dark). No `Kd` is white, no `Pr` and no `Ns` is roughness 1, `map_d` is its own linear
mask slot cut at 0.5.
`ObjLoaderDiff` compared tinyobjloader's `ObjLoader` with the bridged reader
on every fixture and fetched OBJ scene before the switch.

## The glTF parser

`GltfLoader::parseCpu` is OxidANT's loader, the one the WebGPU renderer uses,
called over the cxx bridge (`load_gltf_flat` in `third_party/OxidANT/crates/cxx_bridge/src/gltf.rs`,
flattened by `third_party/OxidANT/crates/assets/src/flat.rs`). `GltfLoaderRust.cpp` keeps the
returned `GltfModel` alive through an untyped `std::shared_ptr` and views its
vertices, indices, material ids and texture chains in place (`std::span` over
`data()`/`size()`; `GltfVertex` and `Vertex` agree field by field). Nothing is copied before the staging buffer, which for `Colosseum-gltf` was about 0.5 GB
held twice at the parse's peak. Copies of a loader share the parse. It bakes the default morph pose (the node's
`weights`, else the mesh's) and world space. It reverses a mirrored node's winding,
gives a primitive without `NORMAL` one vertex per corner with its face's
normal, keeps only the vertices a primitive's indices use. It hands textures
over decoded, deduped on `(image sources, sampler settings, srgb)`.

**`EXT_` and `KHR_meshopt_compression` views are decoded before an accessor reads
them** (`third_party/OxidANT/crates/assets/src/meshopt.rs`): gltfpack's `-c`, `-cc` and
`-cz` output loads, in both renderers. Each compressed bufferView's stream is
decoded in safe Rust (`meshopt_codec.rs`: the attribute codec's versions 0 and 1,
the triangle and index codecs, the octahedral, quaternion, exponential and colour
filters, as meshoptimizer's scalar decoder does). It decodes in place into the parent view's range, whether that is its fallback buffer (never read), a URI-less placeholder or a buffer with data.
A view that breaks the extension's layout rules, a stream that ends early or runs
on, and a placeholder declaring more than its views decode (each rounded up to 16
bytes) fail the load. One file's views decode to at most 1 GiB. A view is held to the extension it names. EXT allows the attribute codec's version 0 and no colour filter. KHR allows attribute versions 0 and 1 and the index codecs' version 1
only, and a view under both is refused.

**A mesh used more than once arrives once, with its places**
([what the engine does with them](model-loading.md#a-mesh-with-several-places)). Its uses are the nodes that name it and
the instances of `EXT_mesh_gpu_instancing`, each at the node's world transform times the instance's. Their matrices
arrive as `GltfModel::instances`. The vertices then stay in the mesh's space, and no winding is reversed: the engine
reads the matrix's sign. These meshes are copied to each use as before:

- one used once;
- one a clip moves, or one with a skin;
- one with a place that is singular or not finite.

The ranges arrive in this order: the still meshes used once, the shared ones, then those a clip moves. The option is
`share_meshes`, off in the bridge and on in the engine. The WebGPU renderer reads the extension too and keeps one copy
per instance.

**Textures are decoded in Rust, on every core of the parse thread**.
Each slot is a mip chain, level 0 first and packed back to back (`levels.rs`'s
`TextureChain`, tagged with its `ChainFormat`), which `Texture::createFromLevels`
uploads without a blit. PNG, JPEG, BMP, TGA, GIF, PNM, Radiance HDR and WebP (lossy or
lossless) decode through the image crate (`image_decode.rs`, channels expanded and HDR gamma-encoded
as stb's `STBI_rgb_alpha` does) to a full RGBA8 chain down to 1x1. It is box-filtered with
the WebGPU renderer's filter (sRGB averaged in linear space). A `KHR_texture_basisu`
KTX2 is preferred over the core `source`, then an `EXT_texture_webp` image. One that
does not decode falls back to the next, the core `source` last. **A KTX2 arrives as the
blocks the device samples**. `VulkanDevice` enables `textureCompressionBC`, `ETC2` and
`ASTC_LDR` where offered. It counts a family (`BlockSupport`, `Src/GraphicsEngineVulkan/scene/TextureFit.hpp`)
when every one of its formats, in both colour spaces, samples, filters linearly and
takes a copy with optimal tiling. The renderer hands that and `maxImageDimension2D`
to the scene before its first load, and the options carry them to the bridge. A Basis
payload is transcoded once to BC7, else ETC2, else ASTC 4x4. A BCn KTX2 is kept as stored. Both happen when the base is whole 4x4 blocks and a level of whole blocks fits the side. The chain
keeps the file's levels, and a colour slot samples the sRGB format (BC5 has none).
Otherwise the payload's own levels are transcoded straight to RGBA8 or decoded (a Basis base of partial blocks included). A chain shorter than full is completed by
halving its last level, as glTF asks of a texture a mipmapping sampler reads. A
decoded BC5 reads linear in a colour slot too, as its blocks do (`levels::reads_srgb`
labels the slot). The WebGPU renderer builds the same chain in the same colour space
for its adapter (a unit test compares the two for every KTX2 fixture). A stored ETC2 or ASTC KTX2
loads too. ETC2 RGBA8 and ASTC 4x4 keep their blocks where the device samples them.
Elsewhere they decode to RGBA8, as ETC2 RGB8, RGB8A1 and the other ASTC footprints
always do. The core `source` is the fallback whenever the KTX2 fails. An animated WebP,
which `EXT_texture_webp` asks not to be, decodes to its first frame on a transparent
canvas, as a browser's `createImageBitmap` takes it, and logs a warning. PSD and PIC arrive
as the file's bytes, which `parseCpu` decodes with stb on its own thread into the same RGBA8
chain (`decodeStbTextures`, `halveRgba8`'s box filter), so `uploadParsed` decodes nothing. Bytes
stb cannot read keep `levelCount` 0 and get the default texture. An image over 16384x16384
pixels (`MAX_PIXELS`, read from its header, PSD and PIC included) or in no format either reader knows gets no slot. The materials' ids are renumbered. Decodes in
flight share a 1 GiB budget, and one image under two samplers is decoded once. A
level over `maxImageDimension2D` is skipped (a block chain starts at whole blocks). A chain none of whose levels fits gets the default texture, as does a block format the
device does not sample. `Colosseum-gltf`'s 69 PNG and JPEG images make 760 MB of RGBA8
chains, held until `uploadParsed` has staged them. The decode runs after the scene walk
with the document's buffers already dropped, so `load_flat` peaks at 1.28-1.30 GiB
resident there (745 MiB when it handed over the encoded files). The same images as
UASTC KTX2, AssetANT's `Colosseum-ktx2`, make 190 MB of BC7 chains on a BC device
instead of 760 MB of RGBA8. `load_flat` peaks at 706-714 MiB instead of 1349-1375 MiB,
and the textures take 190 MiB of device memory instead of 760 MiB. The document, its buffers and
its images must be regular files, the buffers and images inside the document's
directory.

A MASK material's base colour keeps its cover in the distance. Averaging thins out leaves and fences, so the alpha of each
smaller level is scaled until as much of it passes the cut as of level 0. An OBJ's `map_d` gets the same. Block-compressed
levels that a file brings along stay as they are.

What a load asks beyond the file is a `GltfLoadOptions` (`mikktspaceTangents`,
`shareMeshes`, `levelChains` for the [levels of detail](levels-of-detail.md) and the device's `blocks`), which `parseCpu`, `loadModel`, `AsyncModelParse::start`
and `Scene` hand to `load_gltf_flat_with`. The bridge's zero for each field is its
default, RGBA8 for every texture; the engine sets `shareMeshes`. The
loader reads no environment: `App::run` turns `KATAGLYPHIS_MIKKTSPACE_TANGENTS`
into the options once, through `gltfLoadOptionsFromEnvironment` (any non-empty
value; empty counts as unset, as in OxidANT's viewer), and tests ask through the
options. The fixtures both renderers load are OxidANT's
`crates/assets/tests/assets`; `GltfFixtureRoundTrip.*` checks each one's
mapping into `Vertex`, `MeshRange` and `ObjMaterial`. What the parser decides
(slots, material defaults, the scene walk) is tested in OxidANT's
`third_party/OxidANT/crates/assets/tests/flat.rs`; `GltfParseUnit.*` keeps what the C++ side decides.

An error, or a panic in any build, comes back as a failed parse, never an exception or an abort. Every bridged call runs inside OxidANT's `guarded()`.
The non-Debug builds link the bridge with OxidANT's `bridge` cargo profile
(`Src/CMakeLists.txt`), release with `panic = "unwind"`, since the release
profile's abort let a loader panic end the engine. The path crosses as UTF-8
(`Shared::utf8PathBytes`): a Windows `std::string` is ANSI, which the bridge
rejects. The loader's warnings come back as values too: right after the call,
on the thread that made it (the parse worker), `logOxidantRecords` drains
OxidANT's `take_log_records()` into spdlog.

It walks a single scene, not every node in the document: the default scene if
the document names one, else the first of `scenes` (`walk_nodes` in
`third_party/OxidANT/crates/assets/src/gltf_loader.rs`). Only nodes reachable from that scene's
roots are loaded. A document with no `scenes` array at all falls back to every
node, with a warning, since that is the only geometry available.

The engine once had its own cgltf parser beside this one. A
field-by-field comparison of the two on every fixture and fetched scene found
three defects in each before the Rust loader became the only one (owner
decision).
`BM_GltfLoaderParseCpu_*` times the whole parse. On `linux-profile-clang`,
8-core aarch64 WSL, `Colosseum-gltf` (206 MB of buffers) took 394 ms against
cgltf's 481 ms. That row skips unless `KATAGLYPHIS_FETCH_ALL_ASSETS` fetched
the scene.

The same walk reads each visited node's `KHR_lights_punctual` light, mesh or no mesh, posed by the
node's world transform (the Rust loader's `read_light`). The lights ride
on the `Model`, so `adoptParsed` moves them with the geometry, and the renderer places them by the
model's matrix when it packs the punctual-light buffer.

The first directional light is the Sun instead, both renderers' rule (OxidANT's `CpuScene::take_sun`). It leaves the lights, rides on the `Model` as `getSun()`, and the load's `RendererFeedback::publishedSun`
hands its direction and colour to the editor's Sun in `applyRendererFeedback`. The radiance stays the
editor's, since glTF gives lux. A direction its node scales to nothing is no Sun and no light either.
