// SPDX-License-Identifier: MIT
// Minimal strict JSON reader for the frozen fixture manifest (tests only).
// Supports objects, arrays, strings without escapes beyond \" \\ \/ \n \t, numbers, bools, null.
#pragma once

#include <cctype>
#include <charconv>
#include <cstdint>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace sbtest::json {

struct Value {
    enum class Kind { null, boolean, number, string, array, object } kind = Kind::null;
    bool b = false;
    double num = 0;
    bool is_integer = false;
    std::int64_t integer = 0;
    std::string str;
    std::vector<Value> arr;
    std::map<std::string, Value> obj;

    const Value& at(const std::string& k) const {
        auto it = obj.find(k);
        if (kind != Kind::object || it == obj.end()) throw std::runtime_error("json: missing key " + k);
        return it->second;
    }
    bool is_null() const { return kind == Kind::null; }
    bool has(const std::string& k) const { return kind == Kind::object && obj.count(k) != 0; }
};

class Parser {
public:
    explicit Parser(std::string_view s) : s_(s) {}
    Value parse() {
        Value v = value();
        ws();
        if (i_ != s_.size()) throw std::runtime_error("json: trailing data");
        return v;
    }

private:
    void ws() {
        while (i_ < s_.size() && std::isspace(static_cast<unsigned char>(s_[i_]))) ++i_;
    }
    char peek() {
        ws();
        if (i_ >= s_.size()) throw std::runtime_error("json: eof");
        return s_[i_];
    }
    void expect(char c) {
        if (peek() != c) throw std::runtime_error(std::string("json: expected ") + c);
        ++i_;
    }
    bool lit(std::string_view w) {
        if (s_.substr(i_, w.size()) == w) {
            i_ += w.size();
            return true;
        }
        return false;
    }
    Value value() {
        char c = peek();
        Value v;
        if (c == '{') {
            v.kind = Value::Kind::object;
            ++i_;
            if (peek() == '}') { ++i_; return v; }
            for (;;) {
                std::string k = string();
                expect(':');
                v.obj.emplace(std::move(k), value());
                if (peek() == ',') { ++i_; continue; }
                expect('}');
                return v;
            }
        }
        if (c == '[') {
            v.kind = Value::Kind::array;
            ++i_;
            if (peek() == ']') { ++i_; return v; }
            for (;;) {
                v.arr.push_back(value());
                if (peek() == ',') { ++i_; continue; }
                expect(']');
                return v;
            }
        }
        if (c == '"') {
            v.kind = Value::Kind::string;
            v.str = string();
            return v;
        }
        if (lit("true")) { v.kind = Value::Kind::boolean; v.b = true; return v; }
        if (lit("false")) { v.kind = Value::Kind::boolean; v.b = false; return v; }
        if (lit("null")) return v;
        return number();
    }
    std::string string() {
        expect('"');
        std::string out;
        while (i_ < s_.size() && s_[i_] != '"') {
            char c = s_[i_++];
            if (c == '\\') {
                if (i_ >= s_.size()) throw std::runtime_error("json: bad escape");
                char e = s_[i_++];
                switch (e) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'n': out.push_back('\n'); break;
                    case 't': out.push_back('\t'); break;
                    default: throw std::runtime_error("json: unsupported escape");
                }
            } else {
                out.push_back(c);
            }
        }
        if (i_ >= s_.size()) throw std::runtime_error("json: unterminated string");
        ++i_;
        return out;
    }
    Value number() {
        std::size_t start = i_;
        bool integral = true;
        if (i_ < s_.size() && s_[i_] == '-') ++i_;
        while (i_ < s_.size()) {
            char c = s_[i_];
            if (std::isdigit(static_cast<unsigned char>(c))) { ++i_; continue; }
            if (c == '.' || c == 'e' || c == 'E' || c == '+' || c == '-') { integral = false; ++i_; continue; }
            break;
        }
        std::string_view t = s_.substr(start, i_ - start);
        if (t.empty()) throw std::runtime_error("json: bad token");
        Value v;
        v.kind = Value::Kind::number;
        auto r = std::from_chars(t.data(), t.data() + t.size(), v.num);
        if (r.ec != std::errc{} || r.ptr != t.data() + t.size()) throw std::runtime_error("json: bad number");
        if (integral) {
            auto ri = std::from_chars(t.data(), t.data() + t.size(), v.integer);
            v.is_integer = ri.ec == std::errc{} && ri.ptr == t.data() + t.size();
        }
        return v;
    }
    std::string_view s_;
    std::size_t i_ = 0;
};

inline Value parse(std::string_view s) { return Parser(s).parse(); }

}  // namespace sbtest::json
