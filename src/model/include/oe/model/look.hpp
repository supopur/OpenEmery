#pragma once
// A "look" (docs/modding/look.md): the light and colour of the picture, which mods set in
// `OpenEmery/look.toml` and per map in `<map>.look.toml`. Format-free; codec/native reads the files,
// render/look.hpp evaluates them for a moment and applies them to a frame.
//
// Adding a parameter: one line in OE_LOOK_PARAMS. The reader, the writer, the blending and the
// F12 panel follow from it; then use the value (render/look.cpp or shaders/look.glsl) and add it to
// docs/modding/look.md.

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace oe::model {

// X(id, group, name, components, default, minimum, maximum, help). `components` is 1 (a number) or
// 3 (a colour or per-channel value, "#rrggbb" or three numbers in a file). The defaults change
// nothing; those of "sky" are the standard sky.
#define OE_LOOK_PARAMS(X)                                                                                    \
    X(Exposure, "exposure", "bias", 1, 0.0f, -6.0f, 6.0f, "Exposure in stops (EV). +1 is twice as bright.")  \
    X(AutoExposure, "exposure", "auto", 1, 0.0f, 0.0f, 1.0f,                                                 \
      "Adapt exposure to the time-of-day light: 0 off, 1 fully.")                                            \
    X(AutoKey, "exposure", "key", 1, 0.55f, 0.02f, 4.0f,                                                     \
      "Brightness of the daylight that auto exposure aims for.")                                             \
    X(AutoMin, "exposure", "min", 1, -1.0f, -6.0f, 6.0f, "Least auto exposure adds, in stops.")              \
    X(AutoMax, "exposure", "max", 1, 1.5f, -6.0f, 6.0f, "Most auto exposure adds, in stops.")                \
    X(SunColor, "light", "sun_color", 3, 1.0f, 0.0f, 4.0f, "Tint of the direct sunlight.")                   \
    X(SunStrength, "light", "sun_strength", 1, 1.0f, 0.0f, 8.0f, "Strength of the direct sunlight.")         \
    X(SkyColor, "light", "sky_color", 3, 1.0f, 0.0f, 4.0f, "Tint of the sky light: what fills shadows.")     \
    X(SkyStrength, "light", "sky_strength", 1, 1.0f, 0.0f, 8.0f, "Strength of the sky light.")               \
    X(BounceColor, "light", "bounce_color", 3, 1.0f, 0.0f, 4.0f, "Tint of the light from below.")            \
    X(BounceStrength, "light", "bounce_strength", 1, 1.0f, 0.0f, 8.0f, "Strength of the light from below.")  \
    X(BackgroundColor, "light", "background_color", 3, 1.0f, 0.0f, 4.0f,                                     \
      "Tint of the background, fog and mirrored sky.")                                                       \
    X(NaturalLight, "light", "natural", 1, 0.0f, 0.0f, 1.0f,                                                 \
      "Takes the colour cast out of the map's time-of-day light: 0 as the map says, 1 all of it.")           \
    X(Temperature, "grade", "temperature", 1, 0.0f, -1.0f, 1.0f, "White balance: -1 blue, +1 amber.")        \
    X(Tint, "grade", "tint", 1, 0.0f, -1.0f, 1.0f, "White balance: -1 green, +1 magenta.")                   \
    X(Saturation, "grade", "saturation", 1, 1.0f, 0.0f, 2.0f, "0 grey, 1 unchanged.")                        \
    X(Vibrance, "grade", "vibrance", 1, 0.0f, -1.0f, 1.0f, "Saturation of dull colours only.")               \
    X(Calm, "grade", "calm", 1, 0.0f, 0.0f, 1.0f, "Dulls loud colours only.")                                \
    X(Foliage, "grade", "foliage", 1, 0.0f, 0.0f, 1.0f, "Turns loud greens into natural leaves and grass.")  \
    X(Contrast, "grade", "contrast", 1, 1.0f, 0.25f, 3.0f, "Contrast around the pivot.")                     \
    X(Pivot, "grade", "pivot", 1, 0.45f, 0.05f, 0.95f, "Display brightness contrast turns around.")          \
    X(Lift, "grade", "lift", 3, 0.0f, -0.5f, 0.5f, "Moves the shadows, per channel.")                        \
    X(Gamma, "grade", "gamma", 3, 1.0f, 0.2f, 4.0f, "Bends the midtones; above 1 is brighter.")              \
    X(Gain, "grade", "gain", 3, 1.0f, 0.0f, 4.0f, "Scales the highlights, per channel.")                     \
    X(ShadowTint, "grade", "shadow_tint", 3, 1.0f, 0.0f, 2.0f, "Colour of the dark parts.")                  \
    X(HighlightTint, "grade", "highlight_tint", 3, 1.0f, 0.0f, 2.0f, "Colour of the bright parts.")          \
    X(SplitBalance, "grade", "split_balance", 1, 0.5f, 0.05f, 0.95f,                                         \
      "Where the dark parts end and the bright begin.")                                                      \
    X(LutStrength, "grade", "lut_strength", 1, 1.0f, 0.0f, 1.0f, "How much of the lookup table applies.")    \
    X(Curve, "tone", "curve", 1, 0.0f, 0.0f, 4.0f,                                                           \
      "Tone curve: style, neutral, photographic, filmic or linear.")                                         \
    X(BlackPoint, "tone", "black_point", 1, 0.0f, 0.0f, 0.2f, "Display value that becomes black.")           \
    X(WhitePoint, "tone", "white_point", 1, 1.0f, 0.5f, 1.5f, "Display value that becomes white.")           \
    X(HazeAmount, "haze", "amount", 1, 0.0f, 0.0f, 1.0f, "Most of the picture the haze can cover.")          \
    X(HazeColor, "haze", "color", 3, 0.65f, 0.0f, 4.0f, "Colour of the haze (linear).")                      \
    X(HazeSunColor, "haze", "sun_color", 3, 1.0f, 0.0f, 4.0f, "Tint of the haze towards the sun.")           \
    X(HazeStart, "haze", "start", 1, 3000.0f, 0.0f, 100000.0f, "Distance from the eye where haze begins.")   \
    X(HazeDistance, "haze", "distance", 1, 12000.0f, 100.0f, 200000.0f,                                      \
      "Distance over which haze reaches two thirds.")                                                        \
    X(HazeHeight, "haze", "height", 1, 3000.0f, 50.0f, 100000.0f, "Height over which the haze thins out.")   \
    X(HazeGround, "haze", "ground", 1, 0.0f, -10000.0f, 10000.0f, "World height where haze is thickest.")    \
    X(CloudStrength, "clouds", "strength", 1, 0.0f, 0.0f, 1.0f, "How dark cloud shadows are.")               \
    X(CloudCoverage, "clouds", "coverage", 1, 0.45f, 0.0f, 1.0f, "Share of the ground in shadow.")           \
    X(CloudScale, "clouds", "scale", 1, 6000.0f, 500.0f, 100000.0f, "Size of a cloud, world units.")         \
    X(CloudSoftness, "clouds", "softness", 1, 0.25f, 0.01f, 1.0f, "Softness of a shadow's edge.")            \
    X(CloudSpeedX, "clouds", "speed_x", 1, 120.0f, -5000.0f, 5000.0f, "Drift east, units a second.")         \
    X(CloudSpeedY, "clouds", "speed_y", 1, 40.0f, -5000.0f, 5000.0f, "Drift north, units a second.")         \
    X(Vignette, "lens", "vignette", 1, 0.0f, 0.0f, 1.0f, "Darkening of the corners.")                        \
    X(VignetteSize, "lens", "vignette_size", 1, 0.75f, 0.2f, 1.5f, "Where the darkening begins.")            \
    X(Sharpen, "lens", "sharpen", 1, 0.0f, 0.0f, 1.0f, "Sharpens the scene before the tone curve.")          \
    X(Grain, "lens", "grain", 1, 0.0f, 0.0f, 0.2f, "Film grain.")                                            \
    X(Bloom, "effects", "bloom", 1, 1.0f, 0.0f, 4.0f, "Multiplies the glow of lamps and fire.")              \
    X(ContactShadows, "effects", "contact_shadows", 1, 1.0f, 0.0f, 4.0f,                                     \
      "Multiplies the contact shading of the photographic style.")                                           \
    X(Sky, "sky", "on", 1, 1.0f, 0.0f, 1.0f, "1 a real sky, 0 the plain colour gradient.")                   \
    X(SkyBrightness, "sky", "brightness", 1, 1.0f, 0.0f, 8.0f,                                               \
      "How bright the sky is against the map's light.")                                                      \
    X(ZenithColor, "sky", "zenith_color", 3, 1.0f, 0.0f, 4.0f, "Tint of the sky overhead.")                  \
    X(HorizonColor, "sky", "horizon_color", 3, 1.0f, 0.0f, 4.0f,                                             \
      "Tint of the sky low down, and of distant fog.")                                                       \
    X(NightColor, "sky", "night_color", 3, 1.0f, 0.0f, 4.0f, "Tint of the night sky.")                       \
    X(SkyHaze, "sky", "haze", 1, 1.0f, 0.0f, 10.0f, "Dust in the air: pale skies, big glow around the sun.") \
    X(Sunrise, "sky", "sunrise", 1, -1.0f, -1.0f, 24.0f,                                                     \
      "Hour of sunrise; below 0: when the map gets light.")                                                  \
    X(Sunset, "sky", "sunset", 1, -1.0f, -1.0f, 24.0f, "Hour of sunset; below 0: when the map gets dark.")   \
    X(SunHeight, "sky", "sun_height", 1, 52.0f, 2.0f, 90.0f, "Height of the noon sun in degrees.")           \
    X(SunTurn, "sky", "sun_turn", 1, 0.0f, -180.0f, 180.0f,                                                  \
      "Turns the sun in the sky away from the map's light, degrees.")                                        \
    X(SunSize, "sky", "sun_size", 1, 1.0f, 0.0f, 20.0f, "Size of the sun; 0 hides it.")                      \
    X(SunGlow, "sky", "sun_glow", 1, 1.0f, 0.0f, 8.0f, "Glow around the sun.")                               \
    X(Moon, "sky", "moon", 1, 1.0f, 0.0f, 8.0f, "Brightness of the moon and moonlit clouds; 0 no moon.")     \
    X(MoonSize, "sky", "moon_size", 1, 1.0f, 0.0f, 20.0f, "Size of the moon.")                               \
    X(MoonPhase, "sky", "moon_phase", 1, 0.42f, 0.0f, 1.0f, "0 new, 0.5 full, 1 new again.")                 \
    X(Stars, "sky", "stars", 1, 1.0f, 0.0f, 8.0f, "Brightness of the stars.")                                \
    X(CityGlow, "sky", "city_glow", 1, 1.0f, 0.0f, 8.0f,                                                     \
      "Light of the city on the night's horizon and clouds.")                                                \
    X(CloudCover, "sky", "cloud_cover", 1, 0.36f, 0.0f, 1.0f, "Share of the sky under clouds.")              \
    X(CloudDensity, "sky", "cloud_density", 1, 1.0f, 0.05f, 8.0f, "How thick clouds are.")                   \
    X(SkyCloudScale, "sky", "cloud_scale", 1, 1.0f, 0.1f, 10.0f, "Size of the clouds.")                      \
    X(CloudDetail, "sky", "cloud_detail", 1, 0.5f, 0.0f, 1.0f, "How ragged clouds are.")                     \
    X(CloudColor, "sky", "cloud_color", 3, 1.0f, 0.0f, 4.0f, "Tint of clouds.")                              \
    X(CloudShade, "sky", "cloud_shade", 3, 1.0f, 0.0f, 4.0f, "Tint of clouds' undersides.")                  \
    X(Cirrus, "sky", "cirrus", 1, 0.35f, 0.0f, 1.0f, "Thin, high clouds.")                                   \
    X(SkyLight, "sky", "light", 1, 0.0f, 0.0f, 1.0f, "How much the sky colours the light on everything.")    \
    X(SkyReflection, "sky", "reflection", 1, 1.0f, 0.0f, 4.0f,                                               \
      "Brightness of the sky in puddles, water, glass and paint.")                                           \
    X(ImageBrightness, "sky", "image_brightness", 1, 1.0f, 0.0f, 8.0f, "Brightness of a sky picture.")       \
    X(ImageTurn, "sky", "image_turn", 1, 0.0f, -360.0f, 360.0f, "Turns a sky picture, degrees.")

enum class LookParam : std::uint16_t {
#define OE_LOOK_ID(id, ...) id,
    OE_LOOK_PARAMS(OE_LOOK_ID)
#undef OE_LOOK_ID
        Count
};

inline constexpr std::size_t kLookParams = static_cast<std::size_t>(LookParam::Count);

struct LookParamInfo {
    std::string_view group, name;
    int components;
    float initial, minimum, maximum;
    std::string_view help;
};

inline constexpr std::array<LookParamInfo, kLookParams> kLookParamInfo{{
#define OE_LOOK_INFO(id, group, name, components, initial, minimum, maximum, help)                      \
    {group, name, components, initial, minimum, maximum, help},
    OE_LOOK_PARAMS(OE_LOOK_INFO)
#undef OE_LOOK_INFO
}};

// The values of tone.curve, by number.
inline constexpr std::array<std::string_view, 5> kLookCurves{"style", "neutral", "photographic", "filmic",
                                                             "linear"};

using LookValue = std::array<float, 3>; // a number uses the first

// Every parameter at one moment.
struct LookValues {
    std::array<LookValue, kLookParams> v{};

    LookValues() {
        for (std::size_t i = 0; i < kLookParams; ++i) {
            v[i] = {kLookParamInfo[i].initial, kLookParamInfo[i].initial, kLookParamInfo[i].initial};
        }
    }
    float number(LookParam p) const { return v[static_cast<std::size_t>(p)][0]; }
    const LookValue& color(LookParam p) const { return v[static_cast<std::size_t>(p)]; }
    LookValue& at(LookParam p) { return v[static_cast<std::size_t>(p)]; }
    bool operator==(const LookValues&) const = default;
};

struct LookKey {
    double seconds = 0; // after midnight
    LookValue value{};
    bool operator==(const LookKey&) const = default;
};

// One parameter's course over the day: no keys, not set; one key, constant.
struct LookTrack {
    std::vector<LookKey> keys; // by time
    bool operator==(const LookTrack&) const = default;
};

enum class LookWeather : std::uint8_t { Rain, Storm, Snow, Count };
inline constexpr std::size_t kLookWeathers = static_cast<std::size_t>(LookWeather::Count);
inline constexpr std::array<std::string_view, kLookWeathers> kLookWeatherNames{"rain", "storm", "snow"};

// A picture from a time on, a lookup table or a sky (virtual path, empty: none).
struct LookLut {
    double seconds = 0;
    std::string path;
    bool operator==(const LookLut&) const = default;
};

// Everything the mounted files say, merged.
struct Look {
    std::array<LookTrack, kLookParams> base{};
    // What the parameters become in full rain, storm or snow (blended by how much there is).
    std::array<std::array<std::optional<LookValue>, kLookParams>, kLookWeathers> weather{};
    std::vector<LookLut> luts; // by time
    std::vector<LookLut> sky_images; // by time: panoramas in place of the drawn sky
    std::array<std::optional<std::string>, kLookWeathers> weather_sky_images{};

    bool empty() const {
        for (const LookTrack& t : base) {
            if (!t.keys.empty()) return false;
        }
        for (const auto& w : weather) {
            for (const auto& value : w) {
                if (value) return false;
            }
        }
        for (const auto& image : weather_sky_images) {
            if (image)
                return false;
        }
        return luts.empty() && sky_images.empty();
    }
    bool operator==(const Look&) const = default;
};

// --- What scripts set during play (OELook, docs/modding/look.md "Scripts") ------------------------

// "group.name" -> the parameter.
inline std::optional<LookParam> find_look_param(std::string_view name) {
    for (std::size_t i = 0; i < kLookParams; ++i) {
        const LookParamInfo& info = kLookParamInfo[i];
        if (name.size() == info.group.size() + 1 + info.name.size() && name.starts_with(info.group) &&
            name[info.group.size()] == '.' && name.ends_with(info.name)) {
            return static_cast<LookParam>(i);
        }
    }
    return std::nullopt;
}

// One setting a script holds: its value and how much it counts against what the files say (0: the
// files, 1: the script), both on their way from one state to another. Times are the simulation's.
struct LookOverride {
    std::uint16_t param = 0;
    LookValue from{}, to{};
    float weight_from = 0, weight_to = 1;
    double start = 0;
    float seconds = 0;
    bool operator==(const LookOverride&) const = default;

    float progress(double time) const {
        if (seconds <= 0) return 1;
        const double k = (time - start) / seconds;
        return k <= 0 ? 0.0f : k >= 1 ? 1.0f : static_cast<float>(k);
    }
    LookValue value_at(double time) const {
        const float k = progress(time);
        return {from[0] + (to[0] - from[0]) * k, from[1] + (to[1] - from[1]) * k,
                from[2] + (to[2] - from[2]) * k};
    }
    float weight_at(double time) const { return weight_from + (weight_to - weight_from) * progress(time); }
    // Released and faded out: nothing is left of it.
    bool gone(double time) const { return weight_to <= 0 && progress(time) >= 1; }
};

} // namespace oe::model
