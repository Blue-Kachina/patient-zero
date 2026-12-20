// SPDX-License-Identifier: MIT
#pragma once

#include <cstddef>
#include <cstdint>
#include <fstream>
#include <span>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

namespace sbtest {

inline std::vector<std::byte> read_file_bytes(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) throw std::runtime_error("cannot open " + path);
    std::vector<char> raw((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    std::vector<std::byte> out(raw.size());
    for (std::size_t i = 0; i < raw.size(); ++i) out[i] = static_cast<std::byte>(raw[i]);
    return out;
}

inline std::string read_file_text(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) throw std::runtime_error("cannot open " + path);
    return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

inline std::string vectors_dir() { return SB_VECTORS_DIR; }

// 8-aligned byte buffer (for policies that need aligned 64-bit header words).
struct AlignedBytes {
    std::vector<std::uint64_t> words;
    explicit AlignedBytes(std::size_t n) : words((n + 7) / 8, 0), size_(n) {}
    AlignedBytes(std::span<const std::byte> src) : AlignedBytes(src.size()) {
        std::copy(src.begin(), src.end(), span().begin());
    }
    std::span<std::byte> span() { return {reinterpret_cast<std::byte*>(words.data()), size_}; }

private:
    std::size_t size_;
};

// Deterministic xorshift64* PRNG (test-local; sequences are not shared with Python).
struct Rng {
    std::uint64_t s;
    explicit Rng(std::uint64_t seed) : s(seed ? seed : 0x9E3779B97F4A7C15ull) {}
    std::uint64_t next() {
        s ^= s >> 12;
        s ^= s << 25;
        s ^= s >> 27;
        return s * 2685821657736338717ull;
    }
    std::uint64_t below(std::uint64_t n) { return n ? next() % n : 0; }
};

}  // namespace sbtest
