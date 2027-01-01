#pragma once
// How Studio writes values into a film (docs/studio-plan.md "Keyframes"). A value whose stopwatch is off is
// one number for the whole clip: a single key at its start. With the stopwatch on, a change at the
// playhead makes or changes the key there. What a camera shows ("the view": place, direction, offsets,
// orbit) has one stopwatch for all its tracks.

#include "studio_state.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace oe::viewer {

const studio::Track* studio_track(const studio::Project& project, const studio::TrackRef& ref);
const studio::Key* studio_key(const studio::Track* track, double time);

std::string armed_name(const studio::TrackRef& ref); // of a stopwatch in StudioState::armed
// Whether the stopwatch is on. `armed` knows those with one key so far, at the clip's start.
bool animated(const StudioState& state, const studio::TrackRef& ref);
// A single key that only holds a value for the whole clip: no key to the player.
bool constant(const StudioState& state, const studio::TrackRef& owner, const studio::Track& track);

// Writes the key at `time`, keeping its easing, or the whole clip's value.
void put_value(studio::Project& project, const studio::TrackRef& ref, bool animate, double time,
               const studio::Value& value);
// The track goes: the recording's own value, or the default, shows again.
void drop_track(studio::Project& project, const studio::TrackRef& ref);

// The tracks that make up a camera's view.
std::vector<std::string> view_tracks(const studio::CameraRig& camera);
bool view_animated(const StudioState& state, std::uint32_t clip, const studio::CameraRig& camera);
// Turns the view's stopwatch on (a key at `time`) or off (what it shows at `time` for the whole clip).
void set_view_animated(StudioState& state, std::size_t clip, std::uint32_t camera, double time, bool on);

// Writes the camera on screen: where it was flown to, or as the film shows it. `key`: a key at the
// playhead, turning the stopwatch on. False: nothing to write (no clip, or the camera moves by itself).
bool write_view(StudioState& state, bool key);

// The clip that is on screen; StudioState::shown must be valid.
const studio::ClipView& clip_on_screen(const StudioState& state);
// Lightning at the playhead, beside the camera. False: no clip.
bool add_lightning(StudioState& state);
// What a value may be, as it is stored, and how it reads. (studio_inspector.cpp)
std::pair<float, float> value_range(std::string_view id);
std::string value_text(std::string_view id, float stored);

// The clip and camera on screen at the playhead; false: none.
bool camera_on_screen(const StudioState& state, std::size_t& clip, std::uint32_t& camera, double& time);

} // namespace oe::viewer
