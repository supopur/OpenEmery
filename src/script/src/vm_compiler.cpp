// Compiles the functions of a script to the instructions of vm.hpp. Three steps for a function:
// its tokens become a typed tree (Parser), a function that needs one left out is left out too,
// and the tree becomes instructions (Generator). Whatever is not understood throws Skip, which
// leaves that function to CINT.

#include "script_syntax.hpp"
#include "vm.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <map>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace oe::script::vm {
namespace {

std::unordered_map<const char*, std::size_t>& literal_sizes()
{
    static std::unordered_map<const char*, std::size_t> sizes;
    return sizes;
}

using native::ParsedClass;
using native::ParsedFunc;
using native::ParsedScript;
using native::TokKind;
using native::Token;
using native::VarBinding;

struct Skip {
    std::string why;
};
[[noreturn]] void skip(std::string why) { throw Skip{std::move(why)}; }

// ---------------------------------------------------------------- types

enum class Base : std::uint8_t { Void, Bool, Char, UChar, Short, UShort, Int, UInt, Long, ULong, Float, Double, Enum, Class };

struct Type {
    Base base = Base::Void;
    std::uint8_t pointers = 0;
    std::uint8_t dims = 0;
    bool is_const = false; // what is pointed at or referred to
    bool ref = false;
    std::int16_t id = -1; // of an enum or class
    std::uint32_t dim[3] = {};

    bool array() const { return dims > 0; }
    bool pointer() const { return pointers > 0 && dims == 0; }
    bool arithmetic() const { return pointers == 0 && dims == 0 && base != Base::Void && base != Base::Class; }
    bool real() const { return arithmetic() && (base == Base::Float || base == Base::Double); }
    bool integer() const { return arithmetic() && !real(); }
    bool object() const { return pointers == 0 && dims == 0 && base == Base::Class; }
    bool text() const { return pointer() && pointers == 1 && base == Base::Char; }
    bool nothing() const { return base == Base::Void && pointers == 0; }
    std::uint32_t elements() const
    {
        std::uint32_t n = 1;
        for (int i = 0; i < dims; ++i) n *= dim[i];
        return n;
    }
    Type element() const
    {
        Type t = *this;
        t.dims = 0;
        return t;
    }
    Type pointed() const
    {
        Type t = *this;
        --t.pointers;
        return t;
    }
    Type plain() const
    {
        Type t = *this;
        t.ref = false;
        return t;
    }
};

Type simple(Base b)
{
    Type t;
    t.base = b;
    return t;
}

bool same_type(const Type& a, const Type& b)
{
    if (a.base != b.base || a.pointers != b.pointers || a.dims != b.dims || a.id != b.id) return false;
    for (int i = 0; i < a.dims; ++i) {
        if (a.dim[i] != b.dim[i]) return false;
    }
    return true;
}

struct ScriptFunction;

struct Callable {
    const ApiFunction* api = nullptr;
    ScriptFunction* script = nullptr;
    std::string name;
    std::vector<Type> params;
    std::size_t required = 0;
    Type ret;
};
using Overloads = std::vector<Callable>;

struct Field {
    Type type;
    std::uint32_t offset = 0;
};

struct Class {
    std::string name;
    int base = -1;
    std::uint32_t size = 0;
    const ApiClass* api = nullptr; // null: a struct of the script
    std::unordered_map<std::string, Field> fields;
    std::vector<std::pair<std::string, Field>> field_order;
    std::unordered_map<std::string, Overloads> methods;
    Overloads constructors;
    std::string problem; // why it cannot be used
};

// ---------------------------------------------------------------- the legacy API

struct Constant {
    Type type;
    Slot value{};
    const void* address = nullptr;
};

struct Api {
    std::vector<Class> classes;
    std::unordered_map<std::string, int> class_ids;
    std::unordered_map<std::string, Type> types; // enums and typedefs, "Scope::Name" or "Name"
    std::unordered_map<std::string, Type> short_types; // without the scope, as the API's own signatures have them
    std::unordered_map<std::string, Overloads> functions; // "Scope::Name", or "Name"
    std::unordered_map<std::string, Constant> constants;
    std::unordered_set<std::string> scopes;

    Api();
    std::optional<Type> named(const std::string& name) const
    {
        if (const auto c = class_ids.find(name); c != class_ids.end()) {
            Type t = simple(Base::Class);
            t.id = static_cast<std::int16_t>(c->second);
            return t;
        }
        if (const auto e = types.find(name); e != types.end()) return e->second;
        return std::nullopt;
    }
    Type parse(std::string_view text) const;
};

std::optional<Type> builtin_type(const std::string& words)
{
    static const std::unordered_map<std::string, Base> kTypes = {
        {"void", Base::Void}, {"bool", Base::Bool}, {"char", Base::Char}, {"signed char", Base::Char},
        {"unsigned char", Base::UChar}, {"short", Base::Short}, {"short int", Base::Short},
        {"unsigned short", Base::UShort}, {"unsigned short int", Base::UShort}, {"int", Base::Int},
        {"signed", Base::Int}, {"signed int", Base::Int}, {"unsigned", Base::UInt}, {"unsigned int", Base::UInt},
        {"long", Base::Long}, {"long int", Base::Long}, {"long long", Base::Long}, {"unsigned long", Base::ULong},
        {"unsigned long int", Base::ULong}, {"unsigned long long", Base::ULong}, {"size_t", Base::ULong},
        {"float", Base::Float}, {"double", Base::Double},
    };
    const auto it = kTypes.find(words);
    if (it == kTypes.end()) return std::nullopt;
    return simple(it->second);
}

Type Api::parse(std::string_view text) const
{
    Type out;
    std::string words;
    bool is_const = false;
    int pointers = 0;
    bool ref = false;
    std::size_t i = 0;
    while (i < text.size()) {
        const char c = text[i];
        if (c == '*') ++pointers;
        if (c == '&') ref = true;
        if (!native::is_ident_start(c)) {
            ++i;
            continue;
        }
        std::size_t e = i;
        while (e < text.size() && (native::is_ident_char(text[e]) || text[e] == ':')) ++e;
        const std::string word(text.substr(i, e - i));
        i = e;
        if (word == "const") is_const = true;
        else if (word != "class" && word != "struct") words += (words.empty() ? "" : " ") + word;
    }
    if (const auto b = builtin_type(words)) out = *b;
    else if (const auto n = named(words)) out = *n;
    else if (const auto e = short_types.find(words); e != short_types.end()) out = e->second;
    else skip("unknown type " + words);
    out.is_const = is_const;
    out.pointers = static_cast<std::uint8_t>(pointers);
    out.ref = ref;
    return out;
}

std::string joined(const char* scope, const char* name)
{
    return *scope != '\0' ? std::string(scope) + "::" + name : std::string(name);
}

Api::Api()
{
    for (std::size_t i = 0; i < kApiClassCount; ++i) {
        const ApiClass& c = kApiClasses[i]; // bases come first
        Class& out = classes.emplace_back();
        out.name = c.name;
        out.size = c.size;
        out.api = &c;
        if (!c.plain_destructor) out.problem = std::string("an object of class ") + c.name;
        if (const auto b = class_ids.find(c.base); b != class_ids.end()) out.base = b->second;
        class_ids.emplace(c.name, static_cast<int>(i));
    }
    std::int16_t enums = 0;
    for (std::size_t i = 0; i < kApiTypeNameCount; ++i) {
        const ApiTypeName& t = kApiTypeNames[i];
        Type type = simple(Base::Enum);
        if (*t.type != '\0') type = parse(t.type);
        else type.id = enums++;
        types.emplace(joined(t.scope, t.name), type);
        short_types.emplace(t.name, type);
        if (*t.scope != '\0') scopes.insert(t.scope);
    }
    for (std::size_t i = 0; i < kApiFieldCount; ++i) {
        const ApiField& f = kApiFields[i];
        Class& c = classes[static_cast<std::size_t>(class_ids.at(f.scope))];
        Field field{parse(f.type), f.offset};
        if (f.count != 0) {
            field.type.dims = 1;
            field.type.dim[0] = f.count;
        }
        c.fields.emplace(f.name, field);
    }
    for (std::size_t i = 0; i < kApiFunctionCount; ++i) {
        const ApiFunction& f = kApiFunctions[i];
        Callable c;
        c.api = &f;
        c.name = joined(f.scope, f.name);
        for (std::size_t p = 0; p < f.param_count; ++p) c.params.push_back(parse(f.params[p].type));
        c.required = f.required;
        if (*f.ret != '\0') c.ret = parse(f.ret);
        if ((f.flags & (ApiFunction::kMember | ApiFunction::kConstructor)) != 0) {
            Class& owner = classes[static_cast<std::size_t>(class_ids.at(f.scope))];
            if ((f.flags & ApiFunction::kConstructor) != 0) owner.constructors.push_back(std::move(c));
            else owner.methods[f.name].push_back(std::move(c));
        } else {
            if (*f.scope != '\0') scopes.insert(f.scope);
            functions[c.name].push_back(std::move(c));
        }
    }
    for (std::size_t i = 0; i < kApiConstantCount; ++i) {
        const ApiConstant& k = kApiConstants[i];
        Constant c;
        c.type = parse(k.type);
        c.value.i = k.value;
        c.address = k.address;
        constants.emplace(joined(k.scope, k.name), c);
    }
}

const Api& api()
{
    static const Api a;
    return a;
}

// ---------------------------------------------------------------- the tree

struct Var {
    std::string name;
    Type type;
    bool is_ref = false;    // the register holds the object's address
    bool used_outside = false; // after a block that declares it: `declared_reg` tells if it ran
    int declared_reg = -1;
    bool in_memory = false; // its address is needed, or it is an array or object
    bool param = false;
    int block = 0; // where it was declared first
    int loop = 0;  // the innermost loop there
    int reg = -1;
    std::uint32_t offset = 0;
    int declared = 0;
    bool maybe_unset = false; // its declaration may be passed over
    bool grows = false; // `char t[] = "..."`: as large as its longest text
};

enum class Kind : std::uint8_t {
    Const, Text, Local, Global, Member, This, FieldOf, Deref, Index, Decay, AddressOf,
    Convert,  // a scalar to another scalar type
    Negate, Complement, Not, Binary, And, Or, Choose, Comma,
    Assign, Update, Increment, // Update: a = left, b = right, c = the operation on both
    Placeholder, // a register the generator fills in
    Call, Format, Create, ActorFrom, CopyOf, RefTo, SizeOf,
};

struct Node {
    Kind kind = Kind::Const;
    Type type;
    int line = 0;
    bool lvalue = false;
    bool assigns = false; // changes a variable somewhere inside
    bool null = false;    // a literal 0 or NULL
    bool prefix = false;
    bool minus = false;
    bool outside = false;   // Local: used after the block that declares it
    bool allow_end = false; // Index: `&a[count]`
    std::string op;
    Slot value{};
    Node* a = nullptr;
    Node* b = nullptr;
    Node* c = nullptr;
    Node* left = nullptr; // Update: the placeholders inside c
    Node* right = nullptr;
    std::vector<Node*> args;
    Var* var = nullptr;
    const Callable* call = nullptr;
    const std::vector<char>* text = nullptr;
    int reg = -1;
};

struct Declared {
    Var* var = nullptr;
    Node* init = nullptr;
    bool construct = false;
    bool braces = false;
    std::vector<std::pair<std::uint32_t, Node*>> elements; // index and value
};

struct Statement {
    enum class Kind : std::uint8_t {
        Empty, Block, Expression, Declare, If, For, While, DoWhile, Switch, Return, Break, Continue, Goto, Label,
        Case, Default
    };
    Kind kind = Kind::Empty;
    int line = 0;
    std::vector<Statement*> list;
    Node* expr = nullptr;
    Node* step = nullptr;
    Statement* first = nullptr;
    Statement* body = nullptr;
    Statement* other = nullptr;
    std::string label;
    std::vector<Declared> declared;
};

struct ScriptFunction {
    const ParsedFunc* parsed = nullptr;
    const ParsedClass* owner = nullptr;
    int class_id = -1; // of a struct of the script
    Callable callable;
    std::vector<Node*> defaults;
    Function* out = nullptr;
    std::string skipped;
    std::vector<ScriptFunction*> calls;
    std::deque<Var> vars;
    Statement* body = nullptr;
};

// ---------------------------------------------------------------- the script

class Compiler {
public:
    Compiler(const native::ScriptInput& input, const Resolver& resolve, Module& module)
        : input_(input), resolve_(resolve), module_(module)
    {
    }
    void compile();

    // What names mean.
    const Class& class_of(const Type& t) const { return class_at(t.id); }
    const Class& class_at(int id) const
    {
        const std::size_t n = api().classes.size();
        const auto i = static_cast<std::size_t>(id);
        return i < n ? api().classes[i] : classes_[i - n];
    }
    std::uint32_t size_of(const Type& t) const
    {
        std::uint32_t size = 0;
        if (t.pointers > 0) size = 8;
        else {
            switch (t.base) {
            case Base::Void: size = 1; break;
            case Base::Bool:
            case Base::Char:
            case Base::UChar: size = 1; break;
            case Base::Short:
            case Base::UShort: size = 2; break;
            case Base::Int:
            case Base::UInt:
            case Base::Enum:
            case Base::Float: size = 4; break;
            case Base::Long:
            case Base::ULong:
            case Base::Double: size = 8; break;
            case Base::Class: size = class_of(t).size; break;
            }
        }
        return size * t.elements();
    }
    // How many bases up `to` is, or -1.
    int derives(int from, int to) const
    {
        int steps = 0;
        for (int c = from; c >= 0; c = class_at(c).base, ++steps) {
            if (c == to) return steps;
        }
        return -1;
    }

    std::optional<Type> named_type(const std::string& name) const
    {
        if (const auto b = builtin_type(name)) return b;
        if (const auto t = types_.find(name); t != types_.end()) return t->second;
        return api().named(name);
    }
    // A type at token `at`, without `*` and `&`. `at` moves behind it.
    std::optional<Type> type_at(const std::vector<Token>& toks, std::size_t& at, std::size_t end) const;

    Node* node(Kind kind, int line)
    {
        Node& n = nodes_.emplace_back();
        n.kind = kind;
        n.line = line;
        return &n;
    }
    Statement* statement(Statement::Kind kind, int line)
    {
        Statement& s = statements_.emplace_back();
        s.kind = kind;
        s.line = line;
        return &s;
    }
    const std::vector<char>* literal(std::string_view bytes, std::size_t room = 0)
    {
        auto& text = module_.literals.emplace_back(bytes.begin(), bytes.end());
        text.resize(std::max(bytes.size() + 1, room), '\0');
        return &text;
    }
    void* address(const std::string& object, const std::string& member, bool base) const
    {
        OeNativeSlotDesc d;
        d.object_name = object.c_str();
        d.member_name = member.c_str();
        d.is_base_ptr = base ? 1 : 0;
        void* p = nullptr;
        std::ptrdiff_t offset = 0;
        if (!resolve_(d, p, offset)) {
            if (base) return nullptr;
            skip("variable '" + member + "' has no place");
        }
        return p;
    }
    std::ptrdiff_t member_offset(const std::string& object, const std::string& member) const
    {
        OeNativeSlotDesc d;
        d.object_name = object.c_str();
        d.member_name = member.c_str();
        d.is_offset = 1;
        void* p = nullptr;
        std::ptrdiff_t offset = 0;
        if (!resolve_(d, p, offset)) skip("member '" + member + "' has no place");
        return offset;
    }
    Type binding_type(const VarBinding& v) const
    {
        Type t = v.cpp_type == "::oe_rt::OeBool" ? simple(Base::Bool) : api().parse(v.cpp_type);
        if (v.dims.size() > 3) skip("array of four dimensions");
        for (const std::size_t d : v.dims) t.dim[t.dims++] = static_cast<std::uint32_t>(d);
        return t;
    }

    const native::ScriptInput& input_;
    const Resolver& resolve_;
    Module& module_;
    ParsedScript script_;
    std::deque<Node> nodes_;
    std::deque<Statement> statements_;
    std::deque<Class> classes_; // structs of the script, after the API's
    std::unordered_map<std::string, Type> types_;
    std::unordered_map<std::string, Constant> constants_;
    std::unordered_map<std::string, const VarBinding*> globals_;
    std::unordered_map<std::string, const VarBinding*> foreign_; // text constants of other scripts
    std::unordered_set<std::string> foreign_numbers_;            // names in constants_ from other scripts
    std::unordered_map<std::string, const native::ObjectMeta*> objects_; // by class name
    std::unordered_set<std::string> object_names_;
    std::unordered_map<std::string, const ParsedClass*> script_classes_;
    std::unordered_map<std::string, Overloads> functions_; // "Class::name" and "name"
    std::deque<ScriptFunction> all_;

private:
    void read_enum_or_typedef(const std::string& raw);
    void read_struct(const ParsedClass& c);
    void add_function(const ParsedFunc& f, const ParsedClass* owner);
    Function::Param entry_param(const Type& t, const Node* value) const;
    void set_entry(ScriptFunction& f) const;
};

std::optional<Type> Compiler::type_at(const std::vector<Token>& toks, std::size_t& at, std::size_t end) const
{
    std::size_t i = at;
    bool is_const = false;
    std::string words;
    const auto is_word = [&](std::size_t k) { return k < end && toks[k].kind == TokKind::Ident; };
    std::optional<Type> found;
    while (is_word(i)) {
        const std::string& w = toks[i].text;
        if (w == "const") {
            is_const = true;
            ++i;
            continue;
        }
        if (w == "struct" || w == "class" || w == "enum") {
            ++i;
            continue;
        }
        if (found) break;
        if (w == "unsigned" || w == "signed" || native::builtin_type_keywords().contains(w)) {
            words = w;
            ++i;
            while (is_word(i) && (toks[i].text == "const" || native::builtin_type_keywords().contains(toks[i].text))) {
                if (toks[i].text == "const") is_const = true;
                else words += " " + toks[i].text;
                ++i;
            }
            found = builtin_type(words);
            if (!found) return std::nullopt;
            continue;
        }
        if (i + 2 < end && toks[i + 1].text == "::" && toks[i + 2].kind == TokKind::Ident) {
            found = named_type(w + "::" + toks[i + 2].text);
            if (!found) return std::nullopt;
            i += 3;
            continue;
        }
        found = named_type(w);
        if (!found) return std::nullopt;
        ++i;
    }
    if (!found) return std::nullopt;
    found->is_const = is_const || found->is_const;
    at = i;
    return found;
}

// ---------------------------------------------------------------- tokens to tree

class Parser {
public:
    Parser(Compiler& compiler, ScriptFunction& function, const std::vector<Token>& tokens, std::size_t begin,
           std::size_t end)
        : c_(compiler), f_(function), toks_(tokens), pos_(begin), end_(end)
    {
    }

    int line() const { return peek().line; }

    Statement* function_body()
    {
        for (std::size_t i = 0; i < f_.callable.params.size(); ++i) {
            const Type& t = f_.callable.params[i];
            Var& v = f_.vars.emplace_back();
            v.name = f_.parsed->params[i].name;
            v.param = true;
            v.type = t.plain();
            v.is_ref = t.ref || t.object();
            v.declared = 1;
            names_[v.name] = &v;
        }
        Statement* s = block();
        for (const std::string& l : gotos_) {
            if (!labels_.contains(l)) skip("goto to a label that does not exist");
        }
        return s;
    }

    Node* constant_expression()
    {
        Node* n = assignment();
        if (pos_ != end_) skip("a default value that is not a constant");
        return n;
    }

    Declared declarator(const Type& base, bool in_struct);
    bool at_end() const { return pos_ >= end_; }
    bool take(std::string_view p)
    {
        if (!is(p)) return false;
        ++pos_;
        return true;
    }
    std::optional<Type> take_type()
    {
        return c_.type_at(toks_, pos_, end_);
    }

    Node* convert(Node* n, Type to, bool forced);
    int cost(Node* n, const Type& to);

private:
    // ---- tokens
    const Token& peek(std::size_t k = 0) const
    {
        static const Token none{TokKind::End, "", 0};
        return pos_ + k < end_ ? toks_[pos_ + k] : none;
    }
    bool is(std::string_view p, std::size_t k = 0) const
    {
        const Token& t = peek(k);
        return t.kind == TokKind::Punct && t.text == p;
    }
    bool word(std::string_view w, std::size_t k = 0) const
    {
        const Token& t = peek(k);
        return t.kind == TokKind::Ident && t.text == w;
    }
    void expect(std::string_view p)
    {
        if (!take(p)) {
            skip("expected '" + std::string(p) + "', not '" + peek().text +
                 "'");
        }
    }

    // ---- statements
    Statement* block()
    {
        Statement* s = c_.statement(Statement::Kind::Block, peek().line);
        expect("{");
        open_blocks_.push_back(++blocks_);
        while (!at_end() && !is("}")) s->list.push_back(one());
        open_blocks_.pop_back();
        expect("}");
        return s;
    }
    Statement* one(bool in_switch = false);
    Statement* loop_body()
    {
        open_loops_.push_back(++blocks_);
        Statement* s = one();
        open_loops_.pop_back();
        return s;
    }
    Statement* declaration(bool semicolon);
    bool is_declaration() const
    {
        std::size_t i = pos_;
        if (word("static")) return true;
        if (!c_.type_at(toks_, i, end_)) return false;
        while (i < end_ && (toks_[i].text == "*" || toks_[i].text == "&" || toks_[i].text == "const")) ++i;
        if (i >= end_ || toks_[i].kind != TokKind::Ident) return false;
        return !(i + 1 < end_ && toks_[i + 1].text == "::");
    }

    // ---- expressions
    Node* expression()
    {
        Node* n = assignment();
        while (is(",")) {
            const int line = peek().line;
            ++pos_;
            Node* m = c_.node(Kind::Comma, line);
            m->a = n;
            m->b = value_of(assignment());
            m->type = m->b->type;
            m->assigns = true;
            n = m;
        }
        return n;
    }
    Node* assignment();
    Node* ternary();
    Node* binary(int level);
    Node* unary();
    Node* postfix();
    Node* primary();
    Node* name();
    std::vector<Node*> arguments();

    // ---- building
    // Arrays become the address of their first element.
    Node* value_of(Node* n)
    {
        if (!n->type.array()) return n;
        if (n->type.dims > 1) skip("part of an array as a value");
        Node* d = c_.node(Kind::Decay, n->line);
        d->a = n;
        d->assigns = n->assigns;
        d->type = n->type.element();
        ++d->type.pointers;
        if (n->kind == Kind::Local && n->var->type.array()) n->var->in_memory = true;
        return d;
    }
    Node* truth(Node* n)
    {
        n = value_of(n);
        if (!n->type.arithmetic() && !n->type.pointer()) skip("an object as a condition");
        return n;
    }
    Node* number(std::int64_t v, Base b, int line)
    {
        Node* n = c_.node(Kind::Const, line);
        n->type = simple(b);
        n->value.i = v;
        return n;
    }
    Node* constant(const Constant& k, int line)
    {
        if (k.address != nullptr) {
            Node* n = c_.node(Kind::Global, line);
            n->type = k.type;
            n->value.p = const_cast<void*>(k.address);
            n->lvalue = true;
            return n;
        }
        Node* n = c_.node(Kind::Const, line);
        n->type = k.type;
        n->value = k.value;
        return n;
    }
    Node* operation(const std::string& op, Node* l, Node* r, int line);
    Node* object_operation(const std::string& op, Node* l, Node* r, int line);
    Node* assign(Node* to, Node* from, int line);
    Node* update(const std::string& op, Node* to, Node* from, int line);
    Node* dereference(Node* n, int line)
    {
        n = value_of(n);
        if (!n->type.pointer() || n->type.pointed().nothing()) skip("dereferences something that is no pointer");
        Node* d = c_.node(Kind::Deref, line);
        d->a = n;
        d->assigns = n->assigns;
        d->type = n->type.pointed();
        d->lvalue = true;
        return d;
    }
    Node* address_of(Node* n, int line)
    {
        if (n->kind == Kind::Deref) return n->a;
        Node* d = c_.node(Kind::AddressOf, line);
        if (n->type.array()) skip("address of an array");
        if (!n->lvalue && !n->type.object()) skip("address of a value");
        if (n->kind == Kind::Index) n->allow_end = true;
        needs_address(n);
        d->a = n;
        d->assigns = n->assigns;
        d->type = n->type;
        ++d->type.pointers;
        return d;
    }
    void needs_address(Node* n)
    {
        if (n->kind == Kind::Local && !n->var->is_ref) n->var->in_memory = true;
    }
    // A value that will be kept: not the address of something that is gone after the statement.
    Node* kept(Node* n)
    {
        if (n->kind == Kind::AddressOf && !n->a->lvalue) skip("keeps the address of a temporary object");
        return n;
    }
    Node* call(const Overloads& candidates, Node* self, std::vector<Node*> args, int line, const std::string& what);
    const Callable* choose(const Overloads& candidates, const std::vector<Node*>& args, const std::string& what);
    Node* argument(Node* n, const Type& to, bool script);
    Node* create(const Type& type, std::vector<Node*> args, int line);
    Node* method(Node* object, const std::string& name, std::vector<Node*> args, int line);
    Node* field(Node* object, const std::string& name, int line);
    Node* format_call(const Callable& callable, std::vector<Node*> args, int line);
    Node* this_node(int line)
    {
        Node* n = c_.node(Kind::This, line);
        if (f_.owner == nullptr || f_.owner->is_stateless_helper) skip("'this' without an object");
        if (f_.class_id >= 0) {
            n->type = simple(Base::Class);
            n->type.id = static_cast<std::int16_t>(f_.class_id);
            n->type.pointers = 1;
        } else {
            n->type = simple(Base::Void);
            n->type.pointers = 1;
        }
        return n;
    }
    const Overloads* own_methods(const std::string& name) const
    {
        if (f_.owner == nullptr) return nullptr;
        const auto it = c_.functions_.find(f_.owner->name + "::" + name);
        return it != c_.functions_.end() ? &it->second : nullptr;
    }
    // The object of a script class that a method of it runs on.
    Node* dereference_this(int line)
    {
        Node* self = this_node(line);
        Node* d = c_.node(Kind::Deref, line);
        d->a = self;
        d->type = self->type.pointed();
        d->lvalue = true;
        return d;
    }
    Node* own_member(const std::string& name, int line);
    Node* call_named(const std::string& name, std::vector<Node*> args, int line);
    Node* call_base(const std::string& name, std::vector<Node*> args, int line);

    Compiler& c_;
    ScriptFunction& f_;
    const std::vector<Token>& toks_;
    std::size_t pos_;
    std::size_t end_;
    std::vector<int> open_blocks_ = {0};
    std::vector<int> open_loops_ = {0};
    int blocks_ = 0;
    // Names declared with different types in different blocks: good only inside those.
    std::unordered_set<std::string> split_;
    std::unordered_map<std::string, Var*> names_;
    std::unordered_set<std::string> outer_used_;
    std::unordered_set<std::string> labels_;
    std::unordered_set<std::string> gotos_;
};

Statement* Parser::one(bool in_switch)
{
    const int line = peek().line;
    using K = Statement::Kind;
    if (is("{")) return block();
    if (take(";")) return c_.statement(K::Empty, line);
    if (word("if")) {
        ++pos_;
        Statement* s = c_.statement(K::If, line);
        expect("(");
        s->expr = truth(expression());
        expect(")");
        s->body = one();
        if (word("else")) {
            ++pos_;
            s->other = one();
        }
        return s;
    }
    if (word("for")) {
        ++pos_;
        Statement* s = c_.statement(K::For, line);
        expect("(");
        if (!take(";")) {
            if (is_declaration()) {
                s->first = declaration(true);
            } else {
                s->first = c_.statement(K::Expression, line);
                s->first->expr = expression();
                expect(";");
            }
        }
        if (!is(";")) s->expr = truth(expression());
        expect(";");
        if (!is(")")) s->step = expression();
        expect(")");
        s->body = loop_body();
        return s;
    }
    if (word("while")) {
        ++pos_;
        Statement* s = c_.statement(K::While, line);
        expect("(");
        s->expr = truth(expression());
        expect(")");
        s->body = loop_body();
        return s;
    }
    if (word("do")) {
        ++pos_;
        Statement* s = c_.statement(K::DoWhile, line);
        s->body = loop_body();
        if (!word("while")) skip("do without while");
        ++pos_;
        expect("(");
        s->expr = truth(expression());
        expect(")");
        take(";");
        return s;
    }
    if (word("switch")) {
        ++pos_;
        Statement* s = c_.statement(K::Switch, line);
        expect("(");
        s->expr = value_of(expression());
        expect(")");
        expect("{");
        open_blocks_.push_back(++blocks_);
        while (!at_end() && !is("}")) s->list.push_back(one(true));
        open_blocks_.pop_back();
        expect("}");
        for (Statement* child : s->list) {
            if (child->kind != K::Case) continue;
            const Type& t = child->expr->type;
            if (!(t.text() && s->expr->type.text()) && !(t.integer() && s->expr->type.integer())) {
                skip("a case of another type than its switch");
            }
        }
        if (!s->expr->type.text() && !s->expr->type.integer()) skip("switch over something else than text or integers");
        return s;
    }
    if (word("return")) {
        ++pos_;
        Statement* s = c_.statement(K::Return, line);
        const Type& t = f_.callable.ret;
        if (!is(";") && !is("}")) {
            Node* n = expression();
            if (t.nothing()) {
                s->expr = value_of(n);
            } else if (t.ref) {
                skip("returns a reference");
            } else {
                s->expr = convert(n, t, false);
                if (s->expr == nullptr) skip("returns a value of another type");
            }
        }
        take(";");
        return s;
    }
    if (word("break") || word("continue")) {
        Statement* s = c_.statement(word("break") ? K::Break : K::Continue, line);
        ++pos_;
        take(";");
        return s;
    }
    if (word("goto")) {
        ++pos_;
        Statement* s = c_.statement(K::Goto, line);
        s->label = peek().text;
        ++pos_;
        gotos_.insert(s->label);
        take(";");
        return s;
    }
    if (word("case")) {
        if (!in_switch) skip("case inside another block");
        ++pos_;
        Statement* s = c_.statement(K::Case, line);
        s->expr = value_of(binary(0));
        expect(":");
        return s;
    }
    if (word("default") && is(":", 1)) {
        if (!in_switch) skip("default inside another block");
        pos_ += 2;
        return c_.statement(K::Default, line);
    }
    if (peek().kind == TokKind::Ident && is(":", 1)) {
        Statement* s = c_.statement(K::Label, line);
        s->label = peek().text;
        if (!labels_.insert(s->label).second) skip("a label twice");
        pos_ += 2;
        return s;
    }
    if (is_declaration()) return declaration(true);
    Statement* s = c_.statement(K::Expression, line);
    s->expr = expression();
    if (!take(";") && !is("}")) expect(";");
    return s;
}

Statement* Parser::declaration(bool semicolon)
{
    Statement* s = c_.statement(Statement::Kind::Declare, peek().line);
    if (word("static")) skip("static local variable");
    const std::optional<Type> base = take_type();
    if (!base) skip("unknown type");
    for (;;) {
        s->declared.push_back(declarator(*base, false));
        if (is(",")) {
            ++pos_;
            continue;
        }
        break;
    }
    // CINT takes `Type name(arguments)` at the end of a line without its semicolon.
    if (semicolon && !take(";")) {
        const bool closed = pos_ > 0 && toks_[pos_ - 1].text == ")";
        if (!closed || peek().line <= toks_[pos_ - 1].line) expect(";");
    }
    return s;
}

Declared Parser::declarator(const Type& base, bool in_struct)
{
    Declared d;
    Type t = base;
    bool ref = false;
    while (is("*") || is("&") || word("const")) {
        if (is("*")) ++t.pointers;
        if (is("&")) ref = true;
        ++pos_;
    }
    if (peek().kind != TokKind::Ident) skip("a declaration without a name");
    const std::string name = peek().text;
    const int line = peek().line;
    ++pos_;
    if (t.nothing()) skip("a variable of type void");
    bool unsized = false;
    while (take("[")) {
        if (t.dims == 3) skip("array of four dimensions");
        if (take("]")) {
            if (t.dims != 0) skip("array without a size");
            unsized = true;
            t.dim[t.dims++] = 0;
            continue;
        }
        Node* n = value_of(assignment());
        expect("]");
        if (n->kind != Kind::Const || !n->type.integer() || n->value.i <= 0 || n->value.i > 65536) {
            skip("array size that is not a constant");
        }
        t.dim[t.dims++] = static_cast<std::uint32_t>(n->value.i);
    }
    if (in_struct) {
        if (ref || unsized || (!is(";") && !is(","))) skip("a field with a value");
        Var& v = f_.vars.emplace_back();
        v.name = name;
        v.type = t;
        d.var = &v;
        return d;
    }

    Node* value = nullptr;
    std::vector<Node*> given;
    bool constructor = false;
    std::vector<std::vector<Node*>> rows;
    if (take("==")) {
        assignment(); // CINT declares the variable and ignores the value
    } else if (take("=")) {
        if (take("{")) {
            d.braces = true;
            bool nested = false;
            while (!is("}")) {
                if (take("{")) {
                    nested = true;
                    auto& row = rows.emplace_back();
                    while (!is("}")) {
                        row.push_back(assignment());
                        if (!take(",")) break;
                    }
                    expect("}");
                } else {
                    if (nested || rows.empty()) rows.emplace_back();
                    if (nested) skip("a list that is only partly nested");
                    rows.back().push_back(assignment());
                }
                if (!take(",")) break;
            }
            expect("}");
            if (nested && t.dims != 2) skip("a nested list for something else than two dimensions");
            if (!nested && t.dims != 1) skip("a list for something else than an array");
        } else {
            value = assignment();
        }
    } else if (take("(")) {
        constructor = true;
        given = arguments();
    }

    const bool text_array = t.base == Base::Char && t.pointers == 0 && t.dims == 1;
    if (unsized) {
        if (text_array && value != nullptr && value->kind == Kind::Text) {
            t.dim[0] = static_cast<std::uint32_t>(value->text->size());
        } else if (d.braces) {
            std::size_t n = rows.empty() ? 0 : rows.front().size();
            if (t.dims == 2) n = rows.size();
            t.dim[0] = static_cast<std::uint32_t>(std::max<std::size_t>(n, 1));
        } else if (t.pointers > 0 && value == nullptr && !constructor) {
            t.dims = 0; // one pointer
        } else {
            skip("array without a size");
        }
    }
    if (std::uint64_t{c_.size_of(t.element())} * t.elements() > 65536) skip("a very large local variable");
    if (t.element().object() && !c_.class_of(t).problem.empty()) skip(c_.class_of(t).problem);

    // CINT has one variable of a name in the whole function.
    auto known = names_.find(name);
    Var* v = known != names_.end() ? known->second : nullptr;
    const bool grows = unsized && text_array;
    const auto is_open = [&](int block) {
        return std::find(open_blocks_.begin(), open_blocks_.end(), block) != open_blocks_.end();
    };
    if (v != nullptr && !v->param && (split_.contains(name) || !same_type(v->type, t)) && !is_open(v->block) &&
        !(grows && v->grows)) {
        // Another variable in another block. It must not show what the first one left.
        if (value == nullptr && !constructor && !t.object()) skip("'" + name + "' is declared again with another type");
        split_.insert(name);
        v = nullptr;
    }
    if (v == nullptr) {
        if (outer_used_.contains(name)) skip("'" + name + "' is used before a local of that name");
        Var& fresh = f_.vars.emplace_back();
        fresh.name = name;
        fresh.block = open_blocks_.back();
        fresh.loop = open_loops_.back();
        fresh.type = t;
        fresh.grows = grows;
        fresh.is_ref = ref;
        fresh.in_memory = !ref && (t.array() || t.object());
        names_[name] = v = &fresh;
    } else {
        if (v->param) skip("local '" + name + "' reuses a parameter name");
        if (grows && v->grows) {
            v->type.dim[0] = std::max(v->type.dim[0], t.dim[0]);
        } else if (!same_type(v->type, t) || grows != v->grows || ref || v->is_ref) {
            skip("'" + name + "' is declared again with another type");
        }
        if (d.braces) skip("'" + name + "' is declared again with a list");
    }
    ++v->declared;
    if (open_blocks_.size() > 2 || !labels_.empty() || !gotos_.empty()) v->maybe_unset = true;
    d.var = v;

    if (ref) {
        if (value == nullptr || !value->lvalue || (!value->type.object() && !same_type(value->type, t))) {
            skip("a reference to a value");
        }
        if (value->type.object() && (!t.object() || c_.derives(value->type.id, t.id) < 0)) skip("a reference to another type");
        needs_address(value);
        d.init = c_.node(Kind::RefTo, line);
        d.init->a = value;
        d.init->type = value->type;
        d.init->assigns = value->assigns;
        return d;
    }
    if (d.braces) {
        const Type e = t.element();
        for (std::size_t r = 0; r < rows.size(); ++r) {
            const std::uint32_t row = t.dims == 2 ? t.dim[1] : t.dim[0];
            if (rows[r].size() > row || (t.dims == 2 && r >= t.dim[0])) skip("a list longer than its array");
            for (std::size_t i = 0; i < rows[r].size(); ++i) {
                Node* n = convert(rows[r][i], e, false);
                if (n == nullptr) skip("a list of another type");
                d.elements.emplace_back(static_cast<std::uint32_t>(r * row + i), kept(n));
            }
        }
        d.construct = e.object();
        return d;
    }
    if (t.array()) {
        if (constructor) skip("an array with arguments");
        if (value != nullptr) {
            if (!text_array || value->kind != Kind::Text) skip("an array from a value");
            if (value->text->size() > t.dim[0]) skip("a text longer than its array");
            d.init = value;
        }
        d.construct = t.element().object();
        return d;
    }
    if (constructor && !t.object()) {
        if (given.size() > 1) skip("several arguments for a simple variable");
        if (given.empty()) return d;
        value = given.front();
        constructor = false;
    }
    if (constructor) {
        d.init = create(t, std::move(given), line);
    } else if (value != nullptr) {
        if (t.pointer() && value->kind == Kind::Deref && value->type.object()) value = value->a;
        d.init = convert(value, t, false);
        if (d.init == nullptr) skip("'" + name + "' from a value of another type");
        kept(d.init);
    } else {
        d.construct = t.object();
    }
    return d;
}

// ---------------------------------------------------------------- conversions and calls

Node* Parser::convert(Node* n, Type to, bool forced)
{
    to.ref = false;
    n = value_of(n);
    const Type from = n->type;
    if (to.object()) {
        if (from.object()) return c_.derives(from.id, to.id) >= 0 ? n : nullptr;
        const Class& target = c_.class_of(to);
        if (from.pointer() && target.name == "Actor" && from.pointers == 1 && from.base == Base::Class &&
            c_.derives(from.id, to.id) >= 0) {
            Node* a = c_.node(Kind::ActorFrom, n->line);
            a->a = n;
            a->type = to;
            a->assigns = n->assigns;
            return a;
        }
        if (from.nothing()) return nullptr;
        // Through a constructor of one argument.
        for (const Callable& k : target.constructors) {
            if (k.params.size() >= 1 && k.required <= 1 && !k.params[0].object() && cost(n, k.params[0]) >= 0) {
                return create(to, {n}, n->line);
            }
        }
        return nullptr;
    }
    if (to.pointer()) {
        if (from.pointer()) {
            if (same_type(from, to)) return n;
            const bool up = from.base == Base::Class && to.base == Base::Class && from.pointers == to.pointers &&
                            (from.pointers == 1 ? c_.derives(from.id, to.id) >= 0 : false);
            const bool to_void = to.base == Base::Void && to.pointers == 1;
            if (!up && !to_void && !forced) return nullptr;
        } else if (!(n->kind == Kind::Const && from.integer() && n->value.i == 0) && !(forced && from.integer())) {
            return nullptr;
        }
        Node* k = c_.node(Kind::Convert, n->line);
        k->a = n;
        k->type = to;
        k->assigns = n->assigns;
        return k;
    }
    if (!to.arithmetic()) return nullptr;
    if (from.pointer()) {
        if (to.base != Base::Bool && !forced) return nullptr;
        if (to.real()) return nullptr;
    } else if (!from.arithmetic()) {
        return nullptr;
    }
    if (same_type(from, to)) return n;
    Node* k = c_.node(Kind::Convert, n->line);
    k->a = n;
    k->type = to;
    k->assigns = n->assigns;
    return k;
}

// How far an argument is from a parameter: 0 fits exactly, -1 does not fit.
int Parser::cost(Node* n, const Type& to)
{
    Type from = n->type;
    if (from.array()) {
        if (from.dims > 1) return -1;
        from = from.element();
        ++from.pointers;
    }
    if (to.object()) {
        if (from.object()) {
            const int steps = c_.derives(from.id, to.id);
            return steps < 0 ? -1 : steps;
        }
        if (to.ref && !to.is_const) return -1;
        if (from.nothing()) return -1;
        const Class& target = c_.class_of(to);
        if (target.name == "Actor") {
            return from.pointer() && from.pointers == 1 && from.base == Base::Class && c_.derives(from.id, to.id) >= 0
                       ? 30 : -1;
        }
        int best = -1;
        for (const Callable& k : target.constructors) {
            if (k.params.empty() || k.required > 1 || k.params[0].object()) continue;
            const int inner = cost(n, k.params[0]);
            if (inner >= 0 && (best < 0 || inner < best)) best = inner;
        }
        return best < 0 ? -1 : best + 30;
    }
    if (to.ref && !to.is_const) {
        if (!same_type(from, to.plain()) || n->type.array()) return -1;
        return n->lvalue ? 0 : 1;
    }
    if (to.pointer()) {
        if (from.pointer()) {
            if (same_type(from, to)) return 0;
            if (to.base == Base::Void && to.pointers == 1) return 9;
            if (from.base == Base::Class && to.base == Base::Class && from.pointers == 1 && to.pointers == 1) {
                const int steps = c_.derives(from.id, to.id);
                return steps < 0 ? -1 : steps;
            }
            return -1;
        }
        return n->kind == Kind::Const && from.integer() && n->value.i == 0 && from.base != Base::Bool ? 4 : -1;
    }
    if (!to.arithmetic()) return -1;
    if (from.pointer()) return to.base == Base::Bool ? 12 : -1;
    if (!from.arithmetic()) return -1;
    if (same_type(from, to.plain())) return 0;
    if (from.real()) return to.real() ? 1 : 3;
    if (to.base == Base::Int && (from.base == Base::Bool || from.base == Base::Char || from.base == Base::UChar ||
                                 from.base == Base::Short || from.base == Base::UShort || from.base == Base::Enum)) {
        return 1;
    }
    if (to.base == Base::Enum) return 5;
    return 3;
}

const Callable* Parser::choose(const Overloads& candidates, const std::vector<Node*>& args, const std::string& what)
{
    const Callable* best = nullptr;
    int best_cost = 0;
    bool tie = false;
    for (const Callable& k : candidates) {
        if (args.size() > k.params.size() || args.size() < k.required) continue;
        int total = 0;
        bool fits = true;
        for (std::size_t i = 0; i < args.size() && fits; ++i) {
            const int one = cost(args[i], k.params[i]);
            fits = one >= 0;
            total += one;
        }
        if (!fits) continue;
        if (best == nullptr || total < best_cost) {
            best = &k;
            best_cost = total;
            tie = false;
        } else if (total == best_cost) {
            tie = true;
        }
    }
    if (best == nullptr) skip("no fitting '" + what + "'");
    if (tie) skip("two equally fitting '" + what + "'");
    return best;
}

// What goes into the register of a parameter.
Node* Parser::argument(Node* n, const Type& to, bool script)
{
    if (to.object()) {
        Node* o = convert(n, to, false);
        if (o == nullptr) skip("an argument of another type");
        if (to.ref || !script) return o; // its address; an API function copies it itself
        Node* k = c_.node(Kind::CopyOf, n->line);
        k->a = o;
        k->type = to.plain();
        k->assigns = o->assigns;
        return k;
    }
    if (!to.ref) {
        Node* v = convert(n, to, false);
        if (v == nullptr) skip("an argument of another type");
        return v;
    }
    Node* v = n;
    if (!(n->lvalue && same_type(n->type, to.plain()))) v = convert(n, to, false);
    if (v == nullptr) skip("an argument of another type");
    if (v->lvalue) needs_address(v);
    Node* k = c_.node(Kind::RefTo, n->line);
    k->a = v;
    k->type = to.plain();
    k->assigns = v->assigns;
    return k;
}

Node* Parser::call(const Overloads& candidates, Node* self, std::vector<Node*> args, int line, const std::string& what)
{
    const Callable* k = choose(candidates, args, what);
    Node* n = c_.node(Kind::Call, line);
    n->call = k;
    n->a = self;
    n->assigns = true;
    const bool script = k->script != nullptr;
    for (std::size_t i = 0; i < args.size(); ++i) n->args.push_back(argument(args[i], k->params[i], script));
    for (std::size_t i = args.size(); i < k->params.size(); ++i) {
        if (script) {
            n->args.push_back(argument(k->script->defaults[i], k->params[i], true));
        } else {
            Node* d = c_.node(Kind::Const, line);
            d->type = k->params[i].plain();
            // A register value as it is, also for references.
            if (d->type.object() || k->params[i].ref) {
                d->type = simple(Base::Void);
                d->type.pointers = 1;
            }
            d->value = k->api->params[i].value;
            n->args.push_back(d);
        }
    }
    if (script) f_.calls.push_back(k->script);
    n->type = k->ret.plain();
    n->lvalue = k->ret.ref;
    if (k->ret.object() && !k->ret.ref && !c_.class_of(k->ret).problem.empty()) skip(c_.class_of(k->ret).problem);
    return n;
}

Node* Parser::create(const Type& type, std::vector<Node*> args, int line)
{
    const Class& cls = c_.class_of(type);
    if (!cls.problem.empty()) skip(cls.problem);
    if (args.size() == 1) {
        Node* one = value_of(args[0]);
        if (const int actor = api().class_ids.at("Actor"); one->kind == Kind::Const && one->type.integer() &&
                                                           one->value.i == 0 && c_.derives(type.id, actor) >= 0) {
            // NULL is no actor, and no name.
            Type t = simple(Base::Class);
            t.id = static_cast<std::int16_t>(actor);
            t.pointers = 1;
            args[0] = one = convert(one, t, false);
        }
        if (one->type.object() && c_.derives(one->type.id, type.id) >= 0) return one; // a copy
        if (cls.name == "Actor") {
            Node* a = convert(one, type, false);
            if (a == nullptr) skip("an Actor from something else");
            return a;
        }
    }
    Node* n = c_.node(Kind::Create, line);
    n->type = type.plain();
    n->type.is_const = false;
    if (args.empty()) return n;
    Node* k = call(cls.constructors, nullptr, std::move(args), line, cls.name);
    n->call = k->call;
    n->args = k->args;
    n->assigns = true;
    return n;
}

Node* Parser::field(Node* object, const std::string& name, int line)
{
    for (int c = object->type.id; c >= 0; c = c_.class_at(c).base) {
        const auto it = c_.class_at(c).fields.find(name);
        if (it == c_.class_at(c).fields.end()) continue;
        needs_address(object);
        Node* n = c_.node(Kind::FieldOf, line);
        n->a = object;
        n->value.i = it->second.offset;
        n->type = it->second.type;
        n->lvalue = true;
        n->assigns = object->assigns;
        return n;
    }
    skip("no field '" + name + "'");
}

Node* Parser::method(Node* object, const std::string& name, std::vector<Node*> args, int line)
{
    needs_address(object);
    for (int c = object->type.id; c >= 0; c = c_.class_at(c).base) {
        const Class& cls = c_.class_at(c);
        const auto it = cls.methods.find(name);
        if (it == cls.methods.end()) continue;
        // A name in a class hides those of its bases in C++, but not in CINT.
        const bool any = std::any_of(it->second.begin(), it->second.end(), [&](const Callable& k) {
            if (args.size() > k.params.size() || args.size() < k.required) return false;
            for (std::size_t i = 0; i < args.size(); ++i) {
                if (cost(args[i], k.params[i]) < 0) return false;
            }
            return true;
        });
        if (any || cls.base < 0) return call(it->second, object, std::move(args), line, cls.name + "::" + name);
    }
    skip("no method '" + name + "'");
}

Node* Parser::format_call(const Callable& callable, std::vector<Node*> args, int line)
{
    const std::size_t fixed = callable.params.size() - 1;
    if (args.size() < fixed + 1) skip("too few arguments for a format");
    Node* n = c_.node(Kind::Format, line);
    n->call = &callable;
    n->assigns = true;
    n->type = callable.ret.plain();
    for (std::size_t i = 0; i < args.size(); ++i) {
        if (i <= fixed) {
            n->args.push_back(argument(args[i], callable.params[i], false));
        } else {
            Node* v = value_of(args[i]);
            if (v->type.nothing()) skip("a format argument without a value");
            n->args.push_back(v);
        }
    }
    return n;
}

// A method of the script object's own API class (`SetIcon(...)` in a constructor or callback).
Node* Parser::call_base(const std::string& name, std::vector<Node*> args, int line)
{
    if (f_.owner == nullptr || f_.owner->base.empty()) return nullptr;
    const auto id = api().class_ids.find(f_.owner->base);
    if (id == api().class_ids.end()) return nullptr;
    const Class& base = api().classes[static_cast<std::size_t>(id->second)];
    const auto it = base.methods.find(name);
    if (it == base.methods.end()) return nullptr;
    void* at = f_.owner->is_script_object ? c_.address(f_.owner->object_name, "", true) : nullptr;
    if (at == nullptr) {
        // A helper has no object: its arguments are worked out and nothing happens.
        const Callable* k = choose(it->second, args, name);
        if (k->ret.object() || k->ret.ref) skip("a call without an object");
        Node* result = number(0, Base::Int, line);
        if (!k->ret.nothing()) result = convert(result, k->ret, true);
        for (auto a = args.rbegin(); a != args.rend(); ++a) {
            Node* n = c_.node(Kind::Comma, line);
            n->a = *a;
            n->b = result;
            n->type = result->type;
            n->assigns = true;
            result = n;
        }
        return result;
    }
    Node* self = c_.node(Kind::Global, line);
    self->type = simple(Base::Class);
    self->type.id = static_cast<std::int16_t>(id->second);
    self->value.p = at;
    self->lvalue = true;
    return call(it->second, self, std::move(args), line, name);
}

Node* Parser::call_named(const std::string& name, std::vector<Node*> args, int line)
{
    if (names_.contains(name)) skip("calls a variable");
    if (const Overloads* own = own_methods(name)) {
        Node* self = f_.owner->is_stateless_helper ? nullptr : dereference_this(line);
        return call(*own, self, std::move(args), line, name);
    }
    if (Node* n = call_base(name, args, line)) return n;
    if (const auto it = c_.functions_.find(name); it != c_.functions_.end()) {
        return call(it->second, nullptr, std::move(args), line, name);
    }
    const auto it = api().functions.find(name);
    if (it == api().functions.end()) skip("calls '" + name + "', which is not known");
    if ((it->second.front().api->flags & ApiFunction::kVariadic) != 0) {
        return format_call(it->second.front(), std::move(args), line);
    }
    return call(it->second, nullptr, std::move(args), line, name);
}

// ---------------------------------------------------------------- operators

bool is_comparison(const std::string& op)
{
    return op == "==" || op == "!=" || op == "<" || op == "<=" || op == ">" || op == ">=";
}

Type common(const Type& a, const Type& b)
{
    // CINT works every number out as a double.
    if (a.real() || b.real()) return simple(Base::Double);
    if (a.base == Base::ULong || b.base == Base::ULong) return simple(Base::ULong);
    if (a.base == Base::Long || b.base == Base::Long) return simple(Base::Long);
    if (a.base == Base::UInt || b.base == Base::UInt) return simple(Base::UInt);
    return simple(Base::Int);
}

Node* Parser::object_operation(const std::string& op, Node* l, Node* r, int line)
{
    const std::string name = "operator" + op;
    if (l->type.object()) {
        for (int c = l->type.id; c >= 0; c = c_.class_at(c).base) {
            if (c_.class_at(c).methods.contains(name)) {
                return method(l, name, r != nullptr ? std::vector<Node*>{r} : std::vector<Node*>{}, line);
            }
        }
    }
    const auto it = api().functions.find(name);
    if (it == api().functions.end() || r == nullptr) skip("operator " + op + " on an object");
    return call(it->second, nullptr, {l, r}, line, name);
}

Node* Parser::operation(const std::string& op, Node* l, Node* r, int line)
{
    if (l->type.object() || r->type.object()) return object_operation(op, l, r, line);
    l = value_of(l);
    r = value_of(r);
    Node* n = c_.node(Kind::Binary, line);
    n->op = op;
    n->assigns = l->assigns || r->assigns;
    const Type& a = l->type;
    const Type& b = r->type;
    if (a.nothing() || b.nothing()) skip("a function without a result as a value");
    const auto zero = [](const Node* k) { return k->kind == Kind::Const && k->type.integer() && k->value.i == 0; };
    if (a.pointer() || b.pointer()) {
        if (is_comparison(op)) {
            if (!(a.pointer() && b.pointer()) && !zero(l) && !zero(r)) skip("compares a pointer with a number");
            n->type = simple(Base::Bool);
            if (a.text() && b.text() && (op == "==" || op == "!=")) n->op = op == "==" ? "text==" : "text!=";
        } else if ((op == "+" || op == "-") && a.pointer() && b.integer()) {
            n->type = a;
        } else if (op == "+" && b.pointer() && a.integer()) {
            std::swap(l, r);
            n->type = l->type;
        } else {
            skip("operator " + op + " on a pointer");
        }
        n->a = l;
        n->b = r;
        return n;
    }
    const Type t = common(a, b);
    const bool shift = op == "<<" || op == ">>";
    const Type of = shift ? common(a, simple(Base::Int)) : t;
    if (of.real() && (op == "%" || op == "&" || op == "|" || op == "^" || shift)) skip("operator " + op + " on a number with a point");
    if (shift && b.real()) skip("shifts by a number with a point");
    l = convert(l, of, true);
    r = convert(r, shift ? common(b, simple(Base::Int)) : t, true);
    n->a = l;
    n->b = r;
    n->type = is_comparison(op) ? simple(Base::Bool) : of;
    // Sizes of arrays and case values are often written as sums.
    const auto plain = [](const Node* k) {
        while (k->kind == Kind::Convert && k->a->type.integer() && k->type.integer()) k = k->a;
        return k;
    };
    const Node* x = plain(l);
    const Node* y = plain(r);
    if (x->kind == Kind::Const && y->kind == Kind::Const && of.base == Base::Int) {
        const std::int64_t p = x->value.i;
        const std::int64_t q = y->value.i;
        std::optional<std::int64_t> v;
        if (op == "+") v = p + q;
        if (op == "-") v = p - q;
        if (op == "*") v = p * q;
        if (op == "|") v = p | q;
        if (op == "&") v = p & q;
        if (op == "/" && q > 0) v = p / q;
        if (op == "<<" && q >= 0 && q < 31) v = p * (std::int64_t{1} << q);
        if (v) return number(static_cast<std::int32_t>(static_cast<std::uint64_t>(*v)), Base::Int, line);
    }
    return n;
}

Node* Parser::assign(Node* to, Node* from, int line)
{
    if (!to->lvalue || to->type.array()) skip("assigns to something that is no variable");
    if (to->type.pointer() && from->kind == Kind::Deref && from->type.object()) from = from->a; // CINT keeps the address
    Node* v = convert(from, to->type, false);
    if (v == nullptr) skip("assigns a value of another type");
    if (to->type.pointer()) kept(v);
    Node* n = c_.node(Kind::Assign, line);
    n->a = to;
    n->b = v;
    n->type = to->type;
    n->assigns = true;
    n->lvalue = to->type.object();
    return n;
}

Node* Parser::update(const std::string& op, Node* to, Node* from, int line)
{
    if (to->type.object()) return object_operation(op + "=", to, from, line);
    if (!to->lvalue || to->type.array()) skip("changes something that is no variable");
    from = value_of(from);
    if (from->type.object()) skip("an object in a compound assignment");
    Node* n = c_.node(Kind::Update, line);
    n->left = c_.node(Kind::Placeholder, line);
    n->left->type = to->type;
    n->right = c_.node(Kind::Placeholder, line);
    n->right->type = from->type;
    if (from->kind == Kind::Const) n->right = from;
    n->a = to;
    n->b = from;
    n->c = convert(operation(op, n->left, n->right, line), to->type, false);
    if (n->c == nullptr) skip("a compound assignment of another type");
    n->type = to->type;
    n->assigns = true;
    return n;
}

Node* Parser::assignment()
{
    Node* l = ternary();
    const Token& t = peek();
    if (t.kind != TokKind::Punct) return l;
    if (t.text == "=") {
        ++pos_;
        return assign(l, assignment(), t.line);
    }
    static const std::unordered_set<std::string> kOps = {"+=", "-=", "*=", "/=", "%=", "<<=", ">>=", "&=", "|=", "^="};
    if (kOps.contains(t.text)) {
        ++pos_;
        return update(t.text.substr(0, t.text.size() - 1), l, assignment(), t.line);
    }
    return l;
}

Node* Parser::ternary()
{
    Node* test = binary(0);
    if (!is("?")) return test;
    const int line = peek().line;
    ++pos_;
    Node* n = c_.node(Kind::Choose, line);
    n->a = truth(test);
    n->b = value_of(expression());
    expect(":");
    n->c = value_of(assignment());
    n->assigns = true;
    const Type& x = n->b->type;
    const Type& y = n->c->type;
    if (x.arithmetic() && y.arithmetic()) {
        const Type t = same_type(x, y) ? x : common(x, y);
        n->b = convert(n->b, t, true);
        n->c = convert(n->c, t, true);
        n->type = t;
    } else if (same_type(x, y)) {
        if (x.nothing()) skip("a choice between functions without results");
        n->type = x;
    } else if (Node* c = convert(n->c, x, false); c != nullptr && x.pointer()) {
        n->c = c;
        n->type = x;
    } else if (Node* b = convert(n->b, y, false); b != nullptr && y.pointer()) {
        n->b = b;
        n->type = y;
    } else {
        skip("a choice between different types");
    }
    return n;
}

Node* Parser::binary(int level)
{
    static const std::vector<std::vector<std::string>> kLevels = {
        {"||"}, {"&&"}, {"|"}, {"^"}, {"&"}, {"==", "!="}, {"<", "<=", ">", ">="}, {"<<", ">>"}, {"+", "-"}, {"*", "/", "%"}};
    if (level == static_cast<int>(kLevels.size())) return unary();
    Node* l = binary(level + 1);
    for (;;) {
        const Token& t = peek();
        const auto& ops = kLevels[static_cast<std::size_t>(level)];
        if (t.kind != TokKind::Punct || std::find(ops.begin(), ops.end(), t.text) == ops.end()) return l;
        ++pos_;
        std::string op = t.text;
        if (level == 6 && op.size() == 1 && take("=")) op += "="; // CINT reads over the blank in `< =`
        Node* r = binary(level + 1);
        if (level < 2) {
            Node* n = c_.node(level == 0 ? Kind::Or : Kind::And, t.line);
            n->a = truth(l);
            n->b = truth(r);
            n->type = simple(Base::Bool);
            n->assigns = l->assigns || r->assigns;
            l = n;
        } else {
            l = operation(op, l, r, t.line);
        }
    }
}

Node* Parser::unary()
{
    const int line = peek().line;
    if (is("(")) {
        // A cast, if a type and something to convert follow.
        std::size_t i = pos_ + 1;
        if (std::optional<Type> t = c_.type_at(toks_, i, end_)) {
            while (i < end_ && (toks_[i].text == "*" || toks_[i].text == "const")) {
                if (toks_[i].text == "*") ++t->pointers;
                ++i;
            }
            if (i + 1 < end_ && toks_[i].text == ")") {
                const Token& next = toks_[i + 1];
                static const std::unordered_set<std::string> kNotValues = {";", ",", ")", "]", "}", "==", "!=", "=", "&&", "||", "?"};
                if (next.kind != TokKind::Punct || !kNotValues.contains(next.text)) {
                    pos_ = i + 1;
                    Node* v = unary();
                    Node* k = t->object() ? create(*t, {v}, line) : convert(v, *t, true);
                    if (k == nullptr) skip("a cast between these types");
                    return k;
                }
            }
        }
    }
    if (word("sizeof")) {
        ++pos_;
        Node* n = number(0, Base::UInt, line);
        const bool paren = take("(");
        std::size_t i = pos_;
        if (std::optional<Type> t = paren ? c_.type_at(toks_, i, end_) : std::nullopt) {
            pos_ = i;
            while (take("*")) ++t->pointers;
            n->value.i = c_.size_of(*t);
        } else {
            Node* e = paren ? expression() : unary();
            if (e->kind == Kind::Local && e->var->grows) {
                n->kind = Kind::SizeOf;
                n->var = e->var;
            } else {
                n->value.i = e->kind == Kind::Text ? static_cast<std::int64_t>(e->text->size()) : c_.size_of(e->type);
            }
        }
        if (paren) expect(")");
        return n;
    }
    if (word("new") || word("delete")) skip("new or delete");
    if (is("++") || is("--")) {
        const bool minus = is("--");
        ++pos_;
        Node* v = unary();
        if (!v->lvalue || v->type.array() || v->type.object()) skip("counts something that is no variable");
        Node* n = c_.node(Kind::Increment, line);
        n->a = v;
        n->type = v->type;
        n->prefix = true;
        n->minus = minus;
        n->assigns = true;
        return n;
    }
    if (take("+")) return value_of(unary());
    if (is("-") || is("~")) {
        const bool minus = is("-");
        ++pos_;
        Node* v = value_of(unary());
        if (v->type.object() && minus) return object_operation("-", v, nullptr, line);
        if (!v->type.arithmetic() || (!minus && v->type.real())) skip("a sign on something that is no number");
        if (v->kind == Kind::Const && minus) {
            if (v->type.real()) {
                Node* n = c_.node(Kind::Const, line);
                n->type = v->type;
                n->value.d = -v->value.d;
                return n;
            }
            if (v->type.base == Base::Int && v->value.i != -2147483648LL) return number(-v->value.i, Base::Int, line);
        }
        Node* n = c_.node(minus ? Kind::Negate : Kind::Complement, line);
        n->type = v->type.real() ? v->type : common(v->type, simple(Base::Int));
        n->a = convert(v, n->type, true);
        n->assigns = v->assigns;
        return n;
    }
    if (take("!")) {
        Node* v = truth(unary());
        Node* n = c_.node(Kind::Not, line);
        n->a = v;
        n->type = simple(Base::Bool);
        n->assigns = v->assigns;
        return n;
    }
    if (take("&")) return address_of(unary(), line);
    if (take("*")) return dereference(unary(), line);
    return postfix();
}

std::vector<Node*> Parser::arguments()
{
    std::vector<Node*> out;
    while (!at_end() && !is(")")) {
        out.push_back(assignment());
        if (!take(",")) break;
    }
    expect(")");
    return out;
}

Node* Parser::postfix()
{
    Node* n = primary();
    for (;;) {
        const int line = peek().line;
        if (is("->") || is(".")) {
            const bool arrow = is("->");
            ++pos_;
            if (peek().kind != TokKind::Ident) skip("a member without a name");
            const std::string member = peek().text;
            ++pos_;
            if (n->kind == Kind::This && f_.class_id < 0) {
                if (take("(")) {
                    std::vector<Node*> args = arguments();
                    if (const Overloads* own = own_methods(member)) {
                        n = call(*own, dereference_this(line), std::move(args), line, member);
                    } else {
                        n = call_base(member, std::move(args), line);
                        if (n == nullptr) skip("no method '" + member + "'");
                    }
                } else {
                    n = own_member(member, line);
                    if (n == nullptr) skip("no member '" + member + "'");
                }
                continue;
            }
            Node* object = arrow ? dereference(n, line) : n;
            if (!object->type.object()) skip("a member of something that is no object");
            n = take("(") ? method(object, member, arguments(), line) : field(object, member, line);
        } else if (is("[")) {
            Node* k = c_.node(Kind::Index, line);
            k->a = n;
            k->assigns = n->assigns;
            Type t = n->type;
            if (!t.array() && !t.pointer()) skip("an index on something that is no array");
            if (t.array()) needs_address(n);
            const std::size_t dims = t.dims;
            while (k->args.size() < std::max<std::size_t>(dims, 1) && take("[")) {
                Node* i = value_of(expression());
                expect("]");
                if (!i->type.arithmetic()) skip("an index that is no number");
                i = convert(i, simple(Base::Long), true);
                k->assigns = k->assigns || i->assigns;
                k->args.push_back(i);
            }
            if (dims == 0) {
                t = t.pointed();
                if (t.nothing()) skip("an index on void*");
            } else {
                const std::size_t used = k->args.size();
                for (std::size_t d = used; d < dims; ++d) t.dim[d - used] = t.dim[d];
                t.dims = static_cast<std::uint8_t>(dims - used);
            }
            k->type = t;
            k->lvalue = true;
            n = k;
        } else if (is("++") || is("--")) {
            if (!n->lvalue || n->type.array() || n->type.object()) skip("counts something that is no variable");
            Node* k = c_.node(Kind::Increment, line);
            k->a = n;
            k->type = n->type;
            k->minus = is("--");
            k->assigns = true;
            ++pos_;
            n = k;
        } else if (is("(")) {
            skip("calls a value");
        } else {
            return n;
        }
    }
}

Node* Parser::primary()
{
    const Token& t = peek();
    const int line = t.line;
    switch (t.kind) {
    case TokKind::IntLit: {
        ++pos_;
        const std::string digits = t.text;
        char* end = nullptr;
        const unsigned long long v = std::strtoull(digits.c_str(), &end, 0);
        bool is_unsigned = false;
        bool is_long = false;
        for (; end != nullptr && *end != '\0'; ++end) {
            if (*end == 'u' || *end == 'U') is_unsigned = true;
            else if (*end == 'l' || *end == 'L') is_long = true;
            else skip("a number written strangely: " + digits);
        }
        const bool hex = digits.size() > 1 && digits[0] == '0';
        Base b = Base::Int;
        if (v > 0x7fffffffULL || is_long || is_unsigned) {
            if (!is_long && v <= 0xffffffffULL && (is_unsigned || hex)) b = Base::UInt;
            else b = is_unsigned ? Base::ULong : Base::Long;
        }
        return number(static_cast<std::int64_t>(v), b, line);
    }
    case TokKind::FloatLit: {
        ++pos_;
        char* end = nullptr;
        const double v = std::strtod(t.text.c_str(), &end);
        const bool single = end != nullptr && (*end == 'f' || *end == 'F');
        Node* n = c_.node(Kind::Const, line);
        n->type = simple(single ? Base::Float : Base::Double);
        n->value.d = single ? static_cast<double>(static_cast<float>(v)) : v;
        return n;
    }
    case TokKind::CharLit: {
        ++pos_;
        const std::string bytes = native::cint_unescape(native::literal_body(t.text, '\''));
        return number(bytes.empty() ? 0 : static_cast<signed char>(bytes.front()), Base::Char, line);
    }
    case TokKind::StrLit: {
        std::string bytes;
        while (peek().kind == TokKind::StrLit) {
            bytes += native::cint_unescape(native::literal_body(peek().text, '"'));
            ++pos_;
        }
        Node* n = c_.node(Kind::Text, line);
        n->text = c_.literal(bytes);
        literal_sizes()[n->text->data()] = n->text->size();
        n->type = simple(Base::Char);
        n->type.pointers = 1;
        return n;
    }
    case TokKind::Punct:
        if (take("(")) {
            Node* n = expression();
            expect(")");
            return n;
        }
        if (is("::")) {
            ++pos_;
            return name();
        }
        break;
    case TokKind::Ident: return name();
    case TokKind::End: break;
    }
    skip("unexpected '" + t.text + "'");
}

Node* Parser::own_member(const std::string& name, int line)
{
    if (f_.owner == nullptr) return nullptr;
    if (f_.class_id >= 0) {
        const Class& cls = c_.class_at(f_.class_id);
        if (!cls.fields.contains(name)) return nullptr;
        return field(dereference(this_node(line), line), name, line);
    }
    const auto meta = c_.objects_.find(f_.owner->name);
    if (meta == c_.objects_.end()) return nullptr;
    for (const VarBinding& m : meta->second->members) {
        if (m.name != name) continue;
        if (!m.supported) skip("member '" + name + "' of a type that is not supported");
        Node* n = c_.node(m.is_static ? Kind::Global : Kind::Member, line);
        n->type = c_.binding_type(m);
        n->lvalue = true;
        if (m.is_static) n->value.p = c_.address(meta->second->name, name, false);
        else n->value.i = c_.member_offset(meta->second->name, name);
        return n;
    }
    return nullptr;
}

Node* Parser::name()
{
    const int line = peek().line;
    // `Type(arguments)`
    std::size_t i = pos_;
    if (std::optional<Type> t = c_.type_at(toks_, i, end_);
        t && i < end_ && toks_[i].text == "(" && !names_.contains(peek().text) && !c_.functions_.contains(peek().text) &&
        own_methods(peek().text) == nullptr) {
        pos_ = i + 1;
        std::vector<Node*> args = arguments();
        if (t->object()) return create(*t, std::move(args), line);
        if (args.empty()) return convert(number(0, Base::Int, line), *t, true);
        if (args.size() != 1) skip("a cast of several values");
        Node* k = convert(args[0], *t, true);
        if (k == nullptr) skip("a cast between these types");
        return k;
    }
    const std::string id = peek().text;
    if (peek().kind != TokKind::Ident) skip("unexpected '" + id + "'");
    ++pos_;
    if (id == "this") return this_node(line);
    if (id == "true" || id == "false") return number(id == "true", Base::Bool, line);
    if (id == "NULL" || id == "nullptr") {
        Node* n = number(0, Base::Int, line);
        n->null = true;
        return n;
    }
    if (is("::")) {
        ++pos_;
        const std::string member = peek().text;
        if (peek().kind != TokKind::Ident) skip("a name that ends in ::");
        ++pos_;
        if (is("::")) skip("a name of three parts");
        const std::string full = id + "::" + member;
        if (const auto cls = c_.script_classes_.find(id); cls != c_.script_classes_.end()) {
            if (!take("(")) skip("a member of '" + id + "' without an object");
            const auto fns = c_.functions_.find(full);
            if (fns == c_.functions_.end()) skip("'" + full + "' does not exist");
            const bool own = f_.owner != nullptr && f_.owner->name == id && !cls->second->is_stateless_helper;
            if (!own && !cls->second->is_stateless_helper) skip("calls a member of '" + id + "' without an object");
            return call(fns->second, own ? dereference_this(line) : nullptr, arguments(), line, full);
        }
        if (!api().scopes.contains(id)) skip("refers to '" + id + "', which this script does not define");
        if (take("(")) {
            const auto fns = api().functions.find(full);
            if (fns == api().functions.end()) skip("'" + full + "' does not exist");
            if ((fns->second.front().api->flags & ApiFunction::kVariadic) != 0) {
                return format_call(fns->second.front(), arguments(), line);
            }
            return call(fns->second, nullptr, arguments(), line, full);
        }
        const auto k = api().constants.find(full);
        if (k == api().constants.end()) skip("'" + full + "' does not exist");
        return constant(k->second, line);
    }
    if (take("(")) return call_named(id, arguments(), line);

    if (const auto it = names_.find(id); it != names_.end()) {
        const bool closed =
            std::find(open_blocks_.begin(), open_blocks_.end(), it->second->block) == open_blocks_.end();
        if (closed && split_.contains(id)) skip("'" + id + "' is used outside the blocks that declare it");
        Node* n = c_.node(Kind::Local, line);
        n->var = it->second;
        // Inside a loop CINT knows all of its variables, elsewhere those whose declaration ran.
        n->outside = closed && (it->second->loop == 0 ||
                                std::find(open_loops_.begin(), open_loops_.end(), it->second->loop) == open_loops_.end());
        if (n->outside) n->var->used_outside = true;
        n->type = it->second->type;
        n->lvalue = true;
        return n;
    }
    if (Node* m = own_member(id, line)) {
        outer_used_.insert(id);
        return m;
    }
    if (const auto it = c_.constants_.find(id); it != c_.constants_.end()) {
        if (c_.foreign_numbers_.contains(id)) c_.module_.uses_other_scripts = true;
        return constant(it->second, line);
    }
    if (const auto it = c_.globals_.find(id); it != c_.globals_.end()) {
        if (!it->second->supported) skip("uses unsupported global '" + id + "'");
        if (c_.object_names_.contains(id)) skip("uses the script object '" + id + "'");
        outer_used_.insert(id);
        Node* n = c_.node(Kind::Global, line);
        n->type = c_.binding_type(*it->second);
        n->value.p = c_.address("", id, false);
        n->lvalue = true;
        return n;
    }
    if (c_.object_names_.contains(id)) skip("uses the script object '" + id + "'");
    if (const auto it = c_.foreign_.find(id); it != c_.foreign_.end()) {
        c_.module_.uses_other_scripts = true;
        const VarBinding& v = *it->second;
        const std::size_t room = v.dims.size() == 1 && v.dims[0] <= 65536 ? v.dims[0] : 0;
        Node* n = c_.node(Kind::Global, line);
        const std::vector<char>* text = c_.literal(*v.const_str, room);
        n->value.p = const_cast<char*>(text->data());
        n->type = simple(Base::Char);
        n->type.dims = 1;
        n->type.dim[0] = static_cast<std::uint32_t>(text->size());
        n->lvalue = true;
        return n;
    }
    if (const auto it = api().constants.find(id); it != api().constants.end()) return constant(it->second, line);
    skip("'" + id + "' is not known");
}

// ---------------------------------------------------------------- tree to instructions

class Generator {
public:
    Generator(Compiler& compiler, ScriptFunction& function)
        : c_(compiler), f_(function), out_(*function.out), first_(static_cast<int>(function.callable.params.size()))
    {
    }

    void function()
    {
        line_ = f_.parsed->line;
        int next = first_ + Function::kReserved;
        std::uint32_t memory = 0;
        std::size_t index = 0;
        for (Var& v : f_.vars) {
            if (v.used_outside) v.declared_reg = next++;
            if (v.param) {
                v.reg = static_cast<int>(index++);
                if (!v.in_memory) continue;
            } else if (!v.in_memory) {
                v.reg = next++;
                continue;
            }
            if (v.is_ref) {
                v.in_memory = false; // the address is in the register
                continue;
            }
            v.offset = memory;
            memory += (c_.size_of(v.type) + 15) / 16 * 16;
        }
        locals_ = top_ = highest_ = next;
        memory_locals_ = memory_top_ = memory_highest_ = memory;
        if (memory > 1u << 20) skip("very large local variables");
        for (const Var& v : f_.vars) {
            if (v.param && v.in_memory) store(v.type, {first_ + Function::kMemory, v.offset}, v.reg);
        }
        statement(f_.body);
        line_ = f_.parsed->line;
        finish();
        for (auto& [name, label] : labels_) {
            if (label.at < 0) skip("goto to a label that does not exist");
        }
        out_.register_count = static_cast<std::uint16_t>((highest_ + 1) / 2 * 2);
        out_.memory = memory_highest_;
        out_.param_count = static_cast<std::uint16_t>(first_);
    }

private:
    struct Address {
        int reg = 0;
        std::int64_t offset = 0;
    };
    struct Label {
        int at = -1;
        std::vector<std::size_t> uses;
    };

    // ---- instructions
    std::size_t emit(Op op, int a = 0, int b = 0, int c = 0, std::int64_t n = 0)
    {
        Instruction i;
        i.op = op;
        i.a = static_cast<std::uint16_t>(a);
        i.b = static_cast<std::uint16_t>(b);
        i.c = static_cast<std::uint16_t>(c);
        i.n.i = n;
        out_.code.push_back(i);
        out_.lines.push_back(line_);
        return out_.code.size() - 1;
    }
    void emit_pointer(Op op, int a, int b, int c, const void* p)
    {
        const std::size_t at = emit(op, a, b, c);
        out_.code[at].n.p = const_cast<void*>(p);
    }
    void bind(Label& l)
    {
        l.at = static_cast<int>(out_.code.size());
        for (const std::size_t u : l.uses) out_.code[u].n.i = l.at;
    }
    void jump(Op op, Label& l, int a = 0, int b = 0, int c = 0)
    {
        const std::size_t at = emit(op, a, b, c, l.at);
        if (l.at < 0) l.uses.push_back(at);
    }
    int temp()
    {
        if (top_ > 60000) skip("a function that is too large");
        highest_ = std::max(highest_, top_ + 1);
        return top_++;
    }
    std::uint32_t temp_memory(std::uint32_t size)
    {
        const std::uint32_t at = memory_top_;
        memory_top_ += (size + 15) / 16 * 16;
        memory_highest_ = std::max(memory_highest_, memory_top_);
        return at;
    }
    int zero() const { return first_ + Function::kZero; }
    int memory() const { return first_ + Function::kMemory; }

    static Op load_op(const Type& t)
    {
        if (t.pointers > 0) return Op::LoadI64;
        switch (t.base) {
        case Base::Bool: return Op::LoadBool;
        case Base::Char: return Op::LoadI8;
        case Base::UChar: return Op::LoadU8;
        case Base::Short: return Op::LoadI16;
        case Base::UShort: return Op::LoadU16;
        case Base::UInt: return Op::LoadU32;
        case Base::Long:
        case Base::ULong: return Op::LoadI64;
        case Base::Float: return Op::LoadF32;
        case Base::Double: return Op::LoadF64;
        default: return Op::LoadI32;
        }
    }
    void store(const Type& t, const Address& to, int from)
    {
        Op op = Op::Store32;
        if (t.pointers > 0) op = Op::Store64;
        else if (t.base == Base::Bool || t.base == Base::Char || t.base == Base::UChar) op = Op::Store8;
        else if (t.base == Base::Short || t.base == Base::UShort) op = Op::Store16;
        else if (t.base == Base::Long || t.base == Base::ULong) op = Op::Store64;
        else if (t.base == Base::Float) op = Op::StoreF32;
        else if (t.base == Base::Double) op = Op::StoreF64;
        emit(op, to.reg, from, 0, to.offset);
    }
    int address_in_register(const Address& a, int want)
    {
        if (a.offset == 0 && want < 0) return a.reg;
        const int r = want >= 0 ? want : temp();
        emit(Op::AddImm, r, a.reg, 0, a.offset);
        return r;
    }

    void check_declared(const Node* n)
    {
        if (n->outside) emit_pointer(Op::CheckDeclared, n->var->declared_reg, 0, 0, c_.literal(n->var->name)->data());
    }

    // ---- expressions
    // The register that holds the value: `want` if given, else any. Of an object, its address.
    int value(Node* n, int want = -1);
    // Works it out for its effects only.
    void effect(Node* n)
    {
        const int mark = top_;
        switch (n->kind) {
        case Kind::Increment: increment(n, -1, false); break;
        case Kind::Comma:
            effect(n->a);
            effect(n->b);
            break;
        default: value(n); break;
        }
        top_ = mark;
    }
    Address place(Node* n);
    int increment(Node* n, int want, bool used);
    int update(Node* n, int want);
    int convert(Node* n, int want);
    int binary(Node* n, int want);
    int call(Node* n, int want, const Address* into);
    const Class& class_at_call(const Node* n) const
    {
        return api().classes[static_cast<std::size_t>(api().class_ids.at(n->call->api->scope))];
    }
    int arguments(const std::vector<Node*>& args)
    {
        if (args.empty()) return zero();
        const int base = top_;
        for (std::size_t i = 0; i < args.size(); ++i) temp();
        for (std::size_t i = 0; i < args.size(); ++i) {
            const int mark = top_;
            value(args[i], base + static_cast<int>(i));
            top_ = mark;
        }
        return base;
    }
    void test(Node* n, bool when, Label& to);

    void construct(const Type& t, const Address& at);
    void create(Node* n, const Address& at);
    // Puts an object into memory that holds none (`fresh`) or one that is replaced.
    void object_into(Node* n, const Address& at, bool fresh)
    {
        const int mark = top_;
        const Class& cls = c_.class_of(n->type);
        if (fresh && n->kind == Kind::Create) {
            create(n, at);
        } else if (fresh && n->kind == Kind::Call && !n->lvalue) {
            call(n, -1, &at);
        } else {
            copy(cls, at, value(n), fresh);
        }
        top_ = mark;
    }
    void copy(const Class& cls, const Address& at, int from, bool fresh)
    {
        const int to = address_in_register(at, -1);
        if (cls.api != nullptr) emit_pointer(fresh ? Op::CopyObject : Op::AssignObject, to, from, 0, cls.api);
        else emit(Op::CopyMemory, to, from, 0, cls.size);
    }

    // ---- statements
    void statement(Statement* s);
    void declare(const Declared& d);
    Node* as_class(Node* n, const Type& t);
    void loop(Statement* s);
    void switch_over(Statement* s);
    void finish()
    {
        const Type& t = f_.callable.ret;
        if (t.object()) construct(t, {first_ + Function::kResult, 0});
        emit(t.nothing() || t.object() ? Op::ReturnNothing : Op::Return, zero());
    }

    Compiler& c_;
    ScriptFunction& f_;
    Function& out_;
    int first_;
    int locals_ = 0;
    int top_ = 0;
    int highest_ = 0;
    std::uint32_t memory_locals_ = 0;
    std::uint32_t memory_top_ = 0;
    std::uint32_t memory_highest_ = 0;
    int line_ = 0;
    std::map<std::string, Label> labels_;
    Label* break_ = nullptr;
    Label* continue_ = nullptr;
};

Generator::Address Generator::place(Node* n)
{
    line_ = n->line;
    switch (n->kind) {
    case Kind::Local:
        check_declared(n);
        if (n->var->is_ref) return {n->var->reg, 0};
        if (!n->var->in_memory) skip("the address of a variable in a register");
        return {memory(), n->var->offset};
    case Kind::Global: return {zero(), n->value.i};
    case Kind::Member: return {first_ + Function::kThis, n->value.i};
    case Kind::Deref: {
        const int r = value(n->a);
        line_ = n->line;
        if (n->a->kind != Kind::This && n->a->kind != Kind::AddressOf) emit(Op::CheckObject, r);
        return {r, 0};
    }
    case Kind::FieldOf: {
        Address a = place(n->a);
        a.offset += n->value.i;
        return a;
    }
    case Kind::Index: {
        const Type& t = n->a->kind == Kind::Local ? n->a->var->type : n->a->type;
        if (!t.array()) {
            const int result = temp();
            int base = value(n->a);
            if (n->a->kind == Kind::Local && n->args[0]->assigns) {
                const int own = temp();
                emit(Op::Move, own, base);
                base = own;
            }
            line_ = n->line;
            emit(Op::CheckObject, base);
            const int i = value(n->args[0]);
            emit(Op::Scale, result, base, i, c_.size_of(t.pointed()));
            return {result, 0};
        }
        const Address base = place(n->a);
        const int linear = temp();
        // All dimensions make one index, which is what CINT checks.
        for (std::size_t d = 0; d < n->args.size(); ++d) {
            std::uint32_t stride = 1;
            for (std::size_t k = d + 1; k < t.dims; ++k) stride *= t.dim[k];
            const int mark = top_;
            if (d == 0 && stride == 1) {
                value(n->args[d], linear);
            } else {
                const int i = value(n->args[d]);
                emit(Op::Scale, linear, d == 0 ? zero() : linear, i, stride);
            }
            top_ = mark;
        }
        line_ = n->line;
        emit(Op::CheckIndex, linear, n->allow_end ? 1 : 0, 0, t.elements());
        emit(Op::Scale, linear, base.reg, linear, c_.size_of(t.element()));
        return {linear, base.offset};
    }
    default: break;
    }
    if (n->type.object()) return {value(n), 0};
    skip("the address of a value");
}

int Generator::value(Node* n, int want)
{
    line_ = n->line;
    const int mark = top_;
    const auto target = [&] { return want >= 0 ? want : temp(); };
    const auto done = [&](int r) {
        top_ = want >= 0 ? mark : std::max(mark, r + 1 > mark && r >= mark ? r + 1 : mark);
        return r;
    };
    const auto moved = [&](int r) {
        if (want < 0 || want == r) return r;
        emit(Op::Move, want, r);
        return done(want);
    };
    switch (n->kind) {
    case Kind::Const: {
        if (want < 0 && n->value.i == 0) return zero();
        const int r = target();
        emit(Op::Const, r, 0, 0, n->value.i);
        return r;
    }
    case Kind::SizeOf: {
        const int r = target();
        emit(Op::Const, r, 0, 0, c_.size_of(n->var->type));
        return r;
    }
    case Kind::Text: {
        const int r = target();
        emit_pointer(Op::Const, r, 0, 0, n->text->data());
        return r;
    }
    case Kind::Placeholder: return moved(n->reg);
    case Kind::This: return moved(first_ + Function::kThis);
    case Kind::Local:
        if (!n->var->in_memory && !n->var->is_ref) {
            check_declared(n);
            return moved(n->var->reg);
        }
        [[fallthrough]];
    case Kind::Global:
    case Kind::Member:
    case Kind::Deref:
    case Kind::FieldOf:
    case Kind::Index: {
        const int r = target();
        const Address a = place(n);
        if (n->type.object()) {
            emit(Op::AddImm, r, a.reg, 0, a.offset);
            const Class& cls = c_.class_of(n->type);
            if (n->kind == Kind::Local && n->var->maybe_unset && cls.api != nullptr && cls.api->has_vtable) {
                emit(Op::CheckTable, r);
            }
        } else emit(load_op(n->type), r, a.reg, 0, a.offset);
        return done(r);
    }
    case Kind::Decay:
    case Kind::AddressOf: {
        const int r = target();
        const Address a = place(n->a);
        emit(Op::AddImm, r, a.reg, 0, a.offset);
        return done(r);
    }
    case Kind::RefTo: {
        const int r = target();
        if (n->a->lvalue) {
            const Address a = place(n->a);
            emit(Op::AddImm, r, a.reg, 0, a.offset);
        } else {
            const Address a{memory(), temp_memory(8)};
            store(n->a->type, a, value(n->a));
            emit(Op::AddImm, r, a.reg, 0, a.offset);
        }
        return done(r);
    }
    case Kind::Convert: return done(convert(n, want));
    case Kind::Negate:
    case Kind::Complement: {
        const int r = target();
        const int v = value(n->a);
        const Base b = n->type.base;
        const bool wide = b == Base::Long || b == Base::ULong;
        Op op = Op::NegD;
        if (n->kind == Kind::Complement) op = wide ? Op::NotL : b == Base::UInt ? Op::NotU : Op::NotI;
        else if (!n->type.real()) op = wide ? Op::NegL : b == Base::UInt ? Op::NegU : Op::NegI;
        emit(op, r, v);
        return done(r);
    }
    case Kind::Not: {
        const int r = target();
        const int v = value(n->a);
        emit(n->a->type.real() ? Op::IsZeroD : Op::IsZero, r, v);
        return done(r);
    }
    case Kind::Binary: return done(binary(n, want));
    case Kind::And:
    case Kind::Or: {
        // Into a register of its own: `want` may be a variable the right side reads.
        const int r = temp();
        Label end;
        const bool is_or = n->kind == Kind::Or;
        emit(Op::Const, r, 0, 0, is_or ? 1 : 0);
        test(n->a, is_or, end);
        test(n->b, is_or, end);
        emit(Op::Const, r, 0, 0, is_or ? 0 : 1);
        bind(end);
        if (want >= 0) emit(Op::Move, want, r);
        return done(want >= 0 ? want : r);
    }
    case Kind::Choose: {
        const int r = temp();
        Label other;
        Label end;
        test(n->a, false, other);
        value(n->b, r);
        jump(Op::Jump, end);
        bind(other);
        value(n->c, r);
        bind(end);
        if (want >= 0) emit(Op::Move, want, r);
        return done(want >= 0 ? want : r);
    }
    case Kind::Comma:
        effect(n->a);
        return value(n->b, want);
    case Kind::Assign: {
        if (n->type.object() && n->a->kind == Kind::Local && n->a->outside && !n->a->var->is_ref) {
            // CINT makes the variable when its declaration did not run.
            const int r = target();
            const int from = value(n->b);
            const Address a{memory(), n->a->var->offset};
            line_ = n->line;
            emit(Op::AddImm, r, a.reg, 0, a.offset);
            copy(c_.class_of(n->type), {r, 0}, from, true);
            emit(Op::Const, n->a->var->declared_reg, 0, 0, 1);
            return done(r);
        }
        if (n->type.object()) {
            const int r = target();
            const int from = value(n->b);
            const Address a = place(n->a);
            line_ = n->line;
            emit(Op::AddImm, r, a.reg, 0, a.offset);
            copy(c_.class_of(n->type), {r, 0}, from, false);
            return done(r);
        }
        if (n->a->kind == Kind::Local && !n->a->var->in_memory && !n->a->var->is_ref) {
            const int r = value(n->b, n->a->var->reg);
            if (n->a->var->declared_reg >= 0) emit(Op::Const, n->a->var->declared_reg, 0, 0, 1);
            return moved(r);
        }
        const int r = target();
        int from = value(n->b);
        if (n->a->assigns && from < locals_) {
            emit(Op::Move, r, from);
            from = r;
        }
        const Address a = place(n->a);
        line_ = n->line;
        store(n->type, a, from);
        if (r != from) emit(Op::Move, r, from);
        return done(r);
    }
    case Kind::Update: return done(update(n, want));
    case Kind::Increment: return done(increment(n, want, true));
    case Kind::Call: return done(call(n, want, nullptr));
    case Kind::Format: {
        const int r = target();
        const std::size_t fixed = n->call->params.size() - 1;
        FormatSite& site = c_.module_.formats.emplace_back();
        site.function = n->call->api;
        site.fixed = static_cast<std::uint16_t>(fixed);
        for (std::size_t i = fixed + 1; i < n->args.size(); ++i) site.value_is_real.push_back(n->args[i]->type.real() ? 1 : 0);
        const int args = arguments(n->args);
        line_ = n->line;
        emit_pointer(Op::CallFormat, r, args, 0, &site);
        return done(r);
    }
    case Kind::Create:
    case Kind::ActorFrom:
    case Kind::CopyOf: {
        const int r = target();
        const Address at{memory(), temp_memory(c_.size_of(n->type))};
        if (n->kind == Kind::Create) {
            create(n, at);
            emit(Op::AddImm, r, at.reg, 0, at.offset);
        } else if (n->kind == Kind::ActorFrom) {
            const int from = value(n->a);
            emit(Op::AddImm, r, at.reg, 0, at.offset);
            emit(Op::ActorFromPointer, r, from);
        } else {
            // A parameter of a base class gets that part of the object.
            const int from = value(n->a);
            copy(c_.class_of(n->type), at, from, true);
            emit(Op::AddImm, r, at.reg, 0, at.offset);
        }
        return done(r);
    }
    }
    skip("an expression of an unknown kind");
}

int Generator::convert(Node* n, int want)
{
    const Type& to = n->type;
    const Type& from = n->a->type;
    const auto apply = [&](Op op) {
        const int r = want >= 0 ? want : temp();
        emit(op, r, value(n->a));
        return r;
    };
    if (to.pointer()) return value(n->a, want);
    if (to.real()) {
        if (from.real()) return to.base == Base::Float ? apply(Op::RealToFloat) : value(n->a, want);
        const int r = apply(from.base == Base::ULong ? Op::ULongToReal : Op::IntToReal);
        if (to.base == Base::Float) emit(Op::RealToFloat, r, r);
        return r;
    }
    if (to.base == Base::Bool) return apply(from.real() ? Op::RealToBool : Op::ToBool);
    Op narrow = Op::Move;
    int bits = 64;
    bool is_signed = true;
    switch (to.base) {
    case Base::Char: narrow = Op::ToI8; bits = 8; break;
    case Base::UChar: narrow = Op::ToU8; bits = 8; is_signed = false; break;
    case Base::Short: narrow = Op::ToI16; bits = 16; break;
    case Base::UShort: narrow = Op::ToU16; bits = 16; is_signed = false; break;
    case Base::Int:
    case Base::Enum: narrow = Op::ToI32; bits = 32; break;
    case Base::UInt: narrow = Op::ToU32; bits = 32; is_signed = false; break;
    default: break;
    }
    if (from.real()) {
        const int r = apply(Op::RealToInt);
        if (narrow != Op::Move) emit(narrow, r, r);
        return r;
    }
    if (bits == 64) return value(n->a, want);
    // Whether every value of the source type fits as it is.
    bool fits = false;
    if (from.arithmetic()) {
        int from_bits = 64;
        bool from_signed = true;
        switch (from.base) {
        case Base::Bool: from_bits = 1; from_signed = false; break;
        case Base::Char: from_bits = 8; break;
        case Base::UChar: from_bits = 8; from_signed = false; break;
        case Base::Short: from_bits = 16; break;
        case Base::UShort: from_bits = 16; from_signed = false; break;
        case Base::Int:
        case Base::Enum: from_bits = 32; break;
        case Base::UInt: from_bits = 32; from_signed = false; break;
        default: break;
        }
        fits = from_signed == is_signed ? from_bits <= bits : !from_signed && from_bits < bits;
    }
    return fits ? value(n->a, want) : apply(narrow);
}

int Generator::binary(Node* n, int want)
{
    const int r = want >= 0 ? want : temp();
    Node* l = n->a;
    Node* k = n->b;
    std::string op = n->op;
    if (n->type.pointer()) { // pointer and integer
        int p = value(l);
        if (k->assigns && p < locals_) {
            const int own = temp();
            emit(Op::Move, own, p);
            p = own;
        }
        const std::int64_t size = c_.size_of(l->type.pointed());
        emit(Op::Scale, r, p, value(k), op == "-" ? -size : size);
        return r;
    }
    int a = value(l);
    if (k->assigns && a < locals_ && a != zero()) {
        const int own = temp();
        emit(Op::Move, own, a);
        a = own;
    }
    const Type& t = l->type;
    const Base base = t.base;
    if ((op == "+" || op == "-") && base == Base::Int && t.pointers == 0 && k->kind == Kind::Const) {
        line_ = n->line;
        emit(Op::AddImmI, r, a, 0, op == "+" ? k->value.i : -k->value.i);
        return r;
    }
    const int b = value(k);
    line_ = n->line;
    if (op == "text==" || op == "text!=") {
        emit(op == "text==" ? Op::EqText : Op::NeText, r, a, b);
        return r;
    }
    const bool real = t.real();
    const bool wide = t.pointers > 0 || base == Base::Long || base == Base::ULong;
    const bool is_unsigned = t.pointers > 0 || base == Base::ULong || base == Base::UInt;
    const auto pick = [&](Op i, Op u, Op l64, Op d) { return real ? d : wide ? l64 : is_unsigned ? u : i; };
    if (op == "+") emit(pick(Op::AddI, Op::AddU, Op::AddL, Op::AddD), r, a, b);
    else if (op == "-") emit(pick(Op::SubI, Op::SubU, Op::SubL, Op::SubD), r, a, b);
    else if (op == "*") emit(pick(Op::MulI, Op::MulU, Op::MulL, Op::MulD), r, a, b);
    else if (op == "/") emit(real ? Op::DivD : is_unsigned ? Op::DivU : wide ? Op::DivL : Op::DivI, r, a, b);
    else if (op == "%") emit(is_unsigned ? Op::ModU : wide ? Op::ModL : Op::ModI, r, a, b);
    else if (op == "&") emit(Op::And, r, a, b);
    else if (op == "|") emit(Op::Or, r, a, b);
    else if (op == "^") emit(Op::Xor, r, a, b);
    else if (op == "<<") emit(wide ? Op::ShlL : is_unsigned ? Op::ShlU : Op::ShlI, r, a, b);
    else if (op == ">>") emit(is_unsigned ? Op::ShrU : Op::ShrI, r, a, b);
    else if (op == "==") emit(real ? Op::EqD : Op::Eq, r, a, b);
    else if (op == "!=") emit(real ? Op::NeD : Op::Ne, r, a, b);
    else {
        const Op less = real ? Op::LtD : is_unsigned ? Op::LtU : Op::Lt;
        const Op less_equal = real ? Op::LeD : is_unsigned ? Op::LeU : Op::Le;
        if (op == "<") emit(less, r, a, b);
        else if (op == "<=") emit(less_equal, r, a, b);
        else if (op == ">") emit(less, r, b, a);
        else if (op == ">=") emit(less_equal, r, b, a);
        else skip("operator " + op);
    }
    return r;
}

// Jumps to `to` when the condition is `when`, else goes on.
void Generator::test(Node* n, bool when, Label& to)
{
    const int mark = top_;
    if (n->kind == Kind::Not) {
        test(n->a, !when, to);
        return;
    }
    if (n->kind == Kind::And || n->kind == Kind::Or) {
        // `a && b` is false as soon as a is; `a || b` is true as soon as a is.
        const bool decided = n->kind == Kind::Or;
        if (when == decided) {
            test(n->a, when, to);
            test(n->b, when, to);
        } else {
            Label past;
            test(n->a, decided, past);
            test(n->b, when, to);
            bind(past);
        }
        return;
    }
    if (n->kind == Kind::Binary && is_comparison(n->op) && !n->b->assigns) {
        const Type& t = n->a->type;
        const bool real = t.real();
        const bool equality = n->op == "==" || n->op == "!=";
        const bool is_unsigned = t.pointers > 0 || t.base == Base::ULong;
        if (real ? !equality : equality || !is_unsigned) {
            int a = value(n->a);
            int b = value(n->b);
            line_ = n->line;
            if (real) {
                if (n->op[0] == '>') std::swap(a, b);
                const bool strict = n->op.size() == 1;
                jump(strict ? (when ? Op::JumpLtD : Op::JumpNotLtD) : (when ? Op::JumpLeD : Op::JumpNotLeD), to, 0, a, b);
            } else {
                Op op = Op::JumpEq;
                if (n->op == "==") op = when ? Op::JumpEq : Op::JumpNe;
                else if (n->op == "!=") op = when ? Op::JumpNe : Op::JumpEq;
                else if (n->op == "<") op = when ? Op::JumpLt : Op::JumpGe;
                else if (n->op == "<=") op = when ? Op::JumpLe : Op::JumpGt;
                else if (n->op == ">") op = when ? Op::JumpGt : Op::JumpLe;
                else op = when ? Op::JumpGe : Op::JumpLt;
                jump(op, to, 0, a, b);
            }
            top_ = mark;
            return;
        }
    }
    int r = value(n);
    if (n->type.real()) {
        const int b = temp();
        emit(Op::RealToBool, b, r);
        r = b;
    }
    jump(when ? Op::JumpNotZero : Op::JumpZero, to, r);
    top_ = mark;
}

int Generator::increment(Node* n, int want, bool used)
{
    const Type& t = n->type;
    const std::int64_t step = (t.pointer() ? static_cast<std::int64_t>(c_.size_of(t.pointed())) : 1) * (n->minus ? -1 : 1);
    const bool in_register = n->a->kind == Kind::Local && !n->a->var->in_memory && !n->a->var->is_ref;
    const int result = want >= 0 ? want : temp();
    Address at;
    int v = 0;
    if (in_register) {
        v = n->a->var->reg;
    } else {
        at = place(n->a);
        v = temp();
        emit(load_op(t), v, at.reg, 0, at.offset);
    }
    line_ = n->line;
    if (used && !n->prefix) emit(Op::Move, result, v);
    if (t.real()) {
        const int one = temp();
        Slot s{};
        s.d = static_cast<double>(step);
        emit(Op::Const, one, 0, 0, s.i);
        emit(Op::AddD, v, v, one);
        if (t.base == Base::Float) emit(Op::RealToFloat, v, v);
    } else if (t.base == Base::Int && t.pointers == 0) {
        emit(Op::AddImmI, v, v, 0, step);
    } else {
        emit(Op::AddImm, v, v, 0, step);
        if (t.pointers == 0) {
            switch (t.base) {
            case Base::Bool: emit(Op::ToBool, v, v); break;
            case Base::Char: emit(Op::ToI8, v, v); break;
            case Base::UChar: emit(Op::ToU8, v, v); break;
            case Base::Short: emit(Op::ToI16, v, v); break;
            case Base::UShort: emit(Op::ToU16, v, v); break;
            case Base::UInt: emit(Op::ToU32, v, v); break;
            case Base::Enum: emit(Op::ToI32, v, v); break;
            default: break;
            }
        }
    }
    if (!in_register) store(t, at, v);
    if (used && n->prefix) emit(Op::Move, result, v);
    return result;
}

int Generator::update(Node* n, int want)
{
    const int result = want >= 0 ? want : temp();
    const bool in_register = n->a->kind == Kind::Local && !n->a->var->in_memory && !n->a->var->is_ref;
    if (n->right->kind == Kind::Placeholder) {
        n->right->reg = value(n->b);
        if (n->a->assigns && n->right->reg < locals_) {
            const int own = temp();
            emit(Op::Move, own, n->right->reg);
            n->right->reg = own;
        }
    }
    if (in_register) {
        const int v = n->a->var->reg;
        n->left->reg = v;
        line_ = n->line;
        value(n->c, v);
        if (want >= 0) emit(Op::Move, result, v);
        return want >= 0 ? result : v;
    }
    const Address at = place(n->a);
    const int old = temp();
    line_ = n->line;
    emit(load_op(n->type), old, at.reg, 0, at.offset);
    n->left->reg = old;
    value(n->c, result);
    store(n->type, at, result);
    return result;
}

int Generator::call(Node* n, int want, const Address* into)
{
    const Callable& k = *n->call;
    const bool object = k.ret.object() && !k.ret.ref;
    const int result = want >= 0 ? want : temp();
    int self = zero();
    if (n->a != nullptr) {
        self = address_in_register(place(n->a), -1);
        // `list.GetActor(i)->F(i++)` and the like never change a variable that holds an address here.
    }
    const int args = arguments(n->args);
    line_ = n->line;
    // The result's register may be one an argument was read from, so it is set last.
    int to = result;
    if (object) {
        const Address at = into != nullptr ? *into : Address{memory(), temp_memory(c_.size_of(k.ret))};
        to = temp();
        emit(Op::AddImm, to, at.reg, 0, at.offset);
    }
    if (k.script != nullptr) {
        emit_pointer(Op::CallScript, to, args, self, k.script->out);
    } else {
        Op op = Op::CallApi;
        if ((k.api->flags & ApiFunction::kMember) != 0) {
            // An object whose declaration did not run has no table; IsValid says so itself.
            const bool table = class_at_call(n).api->has_vtable && std::string_view(k.api->name) != "IsValid";
            op = table ? Op::CallVirtual : Op::CallMethod;
        }
        emit_pointer(op, to, args, self, k.api);
    }
    if (object) emit(Op::Move, result, to);
    // A reference to something simple is read at once.
    if (k.ret.ref && !k.ret.object()) emit(load_op(n->type), result, result, 0, 0);
    return result;
}

void Generator::construct(const Type& t, const Address& at)
{
    const int mark = top_;
    const Class& cls = c_.class_of(t);
    if (!cls.problem.empty()) skip(cls.problem);
    if (cls.api != nullptr) {
        if (cls.api->construct == nullptr) skip("an object without a constructor");
        emit_pointer(Op::Construct, address_in_register(at, -1), 0, 0, cls.api);
        top_ = mark;
        return;
    }
    const int self = temp();
    emit(Op::AddImm, self, at.reg, 0, at.offset);
    emit(Op::ZeroMemory, self, 0, 0, cls.size);
    for (const auto& [name, f] : cls.field_order) {
        if (!f.type.element().object()) continue;
        const std::uint32_t size = c_.size_of(f.type.element());
        if (f.type.elements() > 256) skip("a large array of objects");
        for (std::uint32_t i = 0; i < f.type.elements(); ++i) {
            construct(f.type.element(), {self, static_cast<std::int64_t>(f.offset) + i * size});
        }
    }
    top_ = mark;
}

void Generator::create(Node* n, const Address& at)
{
    const int mark = top_;
    const Class& cls = c_.class_of(n->type);
    const Callable* k = n->call;
    if (k == nullptr) {
        construct(n->type, at);
        if (cls.api != nullptr || cls.constructors.empty()) return;
        for (const Callable& own : cls.constructors) {
            if (own.params.empty()) k = &own;
        }
        if (k == nullptr) skip("a struct that needs arguments");
        f_.calls.push_back(k->script);
    } else if (cls.api == nullptr) {
        construct(n->type, at);
    }
    const int args = arguments(n->args);
    line_ = n->line;
    const int self = temp();
    emit(Op::AddImm, self, at.reg, 0, at.offset);
    const int nothing = temp();
    if (k->script != nullptr) emit_pointer(Op::CallScript, nothing, args, self, k->script->out);
    else emit_pointer(Op::CallMethod, nothing, args, self, k->api);
    top_ = mark;
}

void Generator::declare(const Declared& d)
{
    const Var& v = *d.var;
    const Type& t = v.type;
    if (v.declared_reg >= 0) emit(Op::Const, v.declared_reg, 0, 0, 1);
    if (v.is_ref) {
        value(d.init, v.reg);
        return;
    }
    const Address at{memory(), v.offset};
    if (t.array()) {
        const std::uint32_t size = c_.size_of(t.element());
        if (d.init != nullptr) {
            const int from = value(d.init);
            emit(Op::CopyText, address_in_register(at, -1), from, 0, t.elements());
            return;
        }
        if (d.braces) emit(Op::ZeroMemory, address_in_register(at, -1), 0, 0, c_.size_of(t));
        if (d.construct) {
            if (t.elements() > 256) skip("a large array of objects");
            Node* fresh = c_.node(Kind::Create, line_);
            fresh->type = t.element();
            for (std::uint32_t i = 0; i < t.elements(); ++i) create(fresh, {memory(), std::int64_t{v.offset} + i * size});
        }
        for (const auto& [i, n] : d.elements) {
            const int mark = top_;
            const Address e{memory(), std::int64_t{v.offset} + std::int64_t{i} * size};
            if (n->type.object()) object_into(as_class(n, t), e, false);
            else store(t.element(), e, value(n));
            top_ = mark;
        }
        return;
    }
    if (t.object()) {
        if (d.construct) {
            Node* fresh = c_.node(Kind::Create, line_);
            fresh->type = t;
            create(fresh, at);
        } else {
            // Not straight into a variable that the value may still read.
            Node* from = as_class(d.init, t);
            if (v.declared == 1) object_into(from, at, true);
            else copy(c_.class_of(t), at, value(from), true);
        }
        return;
    }
    if (d.init == nullptr) return; // zero at first, and keeps its value when declared again
    if (v.in_memory) store(t, at, value(d.init));
    else value(d.init, v.reg);
}

// The object seen as its base class, which decides what is copied.
Node* Generator::as_class(Node* n, const Type& t)
{
    if (n->type.id == t.id) return n;
    Node* k = c_.node(Kind::CopyOf, n->line);
    k->a = n;
    k->type = t.element();
    k->type.is_const = false;
    return k;
}

void Generator::loop(Statement* s)
{
    Label top;
    Label next;
    Label end;
    Label* const outer_break = std::exchange(break_, &end);
    Label* const outer_continue = std::exchange(continue_, &next);
    if (s->first != nullptr) statement(s->first);
    if (s->kind != Statement::Kind::DoWhile && s->expr != nullptr) test(s->expr, false, end);
    bind(top);
    statement(s->body);
    bind(next);
    line_ = s->line;
    if (s->step != nullptr) effect(s->step);
    emit(Op::Tick);
    if (s->expr != nullptr) test(s->expr, true, top);
    else jump(Op::Jump, top);
    bind(end);
    break_ = outer_break;
    continue_ = outer_continue;
}

void Generator::switch_over(Statement* s)
{
    const int mark = top_;
    const int v = temp();
    value(s->expr, v);
    const bool text = s->expr->type.text();
    std::vector<Label> cases(s->list.size());
    Label end;
    Label* fallback = &end;
    for (std::size_t i = 0; i < s->list.size(); ++i) {
        const Statement* k = s->list[i];
        if (k->kind == Statement::Kind::Default) fallback = &cases[i];
        if (k->kind != Statement::Kind::Case) continue;
        const int inner = top_;
        const int c = value(k->expr);
        if (text) {
            const int same = temp();
            emit(Op::EqText, same, v, c);
            jump(Op::JumpNotZero, cases[i], same);
        } else {
            jump(Op::JumpEq, cases[i], 0, v, c);
        }
        top_ = inner;
    }
    jump(Op::Jump, *fallback);
    top_ = mark;
    Label* const outer = std::exchange(break_, &end);
    for (std::size_t i = 0; i < s->list.size(); ++i) {
        const Statement::Kind k = s->list[i]->kind;
        if (k == Statement::Kind::Case || k == Statement::Kind::Default) bind(cases[i]);
        else statement(s->list[i]);
    }
    bind(end);
    break_ = outer;
}

void Generator::statement(Statement* s)
{
    using K = Statement::Kind;
    line_ = s->line;
    top_ = locals_;
    memory_top_ = memory_locals_;
    switch (s->kind) {
    case K::Empty: break;
    case K::Block:
        for (Statement* child : s->list) statement(child);
        break;
    case K::Expression: effect(s->expr); break;
    case K::Declare:
        for (const Declared& d : s->declared) {
            declare(d);
            top_ = locals_;
        }
        break;
    case K::If: {
        Label other;
        Label end;
        test(s->expr, false, other);
        statement(s->body);
        if (s->other != nullptr) {
            jump(Op::Jump, end);
            bind(other);
            statement(s->other);
            bind(end);
        } else {
            bind(other);
        }
        break;
    }
    case K::For:
    case K::While:
    case K::DoWhile: loop(s); break;
    case K::Switch: switch_over(s); break;
    case K::Return: {
        const Type& t = f_.callable.ret;
        if (s->expr == nullptr) {
            finish();
        } else if (t.nothing()) {
            effect(s->expr);
            emit(Op::ReturnNothing);
        } else if (t.object()) {
            object_into(as_class(s->expr, t), {first_ + Function::kResult, 0}, true);
            emit(Op::ReturnNothing);
        } else {
            const int r = value(s->expr);
            emit(Op::Return, r);
        }
        break;
    }
    case K::Break:
        if (break_ == nullptr) skip("break outside a loop");
        jump(Op::Jump, *break_);
        break;
    case K::Continue:
        if (continue_ == nullptr) skip("continue outside a loop");
        jump(Op::Jump, *continue_);
        break;
    case K::Goto:
        emit(Op::Tick);
        jump(Op::Jump, labels_[s->label]);
        break;
    case K::Label: bind(labels_[s->label]); break;
    case K::Case:
    case K::Default: skip("case outside a switch");
    }
}

// ---------------------------------------------------------------- the whole script

void Compiler::read_enum_or_typedef(const std::string& raw)
{
    const native::LexResult lexed = native::lex_script(raw);
    const std::vector<Token>& toks = lexed.tokens;
    ScriptFunction scratch;
    if (toks.empty()) return;
    if (toks[0].text == "typedef") {
        std::size_t at = 1;
        const auto t = type_at(toks, at, toks.size());
        if (!t) return;
        Type type = *t;
        while (at < toks.size() && toks[at].text == "*") {
            ++type.pointers;
            ++at;
        }
        if (at + 1 < toks.size() && toks[at].kind == TokKind::Ident && toks[at + 1].text == ";") types_[toks[at].text] = type;
        return;
    }
    std::size_t open = 0;
    while (open < toks.size() && toks[open].text != "{") ++open;
    if (open == 2) types_[toks[1].text] = simple(Base::Int);
    std::int64_t next = 0;
    for (std::size_t i = open + 1; i < toks.size() && toks[i].text != "}";) {
        const std::string name = toks[i].text;
        ++i;
        if (i < toks.size() && toks[i].text == "=") {
            const std::size_t begin = ++i;
            while (i < toks.size() && toks[i].text != "," && toks[i].text != "}") ++i;
            Parser p(*this, scratch, toks, begin, i);
            const Node* n = p.constant_expression();
            if (n->kind != Kind::Const || !n->type.integer()) skip("an enumerator that is no constant");
            next = n->value.i;
        }
        Constant c;
        c.type = simple(Base::Int);
        c.value.i = next++;
        constants_[name] = c;
        if (i < toks.size() && toks[i].text == ",") ++i;
    }
}

void Compiler::read_struct(const ParsedClass& c)
{
    const int id = static_cast<int>(api().classes.size() + classes_.size());
    Class& out = classes_.emplace_back();
    out.name = c.name;
    Type self = simple(Base::Class);
    self.id = static_cast<std::int16_t>(id);
    types_[c.name] = self; // its own fields may point to it
    try {
        if (!c.base.empty()) skip("a struct with a base");
        std::uint32_t offset = 0;
        for (const std::string& raw : c.value_fields) {
            const native::LexResult lexed = native::lex_script(raw);
            ScriptFunction scratch;
            std::size_t end = lexed.tokens.size();
            while (end > 0 && lexed.tokens[end - 1].kind == TokKind::End) --end;
            Parser p(*this, scratch, lexed.tokens, 0, end);
            const auto base = p.take_type();
            if (!base) skip("a field of unknown type");
            do {
                const Declared d = p.declarator(*base, true);
                const Type& t = d.var->type;
                if (t.element().object() && (t.id == id || !class_of(t).problem.empty())) skip("a field that is an object");
                Field f{t, 0};
                const std::uint32_t size = size_of(t);
                const std::uint32_t align = t.element().object() ? 8 : std::min<std::uint32_t>(size_of(t.element()), 8);
                offset = (offset + align - 1) / align * align;
                f.offset = offset;
                offset += size;
                if (offset > 65536) skip("a very large struct");
                out.fields.emplace(d.var->name, f);
                out.field_order.emplace_back(d.var->name, f);
            } while (p.take(","));
        }
        out.size = std::max<std::uint32_t>((offset + 7) / 8 * 8, 8);
        for (const ParsedFunc& f : c.methods) {
            if (f.is_dtor) skip("a struct with a destructor");
        }
    } catch (const Skip& s) {
        out.problem = "struct " + c.name + ": " + s.why;
        out.size = std::max<std::uint32_t>(out.size, 8);
    }
}

void Compiler::add_function(const ParsedFunc& f, const ParsedClass* owner)
{
    const bool structor = f.is_ctor || f.is_dtor;
    if (owner != nullptr && !owner->is_value_struct && structor) return; // CINT runs them
    if (f.is_dtor) return;
    ScriptFunction& s = all_.emplace_back();
    ++module_.total;
    s.parsed = &f;
    s.owner = owner;
    s.out = &module_.functions.emplace_back();
    s.out->name = f.name;
    s.out->file = module_.file.c_str();
    s.out->line = f.line;
    s.callable.script = &s;
    s.callable.name = f.name;
    if (owner != nullptr && owner->is_value_struct) s.class_id = types_.at(owner->name).id;
    try {
        if (!f.parse_ok) skip(f.skip_reason);
        if (owner != nullptr && script_.defined_twice.contains(owner->name)) skip("its class is defined twice");
        if (f.is_variadic) skip("variadic parameters");
        if (f.params.size() > 32) skip("very many parameters");
        const auto type_of = [&](const std::string& text) {
            const native::LexResult lexed = native::lex_script(text);
            std::size_t at = 0;
            const auto t = type_at(lexed.tokens, at, lexed.tokens.size());
            if (!t) skip("unknown type " + text);
            Type type = *t;
            for (; at < lexed.tokens.size(); ++at) {
                if (lexed.tokens[at].text == "*") ++type.pointers;
                if (lexed.tokens[at].text == "&") type.ref = true;
            }
            return type;
        };
        bool with_default = false;
        for (const native::ParamDecl& p : f.params) {
            Type t = type_of(p.base_type);
            t.pointers = static_cast<std::uint8_t>(t.pointers + p.ptr_stars);
            t.is_const = p.is_const;
            t.ref = p.is_ref;
            if (t.nothing()) skip("a parameter of type void");
            if (t.object() && !class_of(t).problem.empty() && !t.ref) skip(class_of(t).problem);
            s.callable.params.push_back(t);
            Node* value = nullptr;
            if (!p.default_val.empty()) {
                with_default = true;
                const native::LexResult lexed = native::lex_script(p.default_val);
                std::size_t end = lexed.tokens.size();
                while (end > 0 && lexed.tokens[end - 1].kind == TokKind::End) --end;
                ScriptFunction scratch;
                Parser parser(*this, scratch, lexed.tokens, 0, end);
                value = parser.constant_expression();
                if ((value->kind != Kind::Const && value->kind != Kind::Text) || t.ref) skip("a default value that is not a constant");
            } else if (with_default) {
                skip("parameter without a default after one with a default");
            }
            s.defaults.push_back(value);
            if (!with_default) ++s.callable.required;
        }
        if (!structor) s.callable.ret = type_of(f.ret_type);
        const Type& r = s.callable.ret;
        if (r.ref) skip("returns a reference");
        if (r.object() && !class_of(r).problem.empty()) skip(class_of(r).problem);
    } catch (const Skip& why) {
        s.skipped = why.why;
    }
    const std::string key = owner != nullptr ? owner->name + "::" + f.name : f.name;
    Overloads* set = &functions_[key];
    if (s.class_id >= 0) {
        Class& cls = classes_[static_cast<std::size_t>(s.class_id) - api().classes.size()];
        set = f.is_ctor ? &cls.constructors : &cls.methods[f.name];
        if (!f.is_ctor) functions_[key].push_back(s.callable);
    }
    for (const Callable& other : *set) {
        if (other.params.size() != s.callable.params.size()) continue;
        bool same = true;
        for (std::size_t i = 0; i < other.params.size(); ++i) {
            same = same && same_type(other.params[i], s.callable.params[i]);
        }
        if (same) s.skipped = "defined twice";
    }
    set->push_back(s.callable);
}

Function::Param Compiler::entry_param(const Type& t, const Node* value) const
{
    Function::Param p;
    if (t.object()) {
        const Class& cls = class_of(t);
        if (cls.api == nullptr || (cls.api->construct == nullptr && !(t.ref && !t.is_const))) skip("a parameter the host cannot pass");
        p.kind = Function::Kind::Object;
        p.object = cls.api;
        p.reference = t.ref;
        if (p.object->construct == nullptr) skip("a parameter the host cannot pass");
    } else if (t.ref || t.pointers > 1) {
        skip("a parameter the host cannot pass");
    } else if (t.pointer()) {
        p.kind = t.text() ? Function::Kind::Text : Function::Kind::Pointer;
    } else if (t.real()) {
        p.kind = Function::Kind::Real;
        p.single = t.base == Base::Float;
    } else if (t.base == Base::Bool) {
        p.kind = Function::Kind::Bool;
    } else {
        switch (t.base) {
        case Base::Char: p.narrow = Op::ToI8; break;
        case Base::UChar: p.narrow = Op::ToU8; break;
        case Base::Short: p.narrow = Op::ToI16; break;
        case Base::UShort: p.narrow = Op::ToU16; break;
        case Base::UInt: p.narrow = Op::ToU32; break;
        case Base::Int:
        case Base::Enum: p.narrow = Op::ToI32; break;
        default: break;
        }
    }
    if (value != nullptr) {
        p.has_default = true;
        if (value->kind == Kind::Text) {
            if (!t.text()) skip("a default value of another type");
            p.value.p = const_cast<char*>(value->text->data());
        } else if (t.real()) {
            p.value.d = value->type.real() ? value->value.d : static_cast<double>(value->value.i);
        } else {
            p.value.i = value->type.real() ? static_cast<std::int64_t>(value->value.d) : value->value.i;
        }
    }
    return p;
}

void Compiler::set_entry(ScriptFunction& f) const
{
    const Type& r = f.callable.ret;
    using K = Function::Kind;
    f.out->returns = r.nothing() ? K::Nothing : r.object() ? K::Object : r.text() ? K::Text : r.pointer() ? K::Pointer
                     : r.real() ? K::Real : r.base == Base::Bool ? K::Bool : K::Integer;
    try {
        for (std::size_t i = 0; i < f.callable.params.size(); ++i) {
            f.out->params.push_back(entry_param(f.callable.params[i], f.defaults[i]));
        }
        f.out->callable = !r.object();
    } catch (const Skip&) {
        f.out->callable = false; // other functions of the script can still call it
    }
}

void Compiler::compile()
{
    module_.file = input_.path;
    std::uint32_t next_id = 1;
    script_ = native::parse_script_structure(input_, next_id);
    for (const ParsedFunc& f : script_.free_funcs) native::rename_keyword_locals(script_.tokens, f);
    for (const ParsedClass& c : script_.classes) {
        for (const ParsedFunc& f : c.methods) native::rename_keyword_locals(script_.tokens, f);
    }

    std::string whole = script_.unsupported;
    if (whole.empty()) {
        try {
            for (const auto& o : input_.objects) {
                objects_.emplace(o.class_name, &o);
                object_names_.insert(o.name);
            }
            Constant process;
            process.type = simple(Base::Int);
            process.value.i = input_.process_id;
            constants_["PROCESS_ID"] = process;
            const auto known = [&](const VarBinding& v) {
                if (!v.supported || !v.is_const || !v.dims.empty() || (!v.const_int && !v.const_float)) return false;
                Constant c;
                c.type = binding_type(v);
                c.type.is_const = false;
                if (!c.type.arithmetic()) return false;
                if (c.type.real()) c.value.d = v.const_float ? *v.const_float : static_cast<double>(*v.const_int);
                else c.value.i = v.const_int ? *v.const_int : static_cast<std::int64_t>(*v.const_float);
                constants_.emplace(v.name, c);
                return true;
            };
            for (const VarBinding& v : input_.globals) {
                if (!known(v)) globals_.emplace(v.name, &v);
            }
            for (const VarBinding& v : input_.cross_script_consts) {
                if (globals_.contains(v.name) || constants_.contains(v.name) || script_.user_types.contains(v.name)) continue;
                if (known(v)) foreign_numbers_.insert(v.name);
                else if (v.supported && v.is_const && v.const_str && v.is_cstr) foreign_.emplace(v.name, &v);
            }
            for (const std::string& raw : script_.raw_enums_typedefs) read_enum_or_typedef(raw);
            for (const ParsedClass& c : script_.classes) {
                script_classes_.emplace(c.name, &c);
                if (c.is_value_struct) read_struct(c);
            }
        } catch (const Skip& s) {
            whole = s.why;
        }
    }

    for (const ParsedClass& c : script_.classes) {
        for (const ParsedFunc& f : c.methods) {
            if (whole.empty()) {
                add_function(f, &c);
            } else {
                ++module_.total;
                module_.skipped.push_back({input_.script_index, c.name, f.name, whole});
            }
        }
    }
    for (const ParsedFunc& f : script_.free_funcs) {
        if (whole.empty()) {
            add_function(f, nullptr);
        } else {
            ++module_.total;
            module_.skipped.push_back({input_.script_index, "", f.name, whole});
        }
    }

    for (ScriptFunction& f : all_) {
        if (!f.skipped.empty()) continue;
        set_entry(f);
        try {
            Parser parser(*this, f, script_.tokens, f.parsed->body_open_tok, f.parsed->body_close_tok + 1);
            try {
                f.body = parser.function_body();
            } catch (Skip& why) {
                why.why += " (line " + std::to_string(parser.line()) + ")";
                throw;
            }
            Generator(*this, f).function();
        } catch (const Skip& why) {
            f.skipped = why.why;
        }
    }
    // A function that calls one left to CINT is left there too, at any depth.
    for (bool changed = true; changed;) {
        changed = false;
        for (ScriptFunction& f : all_) {
            if (!f.skipped.empty()) continue;
            for (const ScriptFunction* callee : f.calls) {
                if (callee->skipped.empty()) continue;
                f.skipped = "calls '" + callee->parsed->name + "', which is not compiled";
                changed = true;
                break;
            }
        }
    }
    for (ScriptFunction& f : all_) {
        const std::string owner = f.owner != nullptr ? f.owner->name : std::string();
        if (!f.skipped.empty()) {
            module_.skipped.push_back({input_.script_index, owner, f.parsed->name, f.skipped});
            f.out->code.clear();
            f.out->lines.clear();
            continue;
        }
        const bool reachable = f.owner == nullptr || f.owner->is_script_object;
        if (!reachable || !f.out->callable) continue;
        Export e;
        e.object = f.parsed->object_name;
        e.name = f.parsed->name;
        e.min_args = static_cast<int>(f.callable.required);
        e.max_args = static_cast<int>(f.callable.params.size());
        e.function = f.out;
        module_.exports.push_back(std::move(e));
    }
}

} // namespace

Module::~Module()
{
    for (const std::vector<char>& text : literals) literal_sizes().erase(text.data());
}

std::size_t literal_capacity(const char* text)
{
    const auto it = literal_sizes().find(text);
    return it != literal_sizes().end() ? it->second : 0;
}

std::unique_ptr<Module> compile_script(const native::ScriptInput& input, const Resolver& resolve)
{
    auto module = std::make_unique<Module>();
    Compiler(input, resolve, *module).compile();
    return module;
}

} // namespace oe::script::vm
