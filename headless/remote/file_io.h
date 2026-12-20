// SPDX-License-Identifier: GPL-3.0-or-later
// Files in the download and save sync folders. Callers manage the parent directories.
#pragma once

#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

namespace Eden::Remote {

inline std::string ReadFile(const std::string& file) {
    std::ifstream in(file, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

// A failed write or close must leave the original save sync state in place.
inline bool WriteWhole(const std::string& file, const std::string& text) {
    const std::string staged = file + ".tmp";
    std::ofstream out(staged, std::ios::binary | std::ios::trunc);
    out << text;
    out.close();
    if (out && std::rename(staged.c_str(), file.c_str()) == 0) return true;
    std::remove(staged.c_str());
    return false;
}

} // namespace Eden::Remote
