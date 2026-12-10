# WebGPU Demo (Rust, in your browser)

The Rust `kataglyphis_webgpu_renderer` crate (`third_party/OxidANT/crates/webgpu_renderer`)
compiled to WebAssembly on the WebGPU API: the same renderer and editor that run natively on
Vulkan/DX12/Metal. It starts on an embedded cube; the scene picker switches to the other embedded
showcase scenes or fetches the Colosseum (25 MB), and a self-contained `.glb` dropped on the page
loads too. On a phone the editor folds into one menu and opens its docks over the scene; one finger
orbits, two pinch and pan. The full page installs as an app (its manifest and service worker), and
once opened it starts offline, with each scene it has loaded.

Requires a WebGPU-capable browser (Chrome/Edge 113+, Firefox 141+).

<a class="sd-btn sd-btn-primary" href="webgpu-demo/index.html" target="_blank" rel="noopener">
Open the demo full-page ↗
</a>

```{raw} html
<iframe
  src="webgpu-demo/index.html"
  title="Kataglyphis WebGPU glTF demo"
  style="width: 100%; aspect-ratio: 16 / 10; border: 1px solid #444; border-radius: 8px; margin-top: 1rem;"
  allow="fullscreen"
  loading="lazy"></iframe>
```

## About

- **Features shipped**: well past the original milestones. The authoritative per-feature status (IBL,
  skybox, animation/skinning/morph targets, egui overlay, bloom, SSAO, auto-exposure, LOD, GPU
  occlusion culling, and more) is `webgpu-renderer-roadmap.md` in the renderer's own repository,
  under `third_party/OxidANT/crates/webgpu_renderer/docs/`.
- **Rebuild the demo**: `scripts/linux/docs-build-web.sh` compiles `kataglyphis_webgpu_renderer`
  to wasm32, runs `wasm-bindgen` and writes the demo into the ignored `docs/source/_webgpu_demo/` before
  Sphinx runs. CI's docs build runs it, so the published demo tracks the current renderer. Without
  `wasm-bindgen` the docs publish without the demo (a warning in CI); without a `wasm-bindgen` version in
  OxidANT's `Cargo.lock` the script stops.
- **The sky**: the build copies the skybox's six faces and notices to `webgpu-demo/kloofendal_43d_clear_puresky/`,
  which the demo fetches and draws (`demo_view().skybox`); without them it keeps its procedural sky.
- **The Colosseum** is AssetANT's `Colosseum-web` release, pinned in `Resources/assets.lock`. The
  docs build fetches it with the hub's fetcher and puts `Colosseum-web.glb` beside the demo's page,
  where the picker loads it from; without the archive the demo publishes without it, with a
  warning. Since v2 its meshes are compressed by gltfpack (`EXT_meshopt_compression`), 25.1 MB
  against v1's 61.2. Colosseum by [Sulo456](https://github.com/Sulo456), CC BY 4.0, converted to glTF by
  AssetANT; its `ATTRIBUTION.txt` and `LICENSES/` sit in `webgpu-demo/Colosseum-web/`.
- **Offline**: OxidANT's `third_party/OxidANT/scripts/linux/webgpu-demo-stage.sh` stages the page, `manifest.json`, the icons
  (OxidANT's logo) and `sw.js`, stamped with one content hash of the build. The worker precaches the page, the
  module and the wasm under that hash and the sky, and caches `Colosseum-web.glb` when it loads. The hash covers
  the scene, the sky and the notices too, which `docs-build-web.sh` stages first, so a new build or a new scene is a
  new `sw.js`, which replaces the old cache.
- **Fonts**: the editor embeds Dear ImGui's Roboto Medium (Apache-2.0) and Cousine (OFL-1.1), and
  two symbol subsets of egui's emoji fonts for its debug windows: Noto Emoji (OFL-1.1) and
  emoji-icon-font (MIT). Their notice, which carries the MIT text, and the other texts sit in
  `webgpu-demo/fonts/`.
- **Crates**: the wasm is the renderer's crate graph for `wasm32-unknown-unknown`. The hub's
  `stage-cargo-licenses.py` stages each crate's original texts, reviewed by OxidANT's
  `third_party/OxidANT/packaging/cargo-license-policy.json`, into `webgpu-demo/licenses/cargo/` with a `manifest.json`;
  a crate the policy has not reviewed stops the stager, and the docs then publish without the demo.
