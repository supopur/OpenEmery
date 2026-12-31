#pragma once
// Reading a preprocessed `.script`: tokens, and where its classes, functions and parameters are.
// Shared by the script engine's compiler (vm_compiler.cpp) and the C++ generator
// (native_transpiler.cpp). Free of CINT.

#include "native_transpiler.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace oe::script::native {

enum class TokKind {
    End,
    Ident,
    IntLit,
    FloatLit,
    CharLit,
    StrLit,
    Punct,
};

struct Token {
    TokKind kind = TokKind::End;
    std::string text;
    int line = 1;
};

struct LexResult {
    std::vector<Token> tokens;
    std::string unsupported; // why the whole script must stay in CINT
};

struct ParamDecl {
    std::string full_type; // e.g. "GameObject*", "const char*", "float&"
    std::string base_type; // e.g. "GameObject", "char", "float"
    int ptr_stars = 0;
    bool is_const = false;
    bool is_ref = false;
    bool is_cstr = false;
    std::string name;
    std::string default_val; // raw default expression if any
};

struct ParsedFunc {
    std::uint32_t fn_id = 0;
    std::string class_name;  // empty for free function
    std::string object_name; // non-empty for ScriptObject methods
    bool is_static_helper = false;
    bool is_value_struct = false;
    bool is_ctor = false;
    bool is_dtor = false;
    bool is_const_method = false;
    bool is_variadic = false;
    std::string ret_type;
    std::string name;
    std::vector<ParamDecl> params;
    std::size_t body_open_tok = 0;  // index of '{'
    std::size_t body_close_tok = 0; // index of matching '}'
    int line = 0;
    bool parse_ok = true;
    std::string skip_reason;
};

struct ParsedClass {
    std::string name;
    std::string base;
    bool is_script_object = false;
    std::string object_name; // e.g. "TenSecondGameLoop" if is_script_object
    bool is_stateless_helper = false;
    bool is_value_struct = false;
    std::vector<std::string> value_fields; // raw field declarations for value structs
    std::vector<ParsedFunc> methods;
};

struct ParsedScript {
    const ScriptInput* input = nullptr;
    std::vector<Token> tokens;
    std::string unsupported; // why the whole script stays in CINT
    std::unordered_set<std::string> defined_twice; // classes; CINT knows which one it takes
    std::unordered_set<std::string> user_types;
    std::unordered_set<std::string> cstr_names; // names known to be char* / const char[]
    std::vector<std::string> raw_enums_typedefs;
    std::vector<ParsedClass> classes;
    std::vector<ParsedFunc> free_funcs;
};

const std::unordered_set<std::string_view>& builtin_type_keywords();
const std::unordered_set<std::string_view>& legacy_api_types();
const std::unordered_set<std::string_view>& legacy_api_qualified_types();
const std::unordered_set<std::string_view>& legacy_enum_types();
const std::unordered_set<std::string_view>& legacy_api_namespaces();
bool is_ident_start(char c);
bool is_ident_char(char c);
bool is_cpp_keyword(std::string_view name);

// The bytes of a literal's contents (without quotes) as CINT reads them.
std::string cint_unescape(std::string_view body);
std::string_view literal_body(std::string_view token, char quote);

LexResult lex_script(std::string_view source);
std::size_t find_matching(const std::vector<Token>& tokens, std::size_t open, std::string_view open_text,
                          std::string_view close_text);
ParsedScript parse_script_structure(const ScriptInput& input, std::uint32_t& next_fn_id);
// Locals named by words C++ reserves and CINT does not get another name.
void rename_keyword_locals(std::vector<Token>& tokens, const ParsedFunc& fn);

} // namespace oe::script::native
