#pragma once

#include <string>
#include <string_view>
#include <utility>
#include <vector>

// A small JSON reader for the natural voice's data files: pronunciation
// dictionaries and the header of a safetensors file.
namespace json {

struct Value {
    enum class Type : unsigned char { Null, Bool, Number, String, Array, Object };
    Type type = Type::Null;
    bool boolean = false;
    double number = 0;
    std::string string;  // UTF-8
    std::vector<Value> array;
    std::vector<std::pair<std::string, Value>> object;  // in file order

    bool IsNull() const { return type == Type::Null; }
    bool IsString() const { return type == Type::String; }
    bool IsObject() const { return type == Type::Object; }
    bool IsArray() const { return type == Type::Array; }
    bool IsNumber() const { return type == Type::Number; }
    const Value* Find(std::string_view key) const;
};

// Parses a whole document. Returns false if it isn't valid JSON.
bool Parse(std::string_view text, Value& out);

}  // namespace json
