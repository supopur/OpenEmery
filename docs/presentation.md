# Presentation: graphics and sound

Visuals are the project's second concern, after performance and stability
(decision D-013). The goal: completely re-imagined lighting, much better shadows
and better sound, from the original assets, without a large performance cost.
This is a later target, but the renderer and audio code are built now so that it
can be reached without a rewrite.

## What is built from the start

These cost little now and are expensive to retrofit:

- **Linear HDR pipeline.** Lighting is computed in linear space into a
  floating-point target; textures are decoded as sRGB; a tone-mapping pass
  produces the final image. Post effects plug in before tone mapping.
- **One lighting function, one light list.** Shaders get lights from a list
  (sun, ambient, later point and spot lights in clusters), not baked into each
  material. Adding shadows, more lights or new light types does not touch
  material code.
- **Material description, not legacy shaders.** Each legacy material (texture,
  `.v3o` `SRF` flags, prototype render flags) maps to a small material
  description: base color, alpha mode, specular/reflection strength, emissive.
  `.vsf` libraries are read only to learn what the original intended
  ([formats/vsf.md](formats/vsf.md)); we do not run them.
- **Render passes as a list** (shadow, opaque, transparent, post), so passes can
  be added and reordered without restructuring the renderer.
- **Quality settings** select features per pass, so weaker machines turn off
  effects instead of getting a different renderer.

## Later: the visual target

- Lighting: physically based shading approximated from legacy materials, sun and
  sky with a day-night cycle driven by the maps' time-gradient textures, many
  dynamic lights (vehicle lights, sirens, fire, street lamps) through clustered
  shading.
- Shadows: sun shadows are built (a run-time cache of static shadows plus a
  per-frame layer for moving things, soft filtering, Off/Low/High; see
  [shadows.md](shadows.md), D-016). Later: shadows from local lights where it
  matters (fire, headlights).
- Ambient occlusion, bloom, fog, anti-aliasing, anisotropic filtering.
- Water: built (D-030): the original's liquid textures, scrolled as the original
  scrolls them, under animated waves, Fresnel with a sky reflection, the sun's
  highlight, sun shadows, and color and transparency by the water's depth (read
  from the terrain's heights), Off/Low/High. Later: reflections of the scene (SSR
  or planar) and refraction as higher quality levels, a real sky to reflect.
- Decals and detail polygons: built (D-031), batched by texture, blended (decals,
  lit and shadowed) or multiplied (detail polygons, as the original), pulled
  towards the camera by a fraction of their distance so they never fight the
  surface under them.
- GPU particles for fire, smoke and water spray.
- A **classic** mode that keeps the original look (mod authors tuned colors to
  it) and a **modern** mode with the features above.
- Optional HD replacement packs through the native formats; never shipped by us.

Each feature has a performance budget and a quality switch; see
[performance.md](performance.md).

## Sound

Built (D-020, `src/audio`):

- The mixer runs on the audio device's thread (SDL3 audio out through `drivers`),
  fed by a lock-free command queue; it never allocates or waits. Music streams from
  Ogg on a streaming thread.
- Original `.wav`/`.ogg` assets as they are ([formats/audio.md](formats/audio.md)),
  resampled with 4-point Hermite interpolation to 48 kHz (the original mixed at 22 kHz).
- Positional sound: distance attenuation, equal-power panning, Doppler from
  velocities (sirens passing by), a spread control for sounds that surround the
  listener, and map ambience as areas that you hear from inside or from their edge.
- Many voices: 1,024 playing, the 64 most important (priority, then loudness) mixed,
  the rest virtual at almost no cost. A peak limiter keeps a loud scene from clipping.
- Volume buses as in the original's settings: effects, ambience, music, voice, interface.

Later:

- Reverb by environment (street, inside buildings) and occlusion by buildings,
  per voice and per bus, without changing the voice model.
- Music by intensity from `soundtracks.xml` (`SetMusicLevel`, crossfades).
- The script API (`Audio::PlaySample3D`, `AttachSound`, …) on top of the engine.
