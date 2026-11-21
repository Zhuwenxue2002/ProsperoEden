#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Reports the host tools the build uses (make toolchain). See docs/BUILDING.md.
set -uo pipefail
missing=0
need() {
    local label=$1; shift
    for command in "$@"; do
        if command -v "$command" >/dev/null 2>&1; then
            printf '  %-28s %s\n' "$label" "$(command -v "$command")"
            return
        fi
    done
    printf '  %-28s MISSING (%s)\n' "$label" "$*"
    missing=$((missing + 1))
}
echo "Compilers and LLVM 18:"
for tool in clang-18 clang++-18 ld.lld-18 llvm-ar-18 llvm-ranlib-18 llvm-nm-18 llvm-readobj-18 llvm-objcopy-18 llvm-objdump-18 llvm-symbolizer-18; do need "$tool" "$tool"; done
echo "Host compilers:"
host_cc=${HOST_CC:-clang-21}
host_cxx=${HOST_CXX:-clang++-21}
need "host C compiler" "$host_cc"
need "host C++ compiler" "$host_cxx"
echo "Host C++ <print>:"
print_flags=(-std=c++23)
if [[ -z ${HOST_CLANG_SCAN_DEPS:-} ]]; then
    # Same selection as tools/build-headless-host.sh: the distro compilers need libc++ named,
    # while nixpkgs' libcxxClang wrapper already selects it.
    print_flags+=(-stdlib=libc++)
fi
if command -v "$host_cxx" >/dev/null 2>&1; then
    print_dir=$(mktemp -d)
    printf '%s\n' '#include <print>' 'int main() { std::print("ok"); }' > "$print_dir/print.cc"
    if "$host_cxx" "${print_flags[@]}" "$print_dir/print.cc" -o "$print_dir/print" >"$print_dir/print.log" 2>&1 &&
        "$print_dir/print" >/dev/null; then
        printf '  %-28s %s\n' "host C++ <print>" "ok"
    else
        printf '  %-28s MISSING (libc++ 21 headers and runtime for <print>)\n' "host C++ <print>"
        sed 's/^/    /' "$print_dir/print.log" | head -20
        missing=$((missing + 1))
    fi
    rm -rf "$print_dir"
else
    printf '  %-28s MISSING (host C++ compiler)\n' "host C++ <print>"
fi
echo "LLVM 21:"
for tool in clang-21 clang++-21 ld.lld-21 llvm-ar-21 llvm-ranlib-21 llvm-nm-21 llvm-readobj-21 llvm-objcopy-21; do need "$tool" "$tool"; done
echo "Build tools:"
for tool in cmake ninja ccache make nasm meson rsync git; do need "$tool" "$tool"; done
need glslangValidator glslangValidator
need spirv-val spirv-val
need "bison / flex" bison
need flex flex
need autoconf autoconf
echo "Downloads and archives:"
for tool in curl wget unzip tar sha256sum; do need "$tool" "$tool"; done
echo "Python:"
if python3 -c 'import sys; sys.exit(sys.version_info < (3, 11))' 2>/dev/null; then
    printf '  %-28s %s\n' "python3 >= 3.11" "$(python3 --version)"
else
    printf '  %-28s MISSING\n' "python3 >= 3.11"; missing=$((missing + 1))
fi
for module in venv mako yaml; do
    if python3 -c "import $module" 2>/dev/null; then
        printf '  %-28s ok\n' "python3 module $module"
    else
        printf '  %-28s MISSING\n' "python3 module $module"; missing=$((missing + 1))
    fi
done
if (( missing )); then
    echo "$missing tool(s) missing (Ubuntu 26.04: see docs/BUILDING.md)."
    exit 1
fi
echo "All host tools found."
