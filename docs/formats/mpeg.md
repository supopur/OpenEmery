# `.mpg`: MPEG-1 videos

A common format, not one of the original game's own: the files are standard MPEG-1 system streams
that any player opens. OpenEmery reads them in `src/codec/src/video/` (`oe/codec/video/mpeg.hpp`):
pl_mpeg demultiplexes them and decodes the video, minimp3 decodes the sound (D-137).

## Where they are

Surveyed with ffprobe on 2026-12-18 (base game: `Data/`, 307 files; mods in `reference/mods/`).

| Files | Count | Video | Sound | Length |
|---|---|---|---|---|
| Base `Lang/us/Supervisor/*.mpg`: the supervisor window's clips (events, sub-objectives, awards, campaign intros, mission results and failures, tutorial) | 279 | 160 × 120, 25 pictures/s | MPEG-1 Layer II, 32 kHz, mono, 64 kbit/s | 2 to 33 s |
| Base `Video/mission01..20(a/b).mpg`, `intro.mpg`, `outro.mpg` | 23 | 720 × 416 | Layer II, 44.1 kHz, stereo | 9 to 46 s |
| Base `Video/publisher.mpg` | 1 | 640 × 480 | Layer II, 48 kHz, stereo | 6 s |
| Base `Video/video_background.mpg` (menu background) | 1 | 512 × 512 | none | 61 s |
| Base `Video/tutorial/tutorial_clip_1..3.mpg` | 3 | 256 × 128 | none, or Layer II 44.1 kHz stereo | 5 to 7 s |
| BFERF `Lang/de/Melder/*.mpg` (pager screens) | 12 | 160 × 120 (10), 160 × 90 (2) | Layer II 44.1 kHz stereo (10), **Layer III** 44.1 kHz stereo (2) | about 6 s |
| BFERF `Supervisor/*.mpg` | 9 | 160 × 90 | **Layer III**, 44.1 kHz stereo | about 7 s |
| KH `Lang/de/Melder/*.mpg` (callers) | 96 | 160 × 120 | none (95), Layer II 48 kHz stereo (1) | |
| KH `Lang/de/Supervisor/*.mpg`, `1_DATA_FILES/...` | 79 | 160 × 120 | Layer II, 44.1 kHz stereo | |

- **Container (confirmed, all files):** an MPEG-1 system stream: pack headers (`00 00 01 BA`), a
  system header (`00 00 01 BB`), padding packets (`00 00 01 BE`), one video stream (`E0`) and at most
  one audio stream (`C0`).
- **Video (confirmed):** MPEG-1 video, 4:2:0. The supervisor clips' sequence header says frame rate
  code 3, 25 pictures a second (ffprobe reports 50 from the time stamps; 171 pictures in
  `ID_SUPERV_EVENT09.mpg`, 6.84 s). Their time stamps start at about 2 s, not 0; OpenEmery times
  pictures by their number over the frame rate.
- **Sound (confirmed):** MPEG-1 audio. pl_mpeg decodes only Layer II; BFERF's Layer III clips are
  why minimp3 decodes all sound (it decodes Layers I, II and III).
- The supervisor clips' text is not in the video: it is the key's entry in `Lang/us/supervevents.xml`
  (events), `superveventsobj.xml` (sub-objectives), `supervaward.xml` (awards), shown in the ticker.
  BFERF's pager clips have their text drawn into the picture (`ID_SUPERV_EVENTP01`: "FEU-BMA /
  Auslösung üE"), and their text table entries are a blank.

## How OpenEmery plays them

- `probe_mpeg`, `MpegVideo` (pictures to RGBA, one after another), `open_mpeg_audio` (a
  `model::SoundStream` the audio engine's streaming thread reads), `read_mpeg_audio` (the whole sound).
- The viewer reads the mounted file on its main thread. The decoder receives only the
  shared read result. Looping screens retain the compressed data for the next pass.
  `MpegPlayer` opens and decodes a few pictures ahead on a worker. The frame loop
  takes the picture due at its clock and copies it to a
  streamed texture (`Renderer::create_stream_texture`). Nothing is allocated per picture.
- Bad files: a file that is not an MPEG-1 stream, has no video, a picture larger than 1920 × 1088 or a
  frame rate outside 0..120 gives an error; a file cut short plays as far as it goes
  (`tests/codec/test_mpeg_game_data.cpp`). pl_mpeg and minimp3 are not fuzzed by us yet: run the
  codec tests under `asan` after changing them.
- The viewer plays supervisor clips, full-screen movie requests and silent material
  videos. The game menu plays a looping background. See [sim.md](../sim.md#script-camera-and-sound).
