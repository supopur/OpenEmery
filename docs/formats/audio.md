# Sound files and sound references

The original game's sounds are ordinary `.wav` (RIFF/WAVE) and Ogg Vorbis files.
This file records what the game and the target mods contain, and every way data
refers to a sound. Surveyed with `tools/audio_survey.py` (Python) and
`oe-sound check` (C++, through the engine's VFS and decoders).

## Files

| Corpus | `.wav` | `.ogg` | Decoded length | In the compressed container |
|---|---|---|---|---|
| Base (`Data`) | 714 | 31 | 137 min (68 min of WAV) | 0 |
| BFERF | 230 | 2 | 30 min | 0 |
| KH | 1,712 | 0 | 52 min | 0 |

All 2,689 files decode with our codecs (**confirmed**, `oe-sound check`, also
under AddressSanitizer). None is wrapped in the [compressed container](container.md),
though the VFS would unwrap one (BFERF wraps 92 scripts and some models, no sounds).

### WAV

| Encoding | Base | BFERF | KH |
|---|---|---|---|
| PCM 16-bit mono 22,050 Hz | 493 | 36 | 37 |
| PCM 16-bit mono 44,100 Hz | 147 | 130 | 136 |
| PCM 16-bit stereo 22,050 Hz | 64 | — | — |
| PCM 16-bit stereo 44,100 Hz | 7 | 2 | 2 |
| PCM 16-bit mono 11,025 Hz | — | — | 1,351 |
| PCM 16-bit mono 48,000 Hz | — | 16 | 120 |
| PCM 8-bit mono (8,000–48,000 Hz) | 1 (11,025 Hz) | 26 | 39 |
| other 16-bit rates (8,000–96,000 Hz) | 2 (24,000; 18,050 stereo) | 20 | 26 |

- **Confirmed:** only format tags 1 (PCM) and 0xFFFE (`WAVE_FORMAT_EXTENSIBLE`,
  whose sub-format is PCM) occur; no ADPCM, no float, no MP3-in-WAV. All are mono
  or stereo. Sample rates vary from 8,000 to 96,000 Hz, so the mixer must resample
  every voice.
- **Confirmed:** chunk order varies. Besides `fmt ` and `data`: `LIST` (often,
  sometimes before `data`), `fact`, `cue `, `smpl`, `bext`, `id3 `/`ID3 `, `DISP`,
  `CSET`, `_PMX`, `muma`, `LGWV`, and one chunk with a long run of spaces as its id
  (BFERF/KH, from an audio editor). Odd chunk sizes are padded to even. A reader must
  walk the chunks and skip unknown ones.
- **Confirmed:** no file is damaged: the RIFF size is right and no data chunk is
  truncated. Our reader still ignores the RIFF size and plays what is there of a
  truncated data chunk (mods are made by hand).
- **Likely unused:** `smpl` loop points appear in 3 mod siren files (`Audio/FX/Sirens`);
  their values look like junk from an editor (loop type 86285544). Loops in the game
  come from code (`PlaySample3D(..., true)`), not from the files.

### Ogg

- **Confirmed:** all 33 are Ogg **Vorbis**, stereo, 44,100 Hz: the base game's
  soundtracks (`Audio/Soundtracks/*.ogg`, each also as a `_low` variant) and BFERF's
  two replacements. No Opus.
- `Em4.exe` contains libvorbis ("Xiph.Org libVorbis I 20020717") and decodes Ogg in
  a streaming decoder class (**confirmed**, from its strings).

## The original audio engine (from `Em4.exe` strings and `em4.cfg`)

- DirectSound 8 (`DirectSoundCreate8`, sound buffers per sample, streaming buffers
  with notifications) (**confirmed**). Positional sounds use DirectSound 3D with
  `minrolloff`/`maxrolloff` settings (**likely**).
- `em4.cfg` audio settings (**confirmed** names, defaults of the reference install):
  `a_mixfrequency` 22050, `a_mixchannels` 2, `a_mixbitrate` 16 (it mixed at 22 kHz),
  `a_2dvolume` 0.5, `a_3dvolume` 1.0, `a_musicvolume`, `a_videovolume`,
  `e4_ambientsound` 1, `e4_voiceenabled`, `e4_voicevolume`, and
  `soundMaxDistance` 6000 (world units).
- A "Unique sound limit reached!" message (**likely**: a fixed number of distinct
  sample buffers).
- Hard-coded sound paths in the executable (**confirmed**): animal sounds
  (`mod:Audio/FX/Animals/*.wav`), the five sirens `mod:Audio/FX/sirens/Emsiren01..05.wav`,
  helicopter rotors, trains, explosions, `mod:/Audio/FX/Voices/Mission/ID_%.2d.wav`,
  hints under `lang:Audio/FX/voices/hints/`, the main theme
  `base:Audio/Soundtracks/01_maintheme.ogg`, and the spec files
  `mod:/Specs/audiocommands.xml`, `audioscreams.xml`, `audioprecache.xml` (the last
  exists in no corpus: optional) and `mod:Audio/Soundtracks/soundtracks.xml`.

### World scale

World units are about **50 per metre** (**likely**, from model sizes: a person is
112 units tall, the ambulance `rtw.v3o` 252 × 106 × 159). `soundMaxDistance` 6000
is then about 120 m. The engine's speed of sound for Doppler is set from this
(`audio::EngineConfig::speed_of_sound`, 343 m/s × 50).

## How data refers to sounds

| Where | Form | Resolves to | Count |
|---|---|---|---|
| Map `.e4m` Sound entities (`0x20000`) | bare file name, `lstr16` (e.g. `River02.wav`) | `Audio/Ambient/<name>`, the mod's first, then the base game's | base 225, BFERF 72, KH 26 |
| Scripts (`.script`) | string literals with `mod:` or `base:` (`"mod:Audio/FX/Explosion02.wav"`), sometimes `mod:/Audio/...` with a slash after the colon, or `snprintf` patterns (`"mod:Audio/FX/DLK/%s_start.wav"`) | VFS path | base 69, BFERF 1, KH 159 literals |
| `Specs/audiocommands.xml` | `<command name><sample file="COMMAND_32.wav"/>` | bare name in a unit's voice folder (`Audio/FX/voices/...`, localized under `Lang/<lang>/`) | 88 commands, 259 samples |
| `Specs/audioscreams.xml` | `<reason name><sample file="injured01.wav"/>` | bare name in `Audio/FX/voices/{man,woman,child}/<n>/` | 10 reasons, 19 samples |
| `Specs/freeplayparameters.xml`, `campaign_params.xml` | `<sound name="mod:Audio/Ambient/rain01.wav"/>`, `<sound2>` in weather states | VFS path | rain and thunder |
| UI XML | `base:Audio/FX/misc/Buttonklick01.wav` | VFS path | button clicks |
| `Audio/Soundtracks/soundtracks.xml` | `<music file="mod:Audio/Soundtracks/background_05.ogg" level next>` | VFS path | see below |
| Prototypes (`.e4p`) | an int `Sound` (-1 on 1,218 base prototypes; 0, 1 or 2 on 32 emergency vehicles) and `Door` `OpenSound`/`CloseSound` strings | **likely**: `Sound` selects a driver voice (see Campaign audio); the door strings are empty in all 1,871 doors | — |

Facts and quirks (**confirmed**):

- Map Sound entities are **areas**: an actor header (name, e.g. `river01`), an
  always-zero bounding box, `u0` = 0x101 in all 323, a ground polygon (4 to 72
  points, closed implicitly) and the file name. The polygons cover rivers, forests,
  town districts or the sea. OpenEmery mixes one loop per distinct decoded clip.
  Each area marks the map cells whose centres fall within its polygon. Overlapping
  areas using the same clip count each cell once. Names and filenames both address
  the shared multiplier. Inside the outline the viewer holds the area at full
  coverage regardless of camera angle. Outside it blends back to coverage with horizontal
  distance from the focus to its polygon, not the centre of the clip's first area.
  See [water audio](../water-fixes.md#map-ambience) for levels and verification.
  Separately created positional sounds keep their distance curves.
- Positional script effects (including dispatch sirens and crowd chants) play
  at 0.63 times their script volume for headroom. This is a mix choice, not
  a measured legacy value. It does not lower non-positional weather loops,
  interface sounds or speech. Only audible voices compete for mix slots;
  virtual voices keep advancing in time.
- Every named map sound exists in `Audio/Ambient/` except two in BFERF
  (`refugeecamp02.wav`, `weihnachtsmarkt.wav`: missing from the mod).
- One Sound entity has an empty file name (base `m09`, `townspeople04`).
- Script references that do not resolve: base 15 of 69 (e.g.
  `mod:Audio/FX/destruction/bridgecrack1.wav`, `base:Audio/FX/tutorial/tut.wav`),
  KH 21 of 159 (mostly `%s` patterns completed at run time). A missing sound must be
  silent, never an error the script sees.
- Scripts play sounds through `Audio::PlaySample(file)` (2D), `PlaySample3D(file,
  position, loop)`, `StopSample(id)`, `UpdatePos(id, position)`, `SetVolume(id, v)`,
  `IsPlaying(id)`, `GameObject::AttachSound(id)` (the sound follows the object),
  `PlaySoundtrack(name)`, `SetMusicLevel(level)` and
  `Game::SetAmbientSoundVolumeByName` (counts per mod: docs/legacy/script-api.md).

### Music: `soundtracks.xml`

- 22 `<soundtrack name>` elements (`1`–`20`, `freeplay`, `tutorial`) with 158
  `<music id file level next>` entries in all (**confirmed**). Scripts select a
  soundtrack with `PlaySoundtrack` and set an intensity with `SetMusicLevel(0.1 …
  0.8)` (208 calls in base scripts).
- Each `<music>` has a `level` and `<transition target="0.3" mode="start|fade_sync">`
  children (489 `start`, 27 `fade_sync`); `next` names the music that follows
  (`0`–`7`, `2loop`, `prev`, `stop`). **Likely:** when the music level changes, the
  piece whose `level` matches plays next, starting at once (`start`) or crossfading in
  time (`fade_sync`). Played by `audio::MusicPlayer` (docs/sim.md "Script camera and sound"); the rule above is how it chooses (**likely**).

## Implementation

- `src/codec/src/audio/wav.cpp` reads WAV: PCM 8/16/24/32-bit, float 32/64-bit,
  `WAVE_FORMAT_EXTENSIBLE`, chunks in any order, mono and stereo; everything becomes
  16-bit `model::SoundClip`. It writes canonical 16-bit WAV (`oe-sound play --out`).
- `src/codec/src/audio/vorbis.cpp` decodes Ogg Vorbis with stb_vorbis, completely
  (`read_sound`) or as a `model::SoundStream` (music). Opus, ADPCM and more than two
  channels are errors (none occur).
- The legacy lookup rule for map sounds (`Audio/Ambient/<name>`) lives in the
  viewer (`apps/oe-viewer/audio.cpp`) until an assets layer exists.

## Campaign audio

- **Confirmed** in the US installation. Mission 1 requests soundtrack `1`. Its four
  spoken hint keys each have a matching WAV in `Lang/us/Audio/FX/voices/Hints/`.
  `Mission::PlayHint` plays that file if available. Ordinary tutorial help windows
  are text. The second hint argument's meaning is **unknown**.
- **Confirmed** file layout. `Specs/audiocommands.xml` groups sample filenames by
  command. OpenEmery uses one reply per accepted campaign order, including group
  orders. The US voice folders under `Lang/us/Audio/FX/voices/` are `man/0`,
  `man/1`, `man/2` and `woman/0`. Replies and spoken hints use the Voice volume
  control. Missing recordings leave the text and command intact.
- **Likely** voice mapping. OpenEmery pairs `Gender` with `Voice` on people
  and `Sound` on vehicles. The first unit to accept an order speaks. When a
  reply is missing it tries speaker zero of the same gender. For example, the
  RTW has gender 1 and sound 1, so it uses the only female speaker. The RW
  and the paramedic team use male speaker 2.
- **Confirmed** stock dispatch sirens by vehicle type (`TaskType`). Mission 1
  uses `Emsiren01.wav` for the RW (7) and `Emsiren04.wav` for the RTW (24).
  The full set of verified groups is below. A positional loop follows the
  vehicle until its initial move orders end. Free-play mods keep their scripted
  sirens.
- OpenEmery gives an active child's siren priority over the vehicle's explicit
  path, then looks for the assigned file in `Audio/FX/sirens/`. A missing
  assigned recording stays silent. For wheeled land vehicles with an **unknown**
  assignment, the vehicle type modulo the number of available recordings still
  gives a stable fallback.
- The server sends these sounds through the existing sound commands and snapshots.
  The viewer resolves the paths from the player's mounts. No recordings are bundled.

| Recording | Verified vehicle types |
| --- | --- |
| Emsiren01.wav | 5, 6, 7, 8, 11, 13 |
| Emsiren02.wav | 14, 15 |
| Emsiren03.wav | 1, 2, 3 |
| Emsiren04.wav | 20, 21, 23, 24 |
| Emsiren05.wav | 10 (fire boat) |
