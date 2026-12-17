#include "oe/codec/legacy/soundtracks.hpp"

#include "oe/codec/legacy/xml.hpp"

namespace oe::codec::legacy {
namespace {

void collect(const model::PropertyNode& node, std::vector<model::Soundtrack>& out) {
    if (node.name == "soundtrack") {
        model::Soundtrack track;
        track.name = node.get_string("name").value_or("");
        for (const auto& child : node.children) {
            if (child.name != "music") {
                continue;
            }
            model::MusicPiece piece;
            piece.id = child.get_string("id").value_or("");
            piece.file = child.get_string("file").value_or("");
            piece.level = child.get_float("level").value_or(0.0f);
            piece.next = child.get_string("next").value_or("");
            for (const auto& t : child.children) {
                const auto target = t.get_float("target");
                if (t.name == "transition" && target) {
                    piece.transitions.push_back({*target, t.get_string("mode").value_or("") == "fade_sync"});
                }
            }
            if (!piece.file.empty()) {
                track.pieces.push_back(std::move(piece));
            }
        }
        if (!track.name.empty() && !track.pieces.empty()) {
            out.push_back(std::move(track));
        }
        return;
    }
    for (const auto& child : node.children) {
        collect(child, out);
    }
}

} // namespace

Result<std::vector<model::Soundtrack>> read_soundtracks(ByteView data) {
    const auto doc = read_legacy_xml(data);
    if (!doc) {
        return doc.error();
    }
    std::vector<model::Soundtrack> out;
    collect(doc->root, out);
    if (out.empty()) {
        return make_error("no <soundtrack> with a piece");
    }
    return out;
}

} // namespace oe::codec::legacy
