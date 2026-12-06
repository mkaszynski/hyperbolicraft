# Hyperbolicraft

Hyperbolicraft is a block-building sandbox with a hyperbolic floor. Explore forests, dig for ore, craft tools, and build on a surface where **five square blocks meet at every corner**. Above and below the floor, blocks stack in ordinary vertical layers.

**[Play Hyperbolicraft](https://mkaszynski.github.io/hyperbolicraft/)**

![Ground-level view of Hyperbolicraft's forest with a jungle log under the crosshair and the hotbar along the bottom](docs/images/forest.png)

## Start playing

Open the game link and select **Play**. Use a WebGL 2 browser on a computer, phone, or tablet. A browser reload starts a fresh world. The native edition saves locally.

1. Aim the crosshair at a tree trunk and hold **Mine** until the log appears in your hotbar.
2. Open your inventory with **E** or **INV**. Move the log into any square of the 2×2 hand-crafting grid.
3. Take the four planks from the output slot and move them into your hotbar.
4. Close inventory, select the planks, and aim at the side or top of another block. Use **Place** to build against that face.

![Hand-crafting panel with an oak log stack in the 2×2 grid and four oak planks ready in the output slot](docs/images/hand-crafting.png)

## Controls

### Keyboard and mouse

| Input | Action |
| --- | --- |
| **W A S D** | Move |
| Mouse | Look |
| **Space** | Jump or swim up |
| **Shift** | Sneak, lower your viewpoint, and stay on ledges |
| **R** | Sprint |
| Hold left mouse button | Mine the targeted block |
| Right mouse button | Place a block or use a crafting table or furnace |
| **1–9** or scroll wheel | Select a hotbar slot |
| **E** or **T** | Open or close inventory |
| Left click in inventory | Move a stack |
| Right click in inventory | Split a stack or place one item |
| **Esc** | Close inventory or pause |
| **F1** / **F3** | Toggle the controls or diagnostics |

Click back into the game to resume browser play. In the native edition, press **Esc** to pause and **Q** to save and quit.

### Touchscreen

<img src="docs/images/touch-controls.png" width="320" alt="Portrait browser play showing the move and look joysticks, Run, Mine, Place, Jump, Sneak, Inventory and Pause buttons">

| Control | Action |
| --- | --- |
| Left and right joysticks | Move and look. Both work at the same time |
| **RUN** | Hold to sprint |
| Pickaxe and outlined block | Hold to mine, or tap to place a block or use a station |
| Up and down arrows | Hold or tap to jump, or hold to sneak |
| **INV** and **Q** | Open inventory, or pause and resume |
| Hotbar | Tap a slot to select it |
| Inventory slots | Tap to pick up or drop a stack. Drag between slots to move it. Double-tap to split or place one item |

The interface switches to the last input you used. Portrait and landscape both support touch controls.

## What makes the world hyperbolic?

Looking at the floor from above, every block footprint is a square with four 72° corners. Five of those corners fill 360° at a vertex. The resulting tiling is written **{4,5}**. The world uses that tiling in both horizontal directions and repeats it at each height.

![Diagram comparing five hyperbolic squares with 72-degree corners to four ordinary squares with 90-degree corners](docs/images/five-squares.png)

The diagram shows a finite part of the floor in the Poincaré disk. The tiles all have the same intrinsic size. Projected tiles shrink toward the disk's boundary as the represented distance grows. In the game, distant terrain fades into fog and the camera keeps nearby block shapes readable as you look around.

The ground starts at a constant height. Oaks, pines, and jungle trees grow above it. Stone and ore run underneath, so you can dig your own shafts and tunnels.

## Crafting and building

Hand crafting uses the 2×2 grid. Place a crafting table and use it to open the 3×3 grid. Place and use a furnace to smelt ore.

| Recipe | Ingredients |
| --- | --- |
| 4 planks | One log |
| 4 sticks | Two planks in a vertical column |
| Crafting table | Four planks in a 2×2 square |
| Pickaxe | Three matching head materials across the top row, with sticks in the two slots below the middle |
| Furnace | Eight stone around the empty center of a 3×3 grid |
| Metal bar | One ore and one coal in a furnace |

## Run the native edition

On NixOS, run from a checkout with `nix run .`, or install the command and desktop launcher with `nix profile add .`. The package supplies the font and runtime libraries.

For a source build, enter `nix-shell` on NixOS. On Debian or Ubuntu, install CMake, a C++20 compiler, pkg-config, SDL2, SDL2_ttf, GMP, OpenGL development headers, libpng, Fontconfig, and DejaVu Sans. The native workflow lists the apt packages. [Native CI setup](.github/workflows/ci.yml)

```sh
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release
cmake --build build-release --parallel
ctest --test-dir build-release --output-on-failure
./build-release/hyperbolicraft
```

The default save is `hyperbolicraft/worlds/main.hcraft` under your XDG data directory, usually `~/.local/share`. A legacy `worlds/main.hcraft` in the current directory takes precedence. Native play autosaves every 20 seconds and saves on exit. Start a separate world with `./build-release/hyperbolicraft --seed 42 --world worlds/42.hcraft`. An existing save keeps its original seed. Older worlds adopt the flat base terrain and keep their blocks and inventory. The game lifts a buried player to clear ground in the same column.

<details>
<summary>Build the browser edition and run validation</summary>

Install Emscripten 4.0.12, CMake, Ninja, Node.js, Boost headers, Fontconfig, and DejaVu Sans. Ubuntu provides the headers and font in `libboost-dev` and `fonts-dejavu-core`. Set `HC_BOOST_INCLUDE` to the directory containing `boost/` or `HC_WEB_FONT` to the path of `DejaVuSans.ttf` if you keep them elsewhere.

```sh
./web/build.sh
python3 -m http.server --bind 127.0.0.1 --directory build-wasm/site 8000
```

Open `http://127.0.0.1:8000/`. The build runs the common C++ tests in Node. The Pages workflow builds from `main` and serves the matching JavaScript, WebAssembly, and assets from a commit-stamped release directory.

```sh
npm --prefix web ci
web/node_modules/.bin/playwright-core install chromium
node web/smoke.mjs build-wasm/site
./scripts/smoke-headless.sh ./build-release/hyperbolicraft screenshots/validation
```

The browser check exercises keyboard, mouse, and emulated touch input. The native check uses Xvfb and Mesa to render offscreen and test camera movement, streaming, crafting, mining, placement, and save/reload.

</details>

<details>
<summary>How the world is built</summary>

Native and browser editions share the C++ game loop, rules, terrain, camera, renderer, and HUD. The browser uses Boost for exact integer arithmetic and native uses GMP. The tests check both against the same seeded terrain fingerprint.

Each tile has six arbitrary-precision integer coordinates in the quadratic field generated by the golden ratio. Face crossings are exact reflections. The same tile has the same address even when you reach it by another route. Movement and rendering use local Lorentz frames to keep high precision far from spawn.

Each tile chooses a parent toward the origin with an exact distance comparison and an address-based tie-break. Every three parent levels, a landmark groups columns within two parent edges. A landmark combined with a signed 16-layer slab identifies one chunk. The game generates columns on demand, evicts cold chunks, and keeps block edits separately.

The camera prepares nearby meshes first and extends its view toward ten horizontal face crossings. It limits per-frame mesh work, reuses cached meshes, and blends the prepared horizon into fog. Press **F3** to see the active view distance. Projection, outlines, and the targeting ray use the same camera model. The horizontal scale is `2/(1 + cosh r)` at hyperbolic radius `r`. The camera uses that scale for vertical spans around a plane just below eye level. [Hyperbolic geometry notes](https://math.uchicago.edu/~dannyc/books/3manifolds/3_manifolds_chapter_2.pdf#page=7) · [Tree structures for hyperbolic tessellations](https://arxiv.org/abs/2111.12040)

</details>

## Credits

The touch layout and gestures are adapted from Hypercraft. The block and tool textures come from Proj4D and its Hypercraft asset snapshot. The browser ships DejaVu Sans with its font notice. [Texture license](assets/LICENSE) · [Font license](web/DejaVu-LICENSE)
