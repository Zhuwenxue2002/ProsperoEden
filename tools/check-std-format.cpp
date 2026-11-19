// SPDX-License-Identifier: GPL-3.0-or-later
// The smallest program that needs std::format at link time, not just at compile time: the format
// string is not a literal, so the compiler cannot fold the call away and the library has to
// provide vformat. Built by tools/check-std-format.sh with the console toolchain.
#include <cstdio>
#include <format>
#include <string>

int main(int argc, char** argv) {
    const std::string name = argc > 0 && argv[0] != nullptr ? argv[0] : "probe";
    const std::string text = std::format("{} std::format {}.{}", name, 1, 2);
    std::fputs(text.c_str(), stdout);
    std::fputc('\n', stdout);
    return text.empty() ? 1 : 0;
}
