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

Result<std::vector<std::pair<std::string, std::string>>> read_command_samples(ByteView data) {
    const auto doc = read_legacy_xml(data);
    if (!doc) return doc.error();
    std::vector<std::pair<std::string, std::string>> out;
    for (const auto& root : doc->root.children) {
        for (const auto& command : root.children) {
            const auto name = command.get_string("name");
            if (command.name != "command" || !name || name->empty()) continue;
            for (const auto& sample : command.children) {
                const auto file = sample.get_string("file");
                if (sample.name == "sample" && file && !file->empty() && file->size() <= 255 &&
                    file->find_first_of("/\\:") == std::string::npos) {
                    out.emplace_back(*name, *file);
                }
            }
        }
    }
    return out;
}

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
