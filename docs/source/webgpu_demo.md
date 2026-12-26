# The WebGPU demo

The renderer's Rust sibling runs in your browser, with the same editor as on the desktop: raster, ray and path
tracing, compiled to WebAssembly.

[![The demo's editor in a browser, path tracing the Colosseum](../../images/webgpu-editor.webp)](https://beschleunigerballette.jonasheinle.de/webgpu-demo/?scene=Colosseum)

It opens with the Colosseum, a download of 25 MB. The
[small start scene](https://beschleunigerballette.jonasheinle.de/webgpu-demo/) is there at once.

You need a browser with WebGPU: Chrome or Edge 113, Firefox 141, Safari 26, or anything newer.

- Open your own self-contained `.glb` or `.gltf` from the bar, or drop it on the page.
- On a phone the editor folds into one menu. One finger orbits, two pinch and pan.
- The page installs as an app. Once opened it starts without a network, with each scene it has loaded.

## About

- The code is the `kataglyphis_webgpu_renderer` crate, `third_party/OxidANT/crates/webgpu_renderer`, which also runs
  natively on Vulkan, DirectX 12 and Metal.
- **Features shipped**: well past the original milestones. The authoritative per-feature status (IBL,
  skybox, animation/skinning/morph targets, egui overlay, bloom, SSAO, auto-exposure, LOD, GPU
  occlusion culling, and more) is `webgpu-renderer-roadmap.md` in the renderer's own repository,
  under `third_party/OxidANT/crates/webgpu_renderer/docs/`.
- **Rebuild the demo**: `scripts/linux/docs-build-web.sh` runs OxidANT's
  `third_party/OxidANT/scripts/linux/webgpu-demo-site.sh`. It builds and fetches the whole site into the ignored
  `docs/source/_webgpu_demo/` before Sphinx runs. The published demo is therefore the pinned renderer's, and OxidANT's
  browser check opens the same site. When a part cannot be built or fetched, or the module is over that script's size
  limit, the docs publish without the demo and the run ends red.
- **The sky**: the skybox's six faces and notices sit in `webgpu-demo/kloofendal_43d_clear_puresky/`,
  which the demo fetches and draws (`demo_view().skybox`).
- **The Colosseum** is AssetANT's `Colosseum-web` release. OxidANT's
  `third_party/OxidANT/resources/scenes/scenes.lock` pins it and the sky. `Colosseum-web.glb` sits beside the demo's
  page, where the picker loads it from. Its meshes are compressed by gltfpack (`EXT_meshopt_compression`). It has 26.9 MB
  in v3, against 61.2 in v1. Colosseum by [Sulo456](https://github.com/Sulo456), CC BY 4.0, converted to glTF by
  AssetANT; its `ATTRIBUTION.txt` and `LICENSES/` sit in `webgpu-demo/Colosseum-web/`.
- **Offline**: OxidANT's `third_party/OxidANT/scripts/linux/webgpu-demo-stage.sh` stages the page, `manifest.json`, the icons
  (OxidANT's logo) and `sw.js`, stamped with one content hash of the build. The worker precaches the page, the
  module and the wasm under that hash and the sky, and caches `Colosseum-web.glb` when it loads. The hash covers
  the scene, the sky and the notices too, so a new build or a new scene is a new `sw.js`, which replaces the old
  cache.
- **Fonts**: the editor embeds Dear ImGui's Roboto Medium (Apache-2.0) and Cousine (OFL-1.1), and
  two symbol subsets of egui's emoji fonts for its debug windows: Noto Emoji (OFL-1.1) and
  emoji-icon-font (MIT). Their notice, which carries the MIT text, and the other texts sit in
  `webgpu-demo/fonts/`.
- **Crates**: the wasm is the renderer's crate graph for `wasm32-unknown-unknown`. The hub's
  `stage-cargo-licenses.py` stages each crate's original texts, reviewed by OxidANT's
  `third_party/OxidANT/packaging/cargo-license-policy.json`, into `webgpu-demo/licenses/cargo/` with a `manifest.json`;
  a crate the policy has not reviewed stops the stager, and the docs then publish without the demo.
