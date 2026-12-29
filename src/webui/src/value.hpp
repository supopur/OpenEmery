#pragma once
// A plain value between a page's script and its HTML: what JSON can say.

#include <string>
#include <vector>

namespace oe::webui {

struct Member;

struct Value {
    enum class Kind { Null, Bool, Number, Text, Array, Object };
    Kind kind = Kind::Null;
    bool boolean = false;
    double number = 0;
    std::string text;
    std::vector<Value> items;
    std::vector<Member> members; // in the script's order

    static Value of(bool v);
    static Value of(double v);
    static Value of(std::string v);
    const Value* find(const std::string& name) const;
    Value* find(const std::string& name);
};

struct Member {
    std::string name;
    Value value;
};

bool operator==(const Value& a, const Value& b);

} // namespace oe::webui
