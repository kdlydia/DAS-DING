#pragma once

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

/**
 * @file Npy.hpp
 * @brief A C-ordered little-endian .npy array of doubles or floats, read into doubles.
 */

namespace npy {

struct Array {
    size_t rows {};
    size_t columns {};
    std::vector<double> values;

    [[nodiscard]] const double* row(size_t r) const { return values.data() + r * columns; }
};

/**
 * @brief Read a .npy of '<f8' or '<f4', one or two dimensions (a scalar reads as 1 x 1).
 * @throws std::runtime_error For any other file, with the reason.
 */
[[nodiscard]] inline Array read(const std::filesystem::path& path)
{
    std::ifstream file(path, std::ios::binary);
    char magic[8] {};
    if (!file.read(magic, 8) || std::string_view(magic, 6) != "\x93NUMPY") {
        throw std::runtime_error(path.string() + " is not a .npy file");
    }
    uint32_t header_length = 0;
    if (magic[6] == 1) {
        uint16_t n = 0;
        file.read(reinterpret_cast<char*>(&n), 2);
        header_length = n;
    } else {
        file.read(reinterpret_cast<char*>(&header_length), 4);
    }
    std::string header(header_length, '\0');
    file.read(header.data(), header_length);

    const bool doubles = header.find("'<f8'") != std::string::npos;
    const bool floats = header.find("'<f4'") != std::string::npos;
    const auto shape_at = header.find("'shape': (");
    if ((!doubles && !floats) || header.find("'fortran_order': False") == std::string::npos || shape_at == std::string::npos) {
        throw std::runtime_error(path.string() + ": expected C-ordered little-endian floats, header " + header);
    }

    Array out { .rows = 1, .columns = 1, .values = {} };
    const char* shape = header.c_str() + shape_at + 10;
    if (*shape != ')') {
        size_t a = 0;
        size_t b = 0;
        const int n = std::sscanf(shape, "%zu, %zu", &a, &b);
        if (n == 2) {
            out.rows = a;
            out.columns = b;
        } else if (n == 1) {
            out.columns = a;
        } else {
            throw std::runtime_error(path.string() + ": cannot read the shape in " + header);
        }
    }

    const size_t count = out.rows * out.columns;
    out.values.resize(count);
    if (doubles) {
        file.read(reinterpret_cast<char*>(out.values.data()), static_cast<std::streamsize>(count * sizeof(double)));
    } else {
        std::vector<float> f(count);
        file.read(reinterpret_cast<char*>(f.data()), static_cast<std::streamsize>(count * sizeof(float)));
        std::ranges::copy(f, out.values.begin());
    }
    if (!file) {
        throw std::runtime_error(path.string() + " ends before its " + std::to_string(count) + " values");
    }
    return out;
}

} // namespace npy
