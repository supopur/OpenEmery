# `.vsf` — Vision Shader Library

Plain-text shader and effect library used by Trinigy Vision Engine 4.7.28.
Neither file uses the `0x1337C0D3` compressed container.

## File counts

| Corpus | Count | Files |
|---|---|---|
| Base game (`Data/`) | 2 | `Data/shader.vsf` (`301,567` B, `197` `SHADER`, `101` `EFFECT`), `Data/basedata/dynlight.vsf` (`141,538` B, `30` `SHADER`, `72` `EFFECT`) |
| BFERF v1.0.2 | 0 | — |
| Královské Hradiště | 0 | — |

`Maps/empty.v3d` explicitly declares `FXLIB, shader.vsf`. `dynlight.vsf` is
tagged `// vShadertool V.2.03.000 Build 0` and provides Vision's dynamic point
and spot lighting effects.

## Overall structure

A `.vsf` file is ASCII/Latin-1 text (CRLF line endings) with C++-style `//` and
`/* ... */` comments, structured into four top-level constructs (**confirmed**
across both `.vsf` files):

1. **Header declarations** (`key = value;`):
   - `FILEVERSION = 1.5.0.0;` (`1.2.0.0` in `dynlight.vsf`)
   - `LIBVERSION = 0.0.0.0;` (`2.3.0.2` in `dynlight.vsf`)
   - `PLATFORM = opengl;` (present in `shader.vsf`; omitted in `dynlight.vsf`)
2. **`CONSTANTS { ... }`** block:
   - Defines global constant register vectors, e.g. `c[64] = 1.0,-1.0,0.5,-0.5;`
     and `c[71] = 1.0,1.0,1.0,1.0;` in `shader.vsf` (empty in `dynlight.vsf`).
3. **`SHADER <name> { ... }`** blocks (`197` in `shader.vsf`, `30` in
   `dynlight.vsf`; names may contain spaces, e.g. `SHADER fire core`,
   `SHADER Water stream`):
   - Render state & pass metadata: `passtype` (e.g. `pre_basetex`), `usecolors`,
     `primarycolor`, `useblending`, `blendfunc`, `alphatest`, `alphathreshold`,
     `faceculling`, `writezbuffer`, `shadowpass`, `projectedlightpass`,
     `renderflags`, `detailpassdistance`.
   - Fixed-function multitexture stages: `numstages = N;` and `STAGE 1 = { ... }`
     through `STAGE 4 = { ... }`, specifying `texturetype`, `textureindex`
     (including `nomodifier(...)`, `bumpmap_rgbvec(...)`, `pbuffer("dummy")`),
     `envmode`, `texgen_s/t/r/q`, `plane_*`, `texturematrix`, `texturescroll`,
     and `use_depth_comparison`.
   - Callbacks & lighting keys: `perframe_callback`, `perrenderscene_callback`
     (e.g. `ModelLightUpdatePerScene`), `perpolygon_callback`, `lightsourcekey`.
   - Programmable shaders:
     - OpenGL ARB/NV vertex programs (`vertexprogram = { !!VP1.0 ... };`, `17`
       blocks in `shader.vsf`; `34` in `dynlight.vsf`, of which 17 are under the key
       `vertexprogram_model`, a variant only `dynlight.vsf` uses).
     - GLSL shaders (`vp_syntax = glsl;`, `fragment_syntax = glsl;`,
       `fragmentshader = $SOURCECODETAG{ ... };`, `42` `void main(` programs in
       `shader.vsf`), plus uniform/constant bindings (`fragmentconst0..N`,
       `PARAMETER`).
4. **`EFFECT <name> { ... }`** blocks (`101` in `shader.vsf`, `72` in
   `dynlight.vsf`; names may contain spaces, e.g. `EFFECT Water stream`):
   - `DESCRIPTION = {...};`
   - Ordered `FALLBACK(<condition>) = { <shader1>, <shader2>, ... };` rules
     mapping hardware capability tiers to one or more `SHADER` passes.

## How materials and objects select shaders

- **`EFFECT` selection by prototype/render flags (likely):** `.e4p` prototypes do
  not name shaders directly; instead their rendering flags (`CastShadow`,
  `ReceiveShadow`, `Reflection`, `AlphaReflection`, burn state, fade/occluded
  state) and `.v3o` `SRF` surface flags correspond directly to the `EFFECT`
  naming matrix in `shader.vsf`:
  - Standard lit models: `Light_Default`, `Light_NoCast`, `Light_NoRecv`,
    `Light_Default_Fade`, `Light_Default_Occ`, `Light_NoRecv_Occ`
  - Reflective/specular models (`Reflection=1`): `ShinyLight_Default`,
    `ShinyLight_NoCast`, `ShinyLight_NoRecv`, `ShinyLight_Default_Occ`,
    `ShinyLight_NoRecv_Occ`, `Light_ShinyAlpha`, `Light_ShinyAlpha_Occ`
  - `AlphaReflection=1` (**likely** the `Light_ShinyAlpha*` effects): their base pass adds
    the sphere-mapped `Textures/alpha_spec.dds` multiplied by the base texture's alpha and
    writes opaque alpha (**confirmed** in the shader definitions), so that alpha is a
    reflection mask. No light feeds it.
  - Burning models: `LightBurn_Default`, `LightBurn_NoCast`, `LightBurn_NoRecv`,
    and `*_Alpha` variants
  - Engine overlays & world passes: `Terrain`, `Decal`, `SelectedDecal`, `Smut`,
    `FakeShadow`/`FakeShadow2`/`FakeShadow3`, `FootPrint`, `Dirtspot`,
    `LitPolygon*`, `HighlightObject*`, `Water stream`, `Liquid0..10`,
    `River0..4`, `Corona`, `Particle*`, `Fog`, `Rain`, `Snow`, `Hail`.
- **Hardware `FALLBACK` selection (confirmed):** `Data/Scripts/startup.script`
  probes OpenGL extension strings and calls `System::SetGFXFeatureFlag(...)` for
  `GLSL`, `FragmentShader`, `PBuffer`, `VBO`, `Bloom`, and `Shadows`. `EFFECT`
  blocks select the first matching `FALLBACK(...)` tier (e.g. `GLSL`,
  `GF3 Shadows`, `3 stage Shadows`, `3 pass Shadows`, `all cards NoShadows`).
- **Note on `Specs/materials.xml`:** `Specs/materials.xml` defines physical
  fire/explosion properties (`combustion`, `maxtemp`, `burntime`, `explode`),
  not rendering shaders.
- **Asset path references inside `shader.vsf`:** Bare relative paths without
  `mod:` prefix, e.g. `"Textures\timegradient.tga"`, `"Textures\perlinnoise.tex"`,
  `"basedata\PlainWhite.tex"`, `"plainwhite.tex"`.

Inspect or survey `.vsf` files with `python3 -I tools/misc_formats.py vsf <file.vsf | --survey DIR>`.

## Implementation

`src/codec/legacy/vsf.cpp` (`read_vsf`) reads a library into a `PropertyDocument`:
header lines as root properties; `CONSTANTS`, `SHADER` and `EFFECT` blocks as child
nodes (the block's title in a `name` property); `STAGE n = {...}` as child nodes of
the shader; every `key = value;` as a string property as written; brace values
(`FALLBACK(...)={...}`, `DESCRIPTION = {}`, `vertexprogram={...}`) and
`$SOURCECODETAG{...}$SOURCECODETAG` code as the text between the delimiters.
Comments are dropped; there is no writer. Both base libraries read completely:
227 shaders, 173 effects, 51 `!!VP1.0` programs and 42 GLSL programs, as counted above.

## Open questions

- Exact mapping from `.v3o` `SRF` numeric fields (e.g. field 6 = `517` vs `5`,
  field 7 = `2` vs `0`, field 12 = `1` vs `0`) and `.e4p` attributes to `EFFECT`
  names inside the Vision / Em4 renderer.
- Exact order in which `Em4.exe` evaluates `FALLBACK(...)` condition strings
  (especially overlapping conditions like `GLSL`, `GF3 Shadows`, `3 stage Shadows`,
  and `all cards NoShadows`).
