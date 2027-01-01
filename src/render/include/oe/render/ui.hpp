#pragma once
// Interface drawing without a GPU: textured rectangles and bitmap text in screen
// pixels, collected into a UiDrawList that the renderer draws over the finished
// frame (after tone mapping, no lighting, alpha blended, in the colour space the
// art was made in).
//
// Rectangles are cut on the CPU at their clip rectangle (texture coordinates cut
// with them), so a whole interface needs no scissor changes: consecutive
// rectangles with the same texture become one draw.

#include "oe/model/font.hpp"
#include "oe/model/ui.hpp"

#include <array>
#include <cstdint>
#include <string_view>
#include <vector>

namespace oe::render {

struct UiRect {
    float x0 = 0, y0 = 0, x1 = 0, y1 = 0;

    float width() const { return x1 - x0; }
    float height() const { return y1 - y0; }
    bool empty() const { return x1 <= x0 || y1 <= y0; }
    bool contains(float x, float y) const { return x >= x0 && x < x1 && y >= y0 && y < y1; }
    UiRect intersect(const UiRect& o) const;
    bool operator==(const UiRect&) const = default;
};

struct UiVertex {
    float x = 0, y = 0; // pixels from the top left of the target
    float u = 0, v = 0;
    std::uint32_t color = 0xffffffffu; // R, G, B, A bytes in memory (model::UiColor::packed)
};

// A run of indices drawn with one texture. Texture 0 is plain white.
struct UiBatch {
    std::uint32_t texture = 0;
    bool repeat = false; // the texture repeats (tiled pictures); otherwise its edges are clamped
    std::uint32_t first_index = 0;
    std::uint32_t index_count = 0;
};

struct UiDrawList {
    std::vector<UiVertex> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<UiBatch> batches;
    bool debug_buttons = false; // per view, retained across clear()
    void button_outline(const UiRect& screen, const UiRect& clip, bool hovered);

    void clear();
    bool empty() const { return indices.empty(); }
    // A rectangle with texture coordinates `uv` at its corners (x0, y0) and (x1, y1),
    // cut at `clip`. Nothing is added if nothing of it is inside. `repeat`: texture
    // coordinates outside 0..1 repeat the texture.
    void line(float x, float y, float end_x, float end_y, float width, std::uint32_t color, const UiRect& clip);
    void quad(const UiRect& rect, const UiRect& uv, std::uint32_t texture, std::uint32_t color, const UiRect& clip,
              bool repeat = false);
    void disc(float x, float y, float radius, std::uint32_t color); // filled, with a soft edge
    // Everything of `other`, over what is here.
    void append(const UiDrawList& other);
};

// A bitmap font ready to draw: glyphs, its texture and a fast table for Latin-1.
class UiFont {
  public:
    UiFont() = default;
    // `density`: atlas pixels per font pixel; glyph sizes are divided by it when drawn.
    UiFont(model::BitmapFont font, std::uint32_t texture, std::uint32_t atlas_width, std::uint32_t atlas_height,
           float density = 1);

    const model::Glyph* glyph(char32_t c) const;
    float line_height() const { return line_height_; }
    std::uint32_t texture() const { return texture_; }
    float atlas_width() const { return atlas_w_; }
    float atlas_height() const { return atlas_h_; }
    float density() const { return density_; }
    // Spacing in font pixels that cancels the glyph cell padding, or `fallback` if unknown.
    float natural_char_spacing(float fallback = 0.0f) const {
        return font_.cell_padding ? -*font_.cell_padding / density_ : fallback;
    }

  private:
    model::BitmapFont font_;
    std::uint32_t texture_ = 0;
    float atlas_w_ = 1, atlas_h_ = 1;
    float line_height_ = 0;
    float density_ = 1;
    std::array<std::int32_t, 256> latin_{}; // glyph index + 1; 0: none
};

struct UiTextStyle {
    const UiFont* font = nullptr;
    float scale = 1;        // pixels per font pixel
    float char_spacing = 0; // font pixels added after each glyph (negative: closer)
    float line_spacing = 0; // font pixels added after each line
    std::uint32_t color = 0xffffffffu;
    model::UiHAlign halign = model::UiHAlign::Left;
    model::UiVAlign valign = model::UiVAlign::Top;
    bool single_line = true; // false: words wrap at the box's width
    bool snap_x = true;      // false: between pixels, for text that moves slowly
};

// Width of one line of UTF-8 text in pixels.
float text_width(std::string_view utf8, const UiTextStyle& style);
// Draws text aligned in `box`, cut at `clip`. Returns the height used.
float draw_text(UiDrawList& list, std::string_view utf8, const UiRect& box, const UiTextStyle& style,
                const UiRect& clip);

// Next code point of UTF-8 text at `pos` (advanced); U+FFFD for a bad sequence.
char32_t next_code_point(std::string_view utf8, std::size_t& pos);

} // namespace oe::render
