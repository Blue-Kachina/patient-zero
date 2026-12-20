// SPDX-License-Identifier: MIT
// Shared plumbing for the long-lived M2 test tools (docs/08 M2). Not product code.
// Output: one JSON object per line on stdout when --json is given ("event" key), flushed
// immediately so a driver can poll a redirected file for readiness.
#pragma once

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

#include "sb/clock.hpp"
#include "sb/win/ipc.hpp"

namespace sbtool {

// Minimal JSON line builder. Keys and string values here are tool-controlled ASCII.
class JsonLine {
public:
    explicit JsonLine(std::string_view event) { s_ = "{\"event\":\""; s_ += event; s_ += '"'; }
    JsonLine& str(std::string_view k, std::string_view v) {
        key(k);
        s_ += '"';
        for (char c : v) {
            if (c == '"' || c == '\\') { s_ += '\\'; s_ += c; }
            else if (static_cast<unsigned char>(c) < 0x20) { s_ += ' '; }
            else s_ += c;
        }
        s_ += '"';
        return *this;
    }
    JsonLine& u(std::string_view k, std::uint64_t v) { key(k); s_ += std::to_string(v); return *this; }
    JsonLine& i(std::string_view k, std::int64_t v) { key(k); s_ += std::to_string(v); return *this; }
    JsonLine& f(std::string_view k, double v) {
        key(k);
        char b[64];
        std::snprintf(b, sizeof b, "%.6f", v);
        s_ += b;
        return *this;
    }
    JsonLine& b(std::string_view k, bool v) { key(k); s_ += v ? "true" : "false"; return *this; }
    JsonLine& raw(std::string_view k, std::string_view json) { key(k); s_ += json; return *this; }
    void emit() {
        s_ += "}\n";
        std::fwrite(s_.data(), 1, s_.size(), stdout);
        std::fflush(stdout);
    }

private:
    void key(std::string_view k) { s_ += ",\""; s_ += k; s_ += "\":"; }
    std::string s_;
};

inline std::string narrow(std::wstring_view w) {
    std::string s;
    s.reserve(w.size());
    for (wchar_t c : w) s += (c < 0x80) ? static_cast<char>(c) : '?';
    return s;
}
inline std::wstring widen(std::string_view s) { return std::wstring(s.begin(), s.end()); }

inline std::string hex(const std::byte* p, std::size_t n) {
    static const char* d = "0123456789abcdef";
    std::string s;
    for (std::size_t i = 0; i < n; ++i) {
        const auto v = static_cast<unsigned>(p[i]);
        s += d[v >> 4];
        s += d[v & 15];
    }
    return s;
}

// Simple "--key value" / "--flag" parser. Unknown options are an error.
class Args {
public:
    Args(int argc, char** argv) : v_(argv + 1, argv + argc) {}
    bool flag(std::string_view name) {
        for (std::size_t i = 0; i < v_.size(); ++i) {
            if (v_[i] == name) { v_.erase(v_.begin() + static_cast<std::ptrdiff_t>(i)); return true; }
        }
        return false;
    }
    bool value(std::string_view name, std::string& out) {
        for (std::size_t i = 0; i + 1 < v_.size(); ++i) {
            if (v_[i] == name) {
                out = v_[i + 1];
                v_.erase(v_.begin() + static_cast<std::ptrdiff_t>(i), v_.begin() + static_cast<std::ptrdiff_t>(i) + 2);
                return true;
            }
        }
        return false;
    }
    bool u64(std::string_view name, std::uint64_t& out) {
        std::string s;
        if (!value(name, s)) return true;
        char* end = nullptr;
        out = std::strtoull(s.c_str(), &end, 10);
        return end && *end == '\0' && !s.empty();
    }
    bool dbl(std::string_view name, double& out) {
        std::string s;
        if (!value(name, s)) return true;
        char* end = nullptr;
        out = std::strtod(s.c_str(), &end);
        return end && *end == '\0' && !s.empty();
    }
    [[nodiscard]] bool leftovers(std::string& first) const {
        if (v_.empty()) return false;
        first = v_.front();
        return true;
    }

private:
    std::vector<std::string> v_;
};

// Ctrl+C / Ctrl+Break / close -> interrupt the tool's waiter.
inline sb::win::Waiter* g_waiter = nullptr;
inline BOOL WINAPI on_console_ctrl(DWORD) {
    if (g_waiter) g_waiter->request_stop();
    return TRUE;
}
inline void install_ctrl_handler(sb::win::Waiter& w) {
    g_waiter = &w;
    ::SetConsoleCtrlHandler(on_console_ctrl, TRUE);
}

// Deliberate termination for fault-injection tests (docs/09 T07): no cleanup at all.
[[noreturn]] inline void die_now(unsigned code) {
    std::fflush(stdout);
    ::TerminateProcess(::GetCurrentProcess(), code);
    std::abort();
}

inline double ticks_to_ms(std::uint64_t ticks, std::uint64_t freq) {
    return static_cast<double>(sb::ticks_to_ns(ticks, freq)) / 1.0e6;
}

}  // namespace sbtool
