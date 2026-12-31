#include "script_syntax.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <unordered_map>

namespace oe::script::native {

bool is_ident_start(char c) {
    return std::isalpha(static_cast<unsigned char>(c)) || c == '_';
}

bool is_ident_char(char c) {
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
}

// ---------------------------------------------------------------------------
// Built-in & legacy API type catalog (used to disambiguate declarations from
// expressions cleanly and unambiguously).
// ---------------------------------------------------------------------------

const std::unordered_set<std::string_view>& builtin_type_keywords() {
    static const std::unordered_set<std::string_view> kSet = {
        "void",   "bool",   "char",   "short", "int",      "long",
        "float",  "double", "signed", "unsigned", "size_t",
    };
    return kSet;
}

const std::unordered_set<std::string_view>& legacy_api_types() {
    static const std::unordered_set<std::string_view> kSet = {
        // Classes / structs / unions
        "Actor",          "CommandScript",    "Vector",           "GameObject",
        "OpenHouse",      "MoveResult",       "FireObject",       "ActionParameters",
        "ActionCallback", "ActorList",        "GameObjectList",   "PersonList",
        "VehicleList",    "FireObjectList",   "OpenHouseList",    "PathList",
        "SpawnPointList", "MissionScoring",   "MissionScript",    "Path",
        "Person",         "ScriptSerializer", "SpawnPoint",       "Vehicle",
        "GameDialog",     "EditorScript",     "SDialog",          "SDialogEvent",
        // Enums
        "ActionInsertMode",      "ActorType",            "TargetPoint",
        "TerrainClass",          "CommandGroup",         "CommandRestriction",
        "CommandRestriction2",   "CommandPossibleExists","CommandFirehoseNeed",
        "MoveMode",              "EquipmentType",        "GameObjectType",
        "FloorPlacement",        "PhysicCollisionMode",  "EnergyType",
        "ObjectFlag",            "ObjectBurnStatus",     "TrafficLightType",
        "BlinkerLightType",      "HaltType",             "ContaminationType",
        "OrderGroupID",          "MissionState",         "ActionCallbackResult",
        "PathFinishedAction",    "MoveCollCheck",        "PathType",
        "PersonState",           "InjuryReason",         "PersonRole",
        "PersonGender",          "PersonBehaviour",      "PersonType",
        "VehicleType",           "DoorActionType",       "GameMode",
        "ETEditMode",            "ScriptResult",         "SDialogEventId",
    };
    return kSet;
}

const std::unordered_set<std::string_view>& legacy_api_qualified_types() {
    static const std::unordered_set<std::string_view> kSet = {
        "Process::ProcessPriority", "OEAction::ActionState",  "OECallout::Urgency",
        "OEEffect::EffectKind",     "OEFire::FireClass",      "OEFire::Agent",
        "OEPolice::LongGun",        "OEPolice::ArrestResist", "OEPolice::ArrestOutcome",
        "OEPolice::ArrestFail",     "OEPolice::Struggle",     "OEPolice::RiotKind",
        "OEQuery::Kind",            "OETraffic::RoadUser",    "OETraffic::SignalMode",
        "OETraffic::SignalStep",    "OEUI::Anchor",           "OEUI::Part",
        "Mission::MissionScoring",
    };
    return kSet;
}

const std::unordered_set<std::string_view>& legacy_enum_types() {
    static const std::unordered_set<std::string_view> kSet = {
        "ActionInsertMode",      "ActorType",            "TargetPoint",
        "TerrainClass",          "CommandGroup",         "CommandRestriction",
        "CommandRestriction2",   "CommandPossibleExists","CommandFirehoseNeed",
        "MoveMode",              "EquipmentType",        "GameObjectType",
        "FloorPlacement",        "PhysicCollisionMode",  "EnergyType",
        "ObjectFlag",            "ObjectBurnStatus",     "TrafficLightType",
        "BlinkerLightType",      "HaltType",             "ContaminationType",
        "OrderGroupID",          "MissionState",         "ActionCallbackResult",
        "PathFinishedAction",    "MoveCollCheck",        "PathType",
        "PersonState",           "InjuryReason",         "PersonRole",
        "PersonGender",          "PersonBehaviour",      "PersonType",
        "VehicleType",           "DoorActionType",       "GameMode",
        "ETEditMode",            "ScriptResult",         "SDialogEventId",
        "Process::ProcessPriority", "OEAction::ActionState",  "OECallout::Urgency",
        "OEEffect::EffectKind",     "OEFire::FireClass",      "OEFire::Agent",
        "OEPolice::LongGun",        "OEPolice::ArrestResist", "OEPolice::ArrestOutcome",
        "OEPolice::ArrestFail",     "OEPolice::Struggle",     "OEPolice::RiotKind",
        "OEQuery::Kind",            "OETraffic::RoadUser",    "OETraffic::SignalMode",
        "OETraffic::SignalStep",    "OEUI::Anchor",           "OEUI::Part",
    };
    return kSet;
}

// The bytes of a literal's contents (without quotes) as CINT reads them (quote.cxx,
// G__string2string / G__strip_singlequotation). Unlike C++, `\a` and unknown escapes are
// the character itself.
std::string cint_unescape(std::string_view body) {
    std::string out;
    out.reserve(body.size());
    for (std::size_t i = 0; i < body.size(); ++i) {
        if (body[i] != '\\' || i + 1 >= body.size()) {
            out += body[i];
            continue;
        }
        const char e = body[++i];
        switch (e) {
        case 'b': out += '\b'; break;
        case 'f': out += '\f'; break;
        case 'n': out += '\n'; break;
        case 'r': out += '\r'; break;
        case 't': out += '\t'; break;
        case 'v': out += '\v'; break;
        case 'x':
        case 'X': {
            unsigned value = 0;
            while (i + 1 < body.size() && std::isxdigit(static_cast<unsigned char>(body[i + 1]))) {
                const char h = body[++i];
                value = value * 16 +
                        static_cast<unsigned>(std::isdigit(static_cast<unsigned char>(h)) ? h - '0'
                                                                                         : (h | 0x20) - 'a' + 10);
            }
            out += static_cast<char>(value & 0xffu);
            break;
        }
        case '\n': break;
        default:
            if (e >= '0' && e <= '7') {
                unsigned value = static_cast<unsigned>(e - '0');
                for (int k = 0; k < 2 && i + 1 < body.size() && body[i + 1] >= '0' && body[i + 1] <= '7'; ++k) {
                    value = value * 8 + static_cast<unsigned>(body[++i] - '0');
                }
                out += static_cast<char>(value & 0xffu);
            } else {
                out += e;
            }
            break;
        }
    }
    return out;
}

std::string_view literal_body(std::string_view token, char quote) {
    if (!token.empty() && token.front() == quote) token.remove_prefix(1);
    if (!token.empty() && token.back() == quote) token.remove_suffix(1);
    return token;
}

// Names a script variable may have in CINT but not in C++.
bool is_cpp_keyword(std::string_view name) {
    static const std::unordered_set<std::string_view> kSet = {
        "alignas", "alignof", "and", "and_eq", "asm", "auto", "bitand", "bitor", "bool", "break",
        "case", "catch", "char", "class", "compl", "concept", "const", "consteval", "constexpr",
        "constinit", "const_cast", "continue", "co_await", "co_return", "co_yield", "decltype",
        "default", "delete", "do", "double", "dynamic_cast", "else", "enum", "explicit", "export",
        "extern", "false", "float", "for", "friend", "goto", "if", "inline", "int", "long",
        "mutable", "namespace", "new", "noexcept", "not", "not_eq", "nullptr", "operator", "or",
        "or_eq", "private", "protected", "public", "register", "reinterpret_cast", "requires",
        "return", "short", "signed", "sizeof", "static", "static_assert", "static_cast", "struct",
        "switch", "template", "this", "thread_local", "throw", "true", "try", "typedef", "typeid",
        "typename", "union", "unsigned", "using", "virtual", "void", "volatile", "wchar_t",
        "while", "xor", "xor_eq",
    };
    return kSet.contains(name);
}

const std::unordered_set<std::string_view>& legacy_api_namespaces() {
    static const std::unordered_set<std::string_view> kSet = {
        "Game", "Mission", "System", "Math", "Audio", "Camera", "Process", "Commands", "Input",
        "ScriptInterface", "Weather", "OE", "OEAction", "OEAerial", "OECallout", "OECamera",
        "OEConfig", "OEDamage", "OEData", "OEEconomy", "OEEffect", "OEEvent", "OEFire", "OEHook",
        "OEHose", "OEInput", "OELights", "OELook", "OEMap", "OEMarkers", "OEAnimation",
        "OEPhysics", "OEPlayers", "OEPolice", "OEProfile", "OEQuery", "OERules", "OEScene",
        "OETags", "OETimer", "OETraffic", "OETrapped", "OEUI", "OEUnit", "OEVehicle", "OEWater",
        "OEWeather",
    };
    return kSet;
}

namespace {

// Names a script macro must not redefine: the script then stays in CINT.
bool is_reserved_macro_name(std::string_view name) {
    return is_cpp_keyword(name) || legacy_api_namespaces().contains(name) ||
           legacy_api_types().contains(name) || name.starts_with("_") || name == "std" ||
           name == "size_t" || name == "NULL" || name == "object" || name == "snprintf" ||
           name == "StrCompare" || name == "StrFind" || name == "PROCESS_ID";
}

// ---------------------------------------------------------------------------
// Lexer (handles C/C++ tokens + #ifdef OPENEMERY / #line / #pragma / #define)
// ---------------------------------------------------------------------------

using MacroTable = std::unordered_map<std::string, std::vector<Token>>;

void push_expanded(std::vector<Token>& out, Token token, const MacroTable& macros,
                   std::unordered_set<std::string>& active_names) {
    const auto it = token.kind == TokKind::Ident ? macros.find(token.text) : macros.end();
    if (it == macros.end() || active_names.contains(token.text) || out.size() > 2'000'000) {
        out.push_back(std::move(token));
        return;
    }
    const std::string name = token.text;
    active_names.insert(name);
    for (Token t : it->second) {
        t.line = token.line;
        push_expanded(out, std::move(t), macros, active_names);
    }
    active_names.erase(name);
}

} // namespace

LexResult lex_script(std::string_view src) {
    LexResult out;
    std::size_t i = 0;
    const std::size_t n = src.size();
    int line = 1;
    bool at_line_start = true;

    struct CondState {
        bool parent_active = true;
        bool this_active = true;
        bool taken = false;
    };
    std::vector<CondState> conds;
    std::unordered_set<std::string> defined_macros = {"OPENEMERY"};
    MacroTable macros;
    auto push = [&](TokKind kind, std::string text) {
        std::unordered_set<std::string> active_names;
        push_expanded(out.tokens, Token{kind, std::move(text), line}, macros, active_names);
    };
    auto active = [&]() -> bool { return conds.empty() ? true : conds.back().this_active; };

    while (i < n) {
        char c = src[i];
        if (c == '\n') {
            ++line;
            ++i;
            at_line_start = true;
            continue;
        }
        if (c == '\r' || c == ' ' || c == '\t' || c == '\f' || c == '\v') {
            ++i;
            continue;
        }
        // Comments
        if (c == '/' && i + 1 < n && src[i + 1] == '/') {
            while (i < n && src[i] != '\n') ++i;
            continue;
        }
        if (c == '/' && i + 1 < n && src[i + 1] == '*') {
            i += 2;
            while (i + 1 < n && !(src[i] == '*' && src[i + 1] == '/')) {
                if (src[i] == '\n') ++line;
                ++i;
            }
            if (i + 1 < n) i += 2;
            continue;
        }
        // Preprocessor directives at start of line
        if (c == '#' && at_line_start) {
            std::size_t start = i + 1;
            std::size_t end = start;
            while (end < n && src[end] != '\n') {
                if (src[end] == '\\' && end + 1 < n && src[end + 1] == '\n') {
                    ++line;
                    end += 2;
                    continue;
                }
                ++end;
            }
            std::string_view dir = src.substr(start, end - start);
            i = end;
            while (!dir.empty() && (dir.front() == ' ' || dir.front() == '\t')) dir.remove_prefix(1);
            std::size_t kw_end = 0;
            while (kw_end < dir.size() && is_ident_char(dir[kw_end])) ++kw_end;
            const std::string_view kw = dir.substr(0, kw_end);
            std::string_view rest = dir.substr(kw_end);
            while (!rest.empty() && (rest.front() == ' ' || rest.front() == '\t')) rest.remove_prefix(1);

            if (kw == "line") {
                int ln = 0;
                std::size_t p = 0;
                while (p < rest.size() && std::isdigit(static_cast<unsigned char>(rest[p]))) {
                    ln = ln * 10 + (rest[p] - '0');
                    ++p;
                }
                if (ln > 0) line = ln - 1; // trailing \n increments it to ln
            } else if (kw == "ifdef" || kw == "ifndef") {
                std::size_t id_end = 0;
                while (id_end < rest.size() && is_ident_char(rest[id_end])) ++id_end;
                std::string name(rest.substr(0, id_end));
                bool is_def = defined_macros.contains(name);
                bool cond = (kw == "ifdef") ? is_def : !is_def;
                bool parent = active();
                conds.push_back(CondState{parent, parent && cond, cond});
            } else if (kw == "if") {
                bool cond = (rest.find("OPENEMERY") != std::string_view::npos) ||
                            (!rest.empty() && rest.front() == '1');
                if (rest.starts_with("0")) cond = false;
                bool parent = active();
                conds.push_back(CondState{parent, parent && cond, cond});
            } else if (kw == "else") {
                if (!conds.empty()) {
                    auto& st = conds.back();
                    st.this_active = st.parent_active && !st.taken;
                    st.taken = true;
                }
            } else if (kw == "elif") {
                if (!conds.empty()) {
                    auto& st = conds.back();
                    bool cond = !rest.empty() && rest.front() == '1';
                    st.this_active = st.parent_active && !st.taken && cond;
                    if (cond) st.taken = true;
                }
            } else if (kw == "endif") {
                if (!conds.empty()) conds.pop_back();
            } else if (kw == "define" && active()) {
                std::size_t id_end = 0;
                while (id_end < rest.size() && is_ident_char(rest[id_end])) ++id_end;
                if (id_end > 0) {
                    std::string name(rest.substr(0, id_end));
                    defined_macros.insert(name);
                    if (is_reserved_macro_name(name)) {
                        out.unsupported = "macro redefines '" + name + "'";
                    } else if (id_end < rest.size() && rest[id_end] == '(') {
                        out.unsupported = "function-like macro '" + name + "'";
                    } else {
                        std::string body(rest.substr(id_end));
                        for (std::size_t p = 0; (p = body.find("\\\n", p)) != std::string::npos;) {
                            body.replace(p, 2, " ");
                        }
                        LexResult lexed = lex_script(body);
                        if (!lexed.tokens.empty()) lexed.tokens.pop_back(); // End
                        macros[name] = std::move(lexed.tokens);
                    }
                }
            } else if (kw == "undef" && active()) {
                std::size_t id_end = 0;
                while (id_end < rest.size() && is_ident_char(rest[id_end])) ++id_end;
                defined_macros.erase(std::string(rest.substr(0, id_end)));
                macros.erase(std::string(rest.substr(0, id_end)));
            }
            // #pragma, #include (already handled by runtime header) ignored.
            continue;
        }

        at_line_start = false;

        if (!active()) {
            // Skip tokens inside inactive #ifdef branches, preserving quotes & lines.
            if (c == '"' || c == '\'') {
                char q = c;
                ++i;
                while (i < n && src[i] != q && src[i] != '\n') {
                    if (src[i] == '\\' && i + 1 < n) ++i;
                    ++i;
                }
                if (i < n && src[i] == q) ++i;
            } else {
                ++i;
            }
            continue;
        }

        // Identifiers
        if (is_ident_start(c)) {
            std::size_t start = i;
            while (i < n && is_ident_char(src[i])) ++i;
            push(TokKind::Ident, std::string(src.substr(start, i - start)));
            continue;
        }

        // String literal
        if (c == '"') {
            std::size_t start = i++;
            while (i < n && src[i] != '"' && src[i] != '\n') {
                if (src[i] == '\\' && i + 1 < n) ++i;
                ++i;
            }
            if (i < n && src[i] == '"') ++i;
            push(TokKind::StrLit, std::string(src.substr(start, i - start)));
            continue;
        }

        // Char literal
        if (c == '\'') {
            std::size_t start = i++;
            while (i < n && src[i] != '\'' && src[i] != '\n') {
                if (src[i] == '\\' && i + 1 < n) ++i;
                ++i;
            }
            if (i < n && src[i] == '\'') ++i;
            push(TokKind::CharLit, std::string(src.substr(start, i - start)));
            continue;
        }

        // Numbers (int or float, including leading `.5f`)
        if (std::isdigit(static_cast<unsigned char>(c)) ||
            (c == '.' && i + 1 < n && std::isdigit(static_cast<unsigned char>(src[i + 1])))) {
            std::size_t start = i;
            bool is_float = (c == '.');
            if (c == '0' && i + 1 < n && (src[i + 1] == 'x' || src[i + 1] == 'X')) {
                i += 2;
                while (i < n && std::isxdigit(static_cast<unsigned char>(src[i]))) ++i;
            } else {
                while (i < n && std::isdigit(static_cast<unsigned char>(src[i]))) ++i;
                if (i < n && src[i] == '.') {
                    is_float = true;
                    ++i;
                    while (i < n && std::isdigit(static_cast<unsigned char>(src[i]))) ++i;
                }
                if (i < n && (src[i] == 'e' || src[i] == 'E')) {
                    is_float = true;
                    ++i;
                    if (i < n && (src[i] == '+' || src[i] == '-')) ++i;
                    while (i < n && std::isdigit(static_cast<unsigned char>(src[i]))) ++i;
                }
            }
            while (i < n && (src[i] == 'f' || src[i] == 'F' || src[i] == 'u' || src[i] == 'U' ||
                             src[i] == 'l' || src[i] == 'L')) {
                if (src[i] == 'f' || src[i] == 'F') is_float = true;
                ++i;
            }
            std::string number(src.substr(start, i - start));
            const bool hex = number.size() > 1 && (number[1] == 'x' || number[1] == 'X');
            if (const std::size_t f = number.find_first_of("fF");
                !hex && f != std::string::npos && number.find_first_of(".eE") == std::string::npos) {
                number.insert(f, ".0");
            }
            out.tokens.push_back({is_float ? TokKind::FloatLit : TokKind::IntLit, std::move(number), line});
            continue;
        }

        // Multi-char punctuation
        if (i + 2 < n) {
            std::string_view tri = src.substr(i, 3);
            if (tri == "..." || tri == "<<=" || tri == ">>=") {
                out.tokens.push_back({TokKind::Punct, std::string(tri), line});
                i += 3;
                continue;
            }
        }
        if (i + 1 < n) {
            std::string_view bi = src.substr(i, 2);
            if (bi == "::" || bi == "->" || bi == "++" || bi == "--" || bi == "<=" || bi == ">=" ||
                bi == "==" || bi == "!=" || bi == "&&" || bi == "||" || bi == "<<" || bi == ">>" ||
                bi == "+=" || bi == "-=" || bi == "*=" || bi == "/=" || bi == "%=" || bi == "&=" ||
                bi == "|=" || bi == "^=") {
                out.tokens.push_back({TokKind::Punct, std::string(bi), line});
                i += 2;
                continue;
            }
        }
        out.tokens.push_back({TokKind::Punct, std::string(1, c), line});
        ++i;
    }

    out.tokens.push_back({TokKind::End, "", line});
    return out;
}

std::size_t find_matching(const std::vector<Token>& toks, std::size_t open_idx,
                          std::string_view open_ch, std::string_view close_ch) {
    int depth = 0;
    for (std::size_t i = open_idx; i < toks.size(); ++i) {
        if (toks[i].kind == TokKind::Punct) {
            if (toks[i].text == open_ch) ++depth;
            else if (toks[i].text == close_ch && --depth == 0) return i;
        }
    }
    return toks.size();
}

namespace {

std::string join_tokens_raw(const std::vector<Token>& toks, std::size_t a, std::size_t b) {
    std::string out;
    for (std::size_t i = a; i < b && i < toks.size(); ++i) {
        if (!out.empty() && toks[i].text != "," && toks[i].text != ";" && toks[i].text != ")" &&
            toks[i].text != "]" && toks[i].text != "::" && toks[i - 1].text != "::" &&
            toks[i - 1].text != "(" && toks[i - 1].text != "[") {
            out += ' ';
        }
        out += toks[i].text;
    }
    return out;
}

bool parse_param_list(const std::vector<Token>& toks, std::size_t lparen, std::size_t rparen,
                      std::vector<ParamDecl>& out_params, bool& is_variadic) {
    is_variadic = false;
    std::size_t i = lparen + 1;
    if (i == rparen) return true;
    // `(void)`
    if (i + 1 == rparen && toks[i].kind == TokKind::Ident && toks[i].text == "void") return true;

    while (i < rparen) {
        if (toks[i].kind == TokKind::Punct && toks[i].text == "...") {
            is_variadic = true;
            ++i;
            break;
        }
        // Reject broken CINT syntax like `void Adjust(int num; int call)` cleanly!
        std::size_t comma = i;
        int depth = 0;
        while (comma < rparen) {
            if (toks[comma].kind == TokKind::Punct) {
                if (toks[comma].text == "(" || toks[comma].text == "[") ++depth;
                else if (toks[comma].text == ")" || toks[comma].text == "]") --depth;
                else if (toks[comma].text == ";" && depth == 0) return false;
                else if (toks[comma].text == "," && depth == 0) break;
            }
            ++comma;
        }

        // Split default value at top-level '='
        std::size_t eq = comma;
        depth = 0;
        for (std::size_t k = i; k < comma; ++k) {
            if (toks[k].kind == TokKind::Punct) {
                if (toks[k].text == "(" || toks[k].text == "[") ++depth;
                else if (toks[k].text == ")" || toks[k].text == "]") --depth;
                else if (toks[k].text == "=" && depth == 0) {
                    eq = k;
                    break;
                }
            }
        }

        ParamDecl p;
        if (eq < comma) p.default_val = join_tokens_raw(toks, eq + 1, comma);

        // Trim trailing array brackets on parameter (e.g. `char buf[]` -> `char* buf`)
        std::size_t decl_end = eq;
        bool trailing_arr = false;
        while (decl_end >= i + 2 && toks[decl_end - 1].kind == TokKind::Punct &&
               toks[decl_end - 1].text == "]") {
            std::size_t k = decl_end - 1;
            while (k > i && !(toks[k].kind == TokKind::Punct && toks[k].text == "[")) --k;
            if (k <= i) return false;
            decl_end = k;
            trailing_arr = true;
        }

        // Last token before '=' (or '[') is parameter name if it's an identifier and not a type-only param
        std::size_t type_end = decl_end;
        if (decl_end > i + 1 && toks[decl_end - 1].kind == TokKind::Ident &&
            toks[decl_end - 1].text != "const" && toks[decl_end - 1].text != "int" &&
            toks[decl_end - 1].text != "long" && toks[decl_end - 1].text != "char") {
            p.name = toks[decl_end - 1].text;
            type_end = decl_end - 1;
        } else {
            p.name = "_p" + std::to_string(out_params.size());
        }

        for (std::size_t k = i; k < type_end; ++k) {
            if (toks[k].kind == TokKind::Ident && toks[k].text == "const") {
                p.is_const = true;
            } else if (toks[k].kind == TokKind::Punct && toks[k].text == "*") {
                ++p.ptr_stars;
            } else if (toks[k].kind == TokKind::Punct && toks[k].text == "&") {
                p.is_ref = true;
            } else if (toks[k].kind == TokKind::Ident &&
                       (toks[k].text == "struct" || toks[k].text == "class" || toks[k].text == "enum")) {
                continue;
            } else {
                if (!p.base_type.empty() && toks[k].text != "::" && toks[k - 1].text != "::") {
                    p.base_type += ' ';
                }
                p.base_type += toks[k].text;
            }
        }
        if (trailing_arr) ++p.ptr_stars;
        if (p.base_type.empty()) return false;
        if (p.base_type == "unsigned" || p.base_type == "signed") p.base_type += " int";
        p.is_cstr = (p.base_type == "char" && p.ptr_stars == 1);

        // Reconstruct clean C++ parameter type
        std::string ft;
        if (p.is_const) ft += "const ";
        ft += p.base_type;
        for (int s = 0; s < p.ptr_stars; ++s) ft += '*';
        if (p.is_ref) ft += '&';
        p.full_type = std::move(ft);

        out_params.push_back(std::move(p));
        i = (comma < rparen) ? comma + 1 : rparen;
    }
    return true;
}

} // namespace

ParsedScript parse_script_structure(const ScriptInput& input, std::uint32_t& next_fn_id) {
    ParsedScript ps;
    ps.input = &input;

    LexResult lr = lex_script(input.source);
    ps.tokens = std::move(lr.tokens);
    ps.unsupported = std::move(lr.unsupported);

    // Seed known string globals from CINT metadata
    for (const auto& g : input.globals) {
        if (g.is_cstr) ps.cstr_names.insert(g.name);
    }
    for (const auto& g : input.cross_script_consts) {
        if (g.is_cstr) ps.cstr_names.insert(g.name);
    }

    std::unordered_map<std::string, const ObjectMeta*> obj_by_class;
    for (const auto& o : input.objects) obj_by_class[o.class_name] = &o;

    const auto& toks = ps.tokens;
    const std::size_t n = toks.size();

    // Find outer `namespace <ns> { ... }`
    std::size_t i = 0;
    std::size_t ns_end = n > 0 ? n - 1 : 0;
    while (i + 2 < n) {
        if (toks[i].kind == TokKind::Ident && toks[i].text == "namespace" &&
            toks[i + 1].kind == TokKind::Ident && toks[i + 2].kind == TokKind::Punct &&
            toks[i + 2].text == "{") {
            ns_end = find_matching(toks, i + 2, "{", "}");
            i = i + 3;
            break;
        }
        ++i;
    }

    // Pre-scan class/struct/enum/typedef names inside namespace so forward types are known
    for (std::size_t k = i; k < ns_end; ++k) {
        if (toks[k].kind == TokKind::Punct && toks[k].text == "{") {
            k = find_matching(toks, k, "{", "}");
            continue;
        }
        if (toks[k].kind == TokKind::Ident &&
            (toks[k].text == "class" || toks[k].text == "struct" || toks[k].text == "enum") &&
            k + 1 < ns_end && toks[k + 1].kind == TokKind::Ident) {
            ps.user_types.insert(toks[k + 1].text);
        }
    }

    while (i < ns_end) {
        if (toks[i].kind == TokKind::Punct && toks[i].text == ";") {
            ++i;
            continue;
        }
        // enum
        if (toks[i].kind == TokKind::Ident && toks[i].text == "enum") {
            std::size_t start = i;
            std::size_t k = i + 1;
            while (k < ns_end && !(toks[k].kind == TokKind::Punct && (toks[k].text == "{" || toks[k].text == ";"))) ++k;
            if (k < ns_end && toks[k].text == "{") {
                std::size_t close = find_matching(toks, k, "{", "}");
                std::size_t semi = (close + 1 < ns_end && toks[close + 1].text == ";") ? close + 2 : close + 1;
                ps.raw_enums_typedefs.push_back(join_tokens_raw(toks, start, close + 1) + ";");
                i = semi;
                continue;
            }
        }
        // typedef
        if (toks[i].kind == TokKind::Ident && toks[i].text == "typedef") {
            std::size_t start = i;
            std::size_t k = i + 1;
            while (k < ns_end && !(toks[k].kind == TokKind::Punct && toks[k].text == ";")) ++k;
            if (k < ns_end) {
                if (k > start + 1 && toks[k - 1].kind == TokKind::Ident) {
                    ps.user_types.insert(toks[k - 1].text);
                }
                ps.raw_enums_typedefs.push_back(join_tokens_raw(toks, start, k + 1));
                i = k + 1;
                continue;
            }
        }
        // class / struct definition
        if (toks[i].kind == TokKind::Ident && (toks[i].text == "class" || toks[i].text == "struct") &&
            i + 1 < ns_end && toks[i + 1].kind == TokKind::Ident) {
            std::size_t name_idx = i + 1;
            std::size_t k = name_idx + 1;
            std::string base;
            if (k < ns_end && toks[k].kind == TokKind::Punct && toks[k].text == ":") {
                ++k;
                if (k < ns_end && toks[k].kind == TokKind::Ident &&
                    (toks[k].text == "public" || toks[k].text == "private" || toks[k].text == "protected")) {
                    ++k;
                }
                if (k < ns_end && toks[k].kind == TokKind::Ident) {
                    base = toks[k].text;
                    ++k;
                }
            }
            if (k < ns_end && toks[k].kind == TokKind::Punct && toks[k].text == "{") {
                std::size_t close = find_matching(toks, k, "{", "}");
                ParsedClass cls;
                cls.name = toks[name_idx].text;
                cls.base = base;
                auto obj_it = obj_by_class.find(cls.name);
                if (obj_it != obj_by_class.end()) {
                    cls.is_script_object = true;
                    cls.object_name = obj_it->second->name;
                }

                // Parse class body members
                std::size_t m = k + 1;
                bool has_nonstatic_fields = false;
                while (m < close) {
                    if (toks[m].kind == TokKind::Punct && toks[m].text == ";") {
                        ++m;
                        continue;
                    }
                    // Access specifier: public:, private:, protected:
                    if (toks[m].kind == TokKind::Ident &&
                        (toks[m].text == "public" || toks[m].text == "private" || toks[m].text == "protected") &&
                        m + 1 < close && toks[m + 1].kind == TokKind::Punct && toks[m + 1].text == ":") {
                        m += 2;
                        continue;
                    }
                    // Nested enum
                    if (toks[m].kind == TokKind::Ident && toks[m].text == "enum") {
                        std::size_t ek = m + 1;
                        while (ek < close && toks[ek].text != "{" && toks[ek].text != ";") ++ek;
                        if (ek < close && toks[ek].text == "{") {
                            std::size_t ec = find_matching(toks, ek, "{", "}");
                            m = ec + 1;
                            if (m < close && toks[m].text == ";") ++m;
                            continue;
                        }
                    }

                    // Scan ahead to find '(' or ';' or '=' or '{' at depth 0
                    std::size_t decl_start = m;
                    std::size_t lparen = close;
                    for (std::size_t s = m; s < close; ++s) {
                        if (toks[s].kind == TokKind::Punct) {
                            if (toks[s].text == "(") {
                                lparen = s;
                                break;
                            }
                            if (toks[s].text == ";" || toks[s].text == "=" || toks[s].text == "{") {
                                break;
                            }
                        }
                    }

                    if (lparen < close) {
                        // Method / ctor / dtor!
                        std::size_t rparen = find_matching(toks, lparen, "(", ")");
                        std::size_t after_p = rparen + 1;
                        bool is_const_m = false;
                        if (after_p < close && toks[after_p].kind == TokKind::Ident &&
                            toks[after_p].text == "const") {
                            is_const_m = true;
                            ++after_p;
                        }
                        // Skip ctor initializer list `: Base(...), x(1)`
                        if (after_p < close && toks[after_p].kind == TokKind::Punct &&
                            toks[after_p].text == ":") {
                            while (after_p < close &&
                                   !(toks[after_p].kind == TokKind::Punct &&
                                     (toks[after_p].text == "{" || toks[after_p].text == ";"))) {
                                if (toks[after_p].kind == TokKind::Punct && toks[after_p].text == "(") {
                                    after_p = find_matching(toks, after_p, "(", ")");
                                }
                                ++after_p;
                            }
                        }
                        if (after_p < close && toks[after_p].kind == TokKind::Punct &&
                            toks[after_p].text == "{") {
                            std::size_t body_end = find_matching(toks, after_p, "{", "}");
                            ParsedFunc fn;
                            fn.fn_id = next_fn_id++;
                            fn.class_name = cls.name;
                            fn.object_name = cls.object_name;
                            fn.is_const_method = is_const_m;
                            fn.body_open_tok = after_p;
                            fn.body_close_tok = body_end;
                            fn.line = toks[decl_start].line;

                            // Extract name & return type from [decl_start, lparen)
                            if (lparen > decl_start) {
                                std::size_t nm = lparen - 1;
                                fn.name = toks[nm].text;
                                if (nm > decl_start && toks[nm - 1].kind == TokKind::Punct &&
                                    toks[nm - 1].text == "~") {
                                    fn.is_dtor = true;
                                    fn.name = "~" + fn.name;
                                } else if (fn.name == cls.name) {
                                    fn.is_ctor = true;
                                } else {
                                    std::string rt;
                                    for (std::size_t r = decl_start; r < nm; ++r) {
                                        if (toks[r].kind == TokKind::Ident &&
                                            (toks[r].text == "virtual" || toks[r].text == "inline" ||
                                             toks[r].text == "static")) {
                                            continue;
                                        }
                                        if (!rt.empty() && toks[r].text != "*" && toks[r].text != "&" &&
                                            toks[r].text != "::" && toks[r - 1].text != "::") {
                                            rt += ' ';
                                        }
                                        rt += toks[r].text;
                                    }
                                    fn.ret_type = rt.empty() ? "void" : rt;
                                }
                            }
                            if (!parse_param_list(toks, lparen, rparen, fn.params, fn.is_variadic)) {
                                fn.parse_ok = false;
                                fn.skip_reason = "invalid parameter list";
                            }
                            cls.methods.push_back(std::move(fn));
                            m = body_end + 1;
                            continue;
                        }
                        // Prototype-only declaration without body
                        while (after_p < close && !(toks[after_p].kind == TokKind::Punct && toks[after_p].text == ";")) {
                            ++after_p;
                        }
                        m = (after_p < close) ? after_p + 1 : close;
                        continue;
                    }

                    // Data member declaration
                    std::size_t end_m = m;
                    while (end_m < close && !(toks[end_m].kind == TokKind::Punct && toks[end_m].text == ";")) {
                        if (toks[end_m].kind == TokKind::Punct && toks[end_m].text == "{") {
                            end_m = find_matching(toks, end_m, "{", "}");
                        }
                        ++end_m;
                    }
                    bool is_static_f = (toks[decl_start].kind == TokKind::Ident && toks[decl_start].text == "static");
                    if (is_static_f && !cls.is_script_object) ps.unsupported = "static data member";
                    if (!is_static_f) has_nonstatic_fields = true;
                    if (!cls.is_script_object && end_m < close) {
                        cls.value_fields.push_back(join_tokens_raw(toks, decl_start, end_m + 1));
                    }
                    m = (end_m < close) ? end_m + 1 : close;
                }

                if (!cls.is_script_object) {
                    if (!has_nonstatic_fields) {
                        cls.is_stateless_helper = true;
                        for (auto& fn : cls.methods) fn.is_static_helper = true;
                    } else {
                        cls.is_value_struct = true;
                        for (auto& fn : cls.methods) fn.is_value_struct = true;
                    }
                }
                for (const ParsedClass& other : ps.classes) {
                    if (other.name == cls.name) ps.defined_twice.insert(cls.name);
                }
                ps.classes.push_back(std::move(cls));
                i = close + 1;
                if (i < ns_end && toks[i].kind == TokKind::Punct && toks[i].text == ";") ++i;
                continue;
            }
        }

        // Free function vs top-level variable/statement
        // Scan until '(' or ';' or '=' or '{'
        std::size_t decl_start = i;
        std::size_t lparen = ns_end;
        std::size_t stop = ns_end;
        for (std::size_t s = i; s < ns_end; ++s) {
            if (toks[s].kind == TokKind::Punct) {
                if (toks[s].text == "(") {
                    lparen = s;
                    break;
                }
                if (toks[s].text == ";" || toks[s].text == "=" || toks[s].text == "{" ||
                    toks[s].text == "[") {
                    stop = s;
                    break;
                }
            }
        }
        if (lparen < ns_end) {
            std::size_t rparen = find_matching(toks, lparen, "(", ")");
            if (rparen + 1 < ns_end && toks[rparen + 1].kind == TokKind::Punct &&
                toks[rparen + 1].text == "{") {
                std::size_t body_end = find_matching(toks, rparen + 1, "{", "}");
                ParsedFunc fn;
                fn.fn_id = next_fn_id++;
                fn.body_open_tok = rparen + 1;
                fn.body_close_tok = body_end;
                fn.line = toks[decl_start].line;
                if (lparen > decl_start) {
                    std::size_t nm = lparen - 1;
                    fn.name = toks[nm].text;
                    std::string rt;
                    for (std::size_t r = decl_start; r < nm; ++r) {
                        if (toks[r].kind == TokKind::Ident &&
                            (toks[r].text == "inline" || toks[r].text == "static")) {
                            continue;
                        }
                        if (!rt.empty() && toks[r].text != "*" && toks[r].text != "&" &&
                            toks[r].text != "::" && toks[r - 1].text != "::") {
                            rt += ' ';
                        }
                        rt += toks[r].text;
                    }
                    fn.ret_type = rt.empty() ? "void" : rt;
                }
                if (!parse_param_list(toks, lparen, rparen, fn.params, fn.is_variadic)) {
                    fn.parse_ok = false;
                    fn.skip_reason = "invalid parameter list";
                }
                ps.free_funcs.push_back(std::move(fn));
                i = body_end + 1;
                continue;
            }
        }

        // Skip top-level global declaration or executable statement (`VUNum[1] = 8;`, etc.)
        std::size_t skip = (stop < ns_end) ? stop : i;
        while (skip < ns_end) {
            if (toks[skip].kind == TokKind::Punct) {
                if (toks[skip].text == "{") {
                    skip = find_matching(toks, skip, "{", "}");
                } else if (toks[skip].text == ";") {
                    ++skip;
                    break;
                }
            }
            ++skip;
        }
        i = (skip > i) ? skip : i + 1;
    }

    return ps;
}

// `char new[14];`: CINT takes C++ keywords it has no use for as names of variables. They get
// another name here. `new` stays the operator where a type follows it.
void rename_keyword_locals(std::vector<Token>& toks, const ParsedFunc& fn) {
    static const std::unordered_set<std::string_view> kNames = {
        "new", "and", "or", "not", "xor", "bitand", "bitor", "compl", "concept", "requires", "export"};
    if (toks.empty()) return;
    const std::size_t open = fn.body_open_tok;
    const std::size_t close = std::min(fn.body_close_tok, toks.size() - 1);
    std::unordered_set<std::string> renamed;
    for (std::size_t i = open + 1; i < close; ++i) {
        const Token& t = toks[i];
        if (t.kind != TokKind::Ident || !kNames.contains(t.text)) continue;
        const std::string& next = toks[i + 1].text;
        std::size_t before = i - 1;
        while (before > open && (toks[before].text == "*" || toks[before].text == "&")) --before;
        const std::string& type = toks[before].text;
        if ((next == ";" || next == "=" || next == "[" || next == "," || next == "(") &&
            toks[before].kind == TokKind::Ident &&
            (builtin_type_keywords().contains(type) || legacy_api_types().contains(type))) {
            renamed.insert(t.text);
        }
    }
    if (renamed.empty()) return;
    for (std::size_t i = open + 1; i < close; ++i) {
        Token& t = toks[i];
        if (t.kind == TokKind::Ident && renamed.contains(t.text) && toks[i + 1].kind != TokKind::Ident) {
            t.text += "_oe_name";
        }
    }
}

} // namespace oe::script::native
