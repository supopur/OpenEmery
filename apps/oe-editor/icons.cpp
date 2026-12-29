#include "icons.hpp"

#include "engine_data.hpp"

#include <lunasvg.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <string>
#include <utility>

namespace oe::editor_app {
namespace {

// The files' canvas is 91.63 wide and the shapes keep to 71.83 of it.
constexpr float kCanvasPerShape = 91.63f / 71.83f;
constexpr std::size_t kMostPictures = 1024;

lunasvg::Document* document(const std::string& name) {
    static std::map<std::string, std::unique_ptr<lunasvg::Document>> documents;
    const auto [it, fresh] = documents.try_emplace(name);
    if (fresh) {
        std::ifstream in(viewer::engine_data_dir() / "OpenEmery/UI/Editor" / (name + ".svg"), std::ios::binary);
        const std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
        if (!text.empty()) {
            it->second = lunasvg::Document::loadFromData(text);
        }
        if (!it->second) {
            std::fprintf(stderr, "icon %s.svg cannot be read\n", name.c_str());
        }
    }
    return it->second.get();
}

// The place of a picture in the font atlas, made when first asked for.
bool picture(const char* name, int side, ImFontAtlasRect& out) {
    static std::map<std::pair<std::string, int>, ImFontAtlasRectId> pictures;
    ImFontAtlas& atlas = *ImGui::GetIO().Fonts;
    if (pictures.size() > kMostPictures) { // sizes that come and go, such as a panel being widened
        for (const auto& [key, id] : pictures) {
            atlas.RemoveCustomRect(id);
        }
        pictures.clear();
    }
    const auto [it, fresh] = pictures.try_emplace({name, side}, ImFontAtlasRectId_Invalid);
    if (!fresh && it->second != ImFontAtlasRectId_Invalid && atlas.GetCustomRect(it->second, &out)) {
        return true;
    }
    const lunasvg::Document* svg = document(it->first.first);
    if (!svg) {
        return false;
    }
    const lunasvg::Bitmap bitmap = svg->renderToBitmap(side, side);
    if (bitmap.isNull() || bitmap.width() != side || bitmap.height() != side) {
        return false;
    }
    it->second = atlas.AddCustomRect(side, side, &out);
    if (it->second == ImFontAtlasRectId_Invalid) {
        return false;
    }
    ImTextureData& texture = *atlas.TexData;
    for (int y = 0; y < side; ++y) {
        const std::uint8_t* from = bitmap.data() + static_cast<std::ptrdiff_t>(y) * bitmap.stride();
        auto* to = static_cast<std::uint8_t*>(texture.GetPixelsAt(out.x, out.y + y));
        for (int x = 0; x < side; ++x) {
            std::uint32_t argb = 0;
            std::memcpy(&argb, from + static_cast<std::ptrdiff_t>(x) * 4, 4);
            const auto alpha = static_cast<std::uint8_t>(argb >> 24);
            if (texture.Format == ImTextureFormat_Alpha8) {
                *to++ = alpha;
            } else {
                *to++ = 255, *to++ = 255, *to++ = 255, *to++ = alpha;
            }
        }
    }
    return true;
}

} // namespace

void draw_svg_icon(ImDrawList& draw, const char* name, ImVec2 centre, float radius, ImU32 colour) {
    const float density = std::max(1.0f, ImGui::GetIO().DisplayFramebufferScale.x);
    const int side = std::clamp(static_cast<int>(std::lround(2 * radius * kCanvasPerShape * density)), 1, 512);
    ImFontAtlasRect r;
    if (!picture(name, side, r)) {
        draw.AddRect({centre.x - radius, centre.y - radius}, {centre.x + radius, centre.y + radius}, colour);
        return;
    }
    // On whole pixels, so that straight strokes stay sharp.
    const float size = static_cast<float>(side) / density;
    const ImVec2 at{std::round((centre.x - size / 2) * density) / density, std::round((centre.y - size / 2) * density) / density};
    draw.AddImage(ImGui::GetIO().Fonts->TexRef, at, {at.x + size, at.y + size}, r.uv0, r.uv1, colour);
}

} // namespace oe::editor_app
