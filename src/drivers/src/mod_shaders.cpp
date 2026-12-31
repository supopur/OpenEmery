#include "oe/drivers/mod_shaders.hpp"

#include "oe/vfs/path.hpp"
#include "oe/vfs/vfs.hpp"
#include "shaders.generated.hpp"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <map>
#include <set>
#include <system_error>

namespace oe::drivers {
namespace {

constexpr std::uint32_t kPackMagic = 0x3253454fu; // "OES2"
constexpr std::uint32_t kSpirvMagic = 0x07230203u;
constexpr std::uint32_t kSpirvVersion = 0x00010000u; // glslangValidator -V
// The block a tone-mapping replacement may add (docs/modding/graphics.md "Time").
constexpr std::string_view kModFrameStage = "tonemap.frag";
constexpr std::string_view kModFrameKey = "uniform set 3 binding 1";
constexpr std::string_view kModFrameShape = "{mod_time@0:v4f32,mod_view@16:v4f32}";

BuiltinStage stage(std::string_view name, const shaders::ShaderCode& code, bool vertex) {
    return {name,          {code.spirv, code.spirv_size}, code.msl, code.samplers,
            code.storage_buffers, code.uniform_buffers,   vertex};
}

std::uint64_t fnv1a(ByteView data, std::uint64_t h = 0xcbf29ce484222325ull) {
    for (const std::uint8_t b : data) {
        h = (h ^ b) * 0x100000001b3ull;
    }
    return h;
}

// ---- SPIR-V interface ---------------------------------------------------------------------------

struct Interface {
    std::uint32_t execution_model = 0;
    std::map<std::string, std::string> resources; // "texture set 2 binding 0" -> shape
    std::set<std::uint32_t> capabilities;
    std::set<std::string> extensions;
};

struct Type {
    std::uint32_t op = 0;
    std::vector<std::uint32_t> words; // operands after the result id
};

struct Module {
    std::map<std::uint32_t, Type> types;
    std::map<std::uint32_t, std::uint32_t> constants;
    std::map<std::uint32_t, std::map<std::uint32_t, std::uint32_t>> decorations;
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::map<std::uint32_t, std::uint32_t>> members;
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::string> member_names;
    int steps = 0; // bounds the work on a module built to recurse

    bool decorated(std::uint32_t id, std::uint32_t decoration) const {
        const auto it = decorations.find(id);
        return it != decorations.end() && it->second.contains(decoration);
    }
    std::uint32_t decoration(std::uint32_t id, std::uint32_t key, std::uint32_t fallback = 0) const {
        const auto it = decorations.find(id);
        if (it == decorations.end()) {
            return fallback;
        }
        const auto value = it->second.find(key);
        return value == it->second.end() ? fallback : value->second;
    }

    std::string shape(std::uint32_t id, int depth = 0) {
        const auto it = types.find(id);
        if (it == types.end() || depth > 12 || ++steps > 4096) {
            return "?";
        }
        const Type& t = it->second;
        const auto word = [&](std::size_t i) { return i < t.words.size() ? t.words[i] : 0u; };
        switch (t.op) {
        case 20: return "b";
        case 21: return (word(1) ? "i" : "u") + std::to_string(word(0));
        case 22: return "f" + std::to_string(word(0));
        case 23: return "v" + std::to_string(word(1)) + shape(word(0), depth + 1);
        case 24: return "m" + std::to_string(word(1)) + shape(word(0), depth + 1);
        case 25: // image: dimension, depth, arrayed, multisampled, sampled
            return "image" + std::to_string(word(1)) + "." + std::to_string(word(2)) + "." +
                   std::to_string(word(3)) + "." + std::to_string(word(4)) + "." + std::to_string(word(5)) +
                   shape(word(0), depth + 1);
        case 27: return "sampled " + shape(word(0), depth + 1);
        case 28:
        case 29: {
            const std::string length =
                t.op == 28 ? std::to_string(constants.contains(word(1)) ? constants.at(word(1)) : 0) : "";
            return "a" + length + "*" + std::to_string(decoration(id, 6)) + "[" + shape(word(0), depth + 1) + "]";
        }
        case 30: {
            std::string out = "{";
            for (std::uint32_t m = 0; m < t.words.size(); ++m) {
                const auto name = member_names.find({id, m});
                const auto deco = members.find({id, m});
                if (m) {
                    out += ",";
                }
                out += name == member_names.end() ? std::string() : name->second;
                if (deco != members.end()) {
                    const auto at = [&](std::uint32_t key) {
                        const auto v = deco->second.find(key);
                        return v == deco->second.end() ? std::string() : std::to_string(v->second);
                    };
                    out += "@" + at(35);
                    if (deco->second.contains(4)) {
                        out += "rowmajor";
                    }
                    if (deco->second.contains(7)) {
                        out += "/" + at(7);
                    }
                }
                out += ":" + shape(t.words[m], depth + 1);
            }
            return out + "}";
        }
        default: return "?";
        }
    }

    bool read_only(std::uint32_t variable, std::uint32_t struct_type) const {
        if (decorated(variable, 24)) {
            return true;
        }
        const auto it = types.find(struct_type);
        if (it == types.end() || it->second.words.empty()) {
            return false;
        }
        for (std::uint32_t m = 0; m < it->second.words.size(); ++m) {
            const auto deco = members.find({struct_type, m});
            if (deco == members.end() || !deco->second.contains(24)) {
                return false;
            }
        }
        return true;
    }
};

std::string literal_string(std::span<const std::uint32_t> words) {
    std::string out;
    for (const std::uint32_t w : words) {
        for (int i = 0; i < 4; ++i) {
            const char c = static_cast<char>((w >> (8 * i)) & 0xff);
            if (!c) {
                return out;
            }
            out += c;
        }
    }
    return out;
}

Result<Interface> reflect(ByteView spirv) {
    if (spirv.size() < 20 || spirv.size() % 4 != 0) {
        return make_error("the SPIR-V is cut short");
    }
    std::vector<std::uint32_t> code(spirv.size() / 4);
    for (std::size_t i = 0; i < code.size(); ++i) {
        code[i] = std::uint32_t{spirv[i * 4]} | std::uint32_t{spirv[i * 4 + 1]} << 8 |
                  std::uint32_t{spirv[i * 4 + 2]} << 16 | std::uint32_t{spirv[i * 4 + 3]} << 24;
    }
    if (code[0] != kSpirvMagic) {
        return make_error("not SPIR-V");
    }
    if (code[1] != kSpirvVersion) {
        return make_error("SPIR-V version other than 1.0 (compile with tools/compile_mod_shaders.py)");
    }
    const std::uint32_t bound = code[3];
    if (bound == 0 || bound > 1u << 20) {
        return make_error("implausible SPIR-V id bound");
    }
    Module module;
    Interface out;
    struct Variable {
        std::uint32_t type, id, storage;
    };
    std::vector<Variable> variables;
    int entries = 0;
    int functions = 0;
    int open_functions = 0;
    for (std::size_t at = 5; at < code.size();) {
        const std::uint32_t count = code[at] >> 16, op = code[at] & 0xffff;
        if (count == 0 || count > code.size() - at) {
            return make_error("broken SPIR-V instruction");
        }
        const std::span<const std::uint32_t> a(code.data() + at + 1, count - 1);
        at += count;
        const auto need = [&](std::size_t n) { return a.size() >= n; };
        switch (op) {
        case 5: break;
        case 6:
            if (need(3)) {
                module.member_names[{a[0], a[1]}] = literal_string(a.subspan(2));
            }
            break;
        case 10: out.extensions.insert(literal_string(a)); break;
        case 14:
            if (!need(2) || a[0] != 0 || a[1] != 1) {
                return make_error("unsupported SPIR-V memory model");
            }
            break;
        case 15:
            if (!need(3) || literal_string(a.subspan(2)) != "main") {
                return make_error("the entry point must be main");
            }
            out.execution_model = a[0];
            ++entries;
            break;
        case 17:
            if (need(1)) {
                out.capabilities.insert(a[0]);
            }
            break;
        case 20:
        case 21:
        case 22:
        case 23:
        case 24:
        case 25:
        case 26:
        case 27:
        case 28:
        case 29:
        case 30:
            if (need(1)) {
                module.types[a[0]] = {op, {a.begin() + 1, a.end()}};
            }
            break;
        case 32: // pointer: result, storage class, pointee
            if (need(3)) {
                module.types[a[0]] = {op, {a[1], a[2]}};
            }
            break;
        case 43:
            if (need(3)) {
                module.constants[a[1]] = a[2];
            }
            break;
        case 59:
            if (need(3)) {
                variables.push_back({a[0], a[1], a[2]});
            }
            break;
        case 71:
            if (need(2)) {
                module.decorations[a[0]][a[1]] = a.size() > 2 ? a[2] : 0;
            }
            break;
        case 72:
            if (need(3)) {
                module.members[{a[0], a[1]}][a[2]] = a.size() > 3 ? a[3] : 0;
            }
            break;
        case 54: // OpFunction
            ++functions;
            ++open_functions;
            break;
        case 56: --open_functions; break; // OpFunctionEnd
        default: break;
        }
    }
    // A file cut between two instructions reads cleanly up to here.
    if (functions == 0 || open_functions != 0) {
        return make_error("the SPIR-V is cut short");
    }
    if (entries != 1) {
        return make_error("a shader needs exactly one entry point");
    }
    for (const Variable& v : variables) {
        if (v.storage == 6 || v.storage == 7) { // private and function locals
            continue;
        }
        const auto pointer = module.types.find(v.type);
        if (pointer == module.types.end() || pointer->second.op != 32 || pointer->second.words.size() < 2) {
            return make_error("broken SPIR-V variable type");
        }
        const std::uint32_t pointee = pointer->second.words[1];
        const auto type = module.types.find(pointee);
        const std::uint32_t type_op = type == module.types.end() ? 0 : type->second.op;
        std::string key;
        std::string shape;
        const auto bound_to = [&](const char* kind) {
            return std::string(kind) + " set " + std::to_string(module.decoration(v.id, 34)) + " binding " +
                   std::to_string(module.decoration(v.id, 33));
        };
        if (v.storage == 1 || v.storage == 3) {
            if (!module.decorated(v.id, 30)) {
                continue; // built-ins
            }
            key = std::string(v.storage == 1 ? "input" : "output") + " location " +
                  std::to_string(module.decoration(v.id, 30));
            shape = module.shape(pointee);
        } else if (v.storage == 0) {
            key = bound_to("texture");
            shape = module.shape(pointee);
            if (shape.find("sampled ") == std::string::npos) {
                return make_error(key + ": only combined samplers (sampler2D and so on) are supported");
            }
        } else if (v.storage == 2 || v.storage == 12) {
            const bool storage = v.storage == 12 || module.decorated(pointee, 3);
            if (type_op != 30) {
                return make_error("arrays of buffer blocks are not supported");
            }
            key = bound_to(storage ? "storage" : "uniform");
            shape = module.shape(pointee);
            if (storage && !module.read_only(v.id, pointee)) {
                shape += " writable";
            }
        } else {
            return make_error("uses a kind of resource that graphics stages do not have");
        }
        if (!out.resources.emplace(key, shape).second) {
            return make_error(key + " is declared twice");
        }
    }
    return out;
}

const std::map<std::string_view, Interface>& builtin_interfaces() {
    static const auto all = [] {
        std::map<std::string_view, Interface> out;
        for (const BuiltinStage& s : builtin_stages()) {
            if (auto i = reflect(s.spirv)) {
                out.emplace(s.name, std::move(*i));
            }
        }
        return out;
    }();
    return all;
}

Result<void> check_spirv(const BuiltinStage& builtin, const ModShader& shader) {
    const auto found = reflect(shader.spirv);
    if (!found) {
        return found.error();
    }
    const auto& all = builtin_interfaces();
    const auto engine = all.find(builtin.name);
    if (engine == all.end()) {
        return make_error("the engine's own stage could not be read");
    }
    if (found->execution_model != (builtin.vertex ? 0u : 4u)) {
        return make_error("is the wrong kind of shader for this stage");
    }
    std::set<std::uint32_t> capabilities{1, 50, 51}; // Shader, ImageQuery, DerivativeControl
    std::set<std::string> extensions;
    for (const auto& [name, i] : all) {
        capabilities.insert(i.capabilities.begin(), i.capabilities.end());
        extensions.insert(i.extensions.begin(), i.extensions.end());
    }
    for (const std::uint32_t c : found->capabilities) {
        if (!capabilities.contains(c)) {
            return make_error("needs SPIR-V capability " + std::to_string(c) + ", which the engine does not");
        }
    }
    for (const std::string& e : found->extensions) {
        if (!extensions.contains(e)) {
            return make_error("needs SPIR-V extension " + e + ", which the engine does not");
        }
    }
    bool mod_frame = false;
    for (const auto& [key, shape] : found->resources) {
        const auto own = engine->second.resources.find(key);
        if (own != engine->second.resources.end()) {
            // The ripple grid extends the old water block after its three original vectors.
            if (builtin.name == "water.frag" && key == "uniform set 3 binding 3" &&
                shape == "{water_params@0:v4f32,water_terrain@16:v4f32,water_terrain2@32:v4f32}") continue;
            if (own->second != shape) {
                return make_error(key + " does not match the engine's (names, types, offsets and order must be "
                                        "kept): " + shape + " instead of " + own->second);
            }
        } else if (builtin.name == kModFrameStage && key == kModFrameKey && shape == kModFrameShape) {
            mod_frame = true;
        } else {
            return make_error(key + " does not exist in the engine's " + std::string(builtin.name));
        }
    }
    // What the neighbouring stage and the render targets rely on must all be written.
    for (const auto& [key, shape] : engine->second.resources) {
        if (key.starts_with("output ") && !found->resources.contains(key)) {
            return make_error("does not write " + key);
        }
    }
    if (shader.uniform_buffers != builtin.uniform_buffers + (mod_frame ? 1u : 0u) ||
        shader.samplers != builtin.samplers || shader.storage_buffers != builtin.storage_buffers) {
        return make_error("was built for other resource counts: rebuild it");
    }
    return {};
}

// Metal runs this text, not the SPIR-V. It cannot be proven to be the same program; it can be held
// to the same resources.
Result<void> check_msl(const ModShader& shader) {
    const std::string& text = shader.msl;
    if (text.find('\0') != std::string::npos || text.find("main0") == std::string::npos) {
        return make_error("the Metal source is broken");
    }
    if (text.find("[[kernel]]") != std::string::npos || text.find("kernel ") != std::string::npos) {
        return make_error("the Metal source has a compute function");
    }
    const std::uint32_t buffers = shader.uniform_buffers + shader.storage_buffers;
    const std::pair<std::string_view, std::uint32_t> limits[] = {
        {"[[buffer(", buffers}, {"[[texture(", shader.samplers}, {"[[sampler(", shader.samplers}};
    for (const auto& [attribute, limit] : limits) {
        for (std::size_t at = text.find(attribute); at != std::string::npos;
             at = text.find(attribute, at + 1)) {
            std::size_t i = at + attribute.size();
            std::uint32_t index = 0;
            bool digits = false;
            while (i < text.size() && text[i] >= '0' && text[i] <= '9' && index < 1000) {
                index = index * 10 + static_cast<std::uint32_t>(text[i++] - '0');
                digits = true;
            }
            if (!digits || index >= limit) {
                return make_error("the Metal source binds " + std::string(attribute.substr(2)) +
                                  "...) beyond the engine's");
            }
        }
    }
    // Every bound buffer is a uniform block or a read-only storage buffer: none may be writable.
    // (The parameter is the text since the last comma or bracket before the attribute.)
    for (std::size_t at = text.find("[[buffer("); at != std::string::npos; at = text.find("[[buffer(", at + 1)) {
        const std::size_t from = text.find_last_of(",(", at);
        const std::size_t begin = from == std::string::npos ? 0 : from;
        const std::string_view parameter = std::string_view(text).substr(begin, at - begin);
        if (parameter.find("constant ") == std::string_view::npos &&
            parameter.find("const device ") == std::string_view::npos &&
            parameter.find("device const ") == std::string_view::npos) {
            return make_error("the Metal source has a writable buffer");
        }
    }
    return {};
}

} // namespace

std::span<const BuiltinStage> builtin_stages() {
    // Every *.vert and *.frag of src/drivers/shaders; a test compares this list with the folder.
    static const BuiltinStage kStages[] = {
        stage("bloom_down.frag", shaders::kBloomDownFrag, false),
        stage("bloom_up.frag", shaders::kBloomUpFrag, false),
        stage("corona.frag", shaders::kCoronaFrag, false),
        stage("corona.vert", shaders::kCoronaVert, true),
        stage("corona_bloom.frag", shaders::kCoronaBloomFrag, false),
        stage("depth_only.frag", shaders::kDepthOnlyFrag, false),
        stage("detail.frag", shaders::kDetailFrag, false),
        stage("fog_light.frag", shaders::kFogLightFrag, false),
        stage("fullscreen.vert", shaders::kFullscreenVert, true),
        stage("ground.frag", shaders::kGroundFrag, false),
        stage("ground_blend.frag", shaders::kGroundBlendFrag, false),
        stage("lamp_bake.frag", shaders::kLampBakeFrag, false),
        stage("lens_bright.frag", shaders::kLensBrightFrag, false),
        stage("lens_composite.frag", shaders::kLensCompositeFrag, false),
        stage("lens_fill.frag", shaders::kLensFillFrag, false),
        stage("lens_flare.frag", shaders::kLensFlareFrag, false),
        stage("lens_gather.frag", shaders::kLensGatherFrag, false),
        stage("lens_half.frag", shaders::kLensHalfFrag, false),
        stage("lens_motion.frag", shaders::kLensMotionFrag, false),
        stage("lens_optics.frag", shaders::kLensOpticsFrag, false),
        stage("lens_tile.frag", shaders::kLensTileFrag, false),
        stage("light_glow.frag", shaders::kLightGlowFrag, false),
        stage("light_poly.frag", shaders::kLightPolyFrag, false),
        stage("light_poly.vert", shaders::kLightPolyVert, true),
        stage("mesh.frag", shaders::kMeshFrag, false),
        stage("mesh.vert", shaders::kMeshVert, true),
        stage("mesh_alpha.frag", shaders::kMeshAlphaFrag, false),
        stage("mesh_overlay.frag", shaders::kMeshOverlayFrag, false),
        stage("overlay.vert", shaders::kOverlayVert, true),
        stage("particles.frag", shaders::kParticlesFrag, false),
        stage("particles.vert", shaders::kParticlesVert, true),
        stage("precip.frag", shaders::kPrecipFrag, false),
        stage("precip.vert", shaders::kPrecipVert, true),
        stage("precip_far.frag", shaders::kPrecipFarFrag, false),
        stage("precip_far_composite.frag", shaders::kPrecipFarCompositeFrag, false),
        stage("precip_splash.frag", shaders::kPrecipSplashFrag, false),
        stage("precip_splash.vert", shaders::kPrecipSplashVert, true),
        stage("prepass_alpha.frag", shaders::kPrepassAlphaFrag, false),
        stage("shadow.frag", shaders::kShadowFrag, false),
        stage("shadow.vert", shaders::kShadowVert, true),
        stage("shadow_alpha.frag", shaders::kShadowAlphaFrag, false),
        stage("shadow_skinned.vert", shaders::kShadowSkinnedVert, true),
        stage("skinned.vert", shaders::kSkinnedVert, true),
        stage("sky.frag", shaders::kSkyFrag, false),
        stage("sky_map.frag", shaders::kSkyMapFrag, false),
        stage("smaa_blend.frag", shaders::kSmaaBlendFrag, false),
        stage("smaa_edges.frag", shaders::kSmaaEdgesFrag, false),
        stage("smaa_weights.frag", shaders::kSmaaWeightsFrag, false),
        stage("ssr_composite.frag", shaders::kSsrCompositeFrag, false),
        stage("ssr_resolve.frag", shaders::kSsrResolveFrag, false),
        stage("ssr_trace.frag", shaders::kSsrTraceFrag, false),
        stage("target_highlight.frag", shaders::kTargetHighlightFrag, false),
        stage("tonemap.frag", shaders::kTonemapFrag, false),
        stage("ui.frag", shaders::kUiFrag, false),
        stage("ui.vert", shaders::kUiVert, true),
        stage("upscale.frag", shaders::kUpscaleFrag, false),
        stage("water.frag", shaders::kWaterFrag, false),
    };
    return kStages;
}

const BuiltinStage* find_builtin_stage(std::string_view name) {
    for (const BuiltinStage& s : builtin_stages()) {
        if (s.name == name) {
            return &s;
        }
    }
    return nullptr;
}

Bytes pack_mod_shader(const ModShader& shader, std::uint32_t version) {
    Bytes out;
    const auto put = [&](std::uint64_t v, int bytes) {
        for (int i = 0; i < bytes; ++i) {
            out.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
        }
    };
    const ByteView msl(reinterpret_cast<const std::uint8_t*>(shader.msl.data()), shader.msl.size());
    put(kPackMagic, 4);
    put(version, 4);
    put(shader.samplers, 4);
    put(shader.storage_buffers, 4);
    put(shader.uniform_buffers, 4);
    put(shader.spirv.size(), 4);
    put(shader.msl.size(), 4);
    put(0, 4); // reserved
    put(fnv1a(msl, fnv1a(shader.spirv)), 8);
    out.insert(out.end(), shader.spirv.begin(), shader.spirv.end());
    out.insert(out.end(), msl.begin(), msl.end());
    return out;
}

Result<ModShader> parse_mod_shader(std::string_view name, ByteView file) {
    const BuiltinStage* builtin = find_builtin_stage(name);
    if (!builtin) {
        return make_error("is not a stage of the engine");
    }
    if (file.size() > kMaxModShaderBytes) {
        return make_error("is larger than 8 MiB");
    }
    ByteReader reader(file);
    const auto magic = reader.u32();
    if (magic == 0x3153454fu) {
        return make_error("was built for an older engine: rebuild it with tools/compile_mod_shaders.py");
    }
    const auto version = reader.u32();
    if (!magic || *magic != kPackMagic || !version) {
        return make_error("is not a shader pack");
    }
    if (*version != kModInterfaceVersion) {
        return make_error("was built for shader interface " + std::to_string(*version) + ", this engine has " +
                          std::to_string(kModInterfaceVersion) + ": rebuild it");
    }
    ModShader out;
    out.stage = std::string(name);
    const auto samplers = reader.u32();
    const auto storage = reader.u32();
    const auto uniforms = reader.u32();
    const auto binary = reader.u32();
    const auto source = reader.u32();
    const auto reserved = reader.u32();
    const auto checksum = reader.u64();
    if (!samplers || !storage || !uniforms || !binary || !source || !reserved || !checksum || *binary == 0 ||
        *source == 0 || std::uint64_t{*binary} + *source != reader.remaining()) {
        return make_error("is cut short or has wrong sizes");
    }
    if (*samplers > 16 || *storage > 8 || *uniforms > 4) {
        return make_error("asks for more resources than a stage can have");
    }
    out.samplers = *samplers;
    out.storage_buffers = *storage;
    out.uniform_buffers = *uniforms;
    const auto spirv = reader.bytes(*binary);
    const auto msl = reader.bytes(*source);
    if (!spirv || !msl || fnv1a(*msl, fnv1a(*spirv)) != *checksum) {
        return make_error("is damaged (checksum)");
    }
    out.spirv.assign(spirv->begin(), spirv->end());
    out.msl.assign(reinterpret_cast<const char*>(msl->data()), msl->size());
    if (auto r = check_spirv(*builtin, out); !r) {
        return r.error();
    }
    if (auto r = check_msl(out); !r) {
        return r.error();
    }
    return out;
}

std::vector<ModShaderCandidate> find_mod_shaders(const vfs::Vfs& files) {
    std::vector<ModShaderCandidate> out;
    for (std::size_t m = files.mount_count(); m-- > 0;) {
        const vfs::Mount& mount = files.mount(m);
        ModShaderCandidate candidate;
        candidate.mod = mount.folder_name().empty() ? "mount " + std::to_string(m) : mount.folder_name();
        for (const BuiltinStage& s : builtin_stages()) {
            const std::string key =
                vfs::fold_case(vfs::normalize("OpenEmery/Shaders/" + std::string(s.name) + ".oes"));
            if (!mount.find(key)) {
                continue;
            }
            candidate.files.push_back({std::string(s.name), mount.read_limited(key, kMaxModShaderBytes)});
        }
        if (!candidate.files.empty()) {
            out.push_back(std::move(candidate));
        }
    }
    return out;
}

std::string describe(const ModShaderMessage& message) {
    std::string out = "mod '" + message.mod + "'";
    if (!message.stage.empty()) {
        out += ", " + message.stage;
    }
    return out + ": " + message.text;
}

const ModShaderSet::Stage* ModShaderSet::find(std::string_view name) const {
    for (const Stage& s : stages) {
        if (s.shader.stage == name) {
            return &s;
        }
    }
    return nullptr;
}

ModShaderSet select_mod_shaders(const std::vector<ModShaderCandidate>& mods,
                                const std::function<bool(const std::string&)>& trusted) {
    ModShaderSet out;
    for (const ModShaderCandidate& mod : mods) {
        out.mods.push_back(mod.mod);
        if (!trusted(mod.mod)) {
            out.messages.push_back({mod.mod, "", "has shaders that you have not allowed; they are not used", true});
            continue;
        }
        std::vector<ModShaderSet::Stage> accepted;
        bool usable = true;
        for (const auto& file : mod.files) {
            Result<ModShader> parsed = file.data ? parse_mod_shader(file.stage, *file.data)
                                                 : Result<ModShader>(file.data.error());
            if (!parsed) {
                out.messages.push_back({mod.mod, file.stage, parsed.error().message, true});
                usable = false;
                continue;
            }
            if (const auto* taken = out.find(file.stage)) {
                out.messages.push_back(
                    {mod.mod, file.stage, "mod '" + taken->mod + "' above already replaces this stage", true});
                usable = false;
                continue;
            }
            accepted.push_back({mod.mod, std::move(*parsed)});
        }
        if (!usable) {
            out.messages.push_back(
                {mod.mod, "", "none of its shaders are used (a mod's shaders work together or not at all)", true});
            continue;
        }
        out.messages.push_back({mod.mod, "", std::to_string(accepted.size()) + " shader(s) in use", false});
        for (auto& s : accepted) {
            out.stages.push_back(std::move(s));
        }
    }
    return out;
}

std::vector<std::string> read_trusted_mods(const std::filesystem::path& file) {
    std::vector<std::string> out;
    std::ifstream in(file, std::ios::binary);
    std::string line;
    while (out.size() < 1000 && std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (!line.empty()) {
            out.push_back(line);
        }
    }
    return out;
}

Result<void> write_trusted_mods(const std::filesystem::path& file, const std::vector<std::string>& mods) {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    for (const std::string& mod : mods) {
        out << mod << '\n';
    }
    out.close();
    if (!out) {
        return make_error("cannot write the list of trusted shader mods");
    }
    return {};
}

ModShaderGuard::ModShaderGuard(std::filesystem::path marker) : marker_(std::move(marker)) {}

bool ModShaderGuard::died_before() const {
    std::error_code ec;
    return !marker_.empty() && std::filesystem::exists(marker_, ec);
}

void ModShaderGuard::start() {
    if (marker_.empty()) {
        return;
    }
    std::ofstream out(marker_, std::ios::binary | std::ios::trunc);
    out << "mod shaders were running\n";
    armed_ = out.good();
}

void ModShaderGuard::stop() {
    if (armed_) {
        std::error_code ec;
        std::filesystem::remove(marker_, ec);
        armed_ = false;
    }
}

void ModShaderGuard::clear() {
    std::error_code ec;
    if (!marker_.empty()) {
        std::filesystem::remove(marker_, ec);
    }
    armed_ = false;
}

} // namespace oe::drivers
