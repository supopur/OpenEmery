#pragma once
// Materials read from the mounted files, for previews.

#include "oe/codec/native/material.hpp"
#include "oe/materials/convert.hpp"
#include "oe/vfs/vfs.hpp"

#include <string>

namespace oe::editor_app {

// `files` must outlive what these return.
inline materials::FileReader file_reader(const vfs::Vfs& files) {
    return [&files](const std::string& path) { return files.read(path); };
}
inline codec::native::MaterialExists file_exists(const vfs::Vfs& files) {
    return [&files](const std::string& path) { return files.exists(path); };
}
inline Result<model::SurfaceMaterial> load_material(const vfs::Vfs& files, const std::string& path) {
    return codec::native::read_material(path, file_reader(files), file_exists(files));
}
inline materials::MaterialLookup material_lookup(const vfs::Vfs& files) {
    return [&files](const std::string& path) { return load_material(files, path); };
}

} // namespace oe::editor_app
