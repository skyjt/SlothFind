#!/bin/sh
# Development package gate for the conservative amd64 reference userspace.
set -eu
export LC_ALL=C
[ "$#" -gt 0 ] || { echo 'Usage: check-abi.sh ELF [ELF ...]' >&2; exit 2; }
for elf do
    header=$(readelf -h "$elf")
    printf '%s\n' "$header" | grep -q 'Class:.*ELF64' || exit 1
    printf '%s\n' "$header" | grep -q 'Machine:.*Advanced Micro Devices X86-64' || exit 1
    dynamic=$(readelf -Wd "$elf")
    if printf '%s\n' "$dynamic" | grep -Eq 'libQt6|\(RPATH\)|\(RUNPATH\)'; then
        echo "Unexpected runtime path or Qt major version in $elf" >&2; exit 1
    fi
    tags=$(readelf --version-info --wide "$elf")
    if printf '%s\n' "$tags" | grep -Eq 'Name: (GLIBC_PRIVATE|Qt_5_PRIVATE_API)'; then
        echo "$elf uses a private ABI" >&2; exit 1
    fi
    for pair in GLIBC:2.28 GLIBCXX:3.4.25 CXXABI:1.3.11 Qt:5.11; do
        family=${pair%:*}
        ceiling=${pair#*:}
        newest=$(printf '%s\n' "$tags" | sed -nE "s/.*Name: ${family}_([0-9.]+)( |$).*/\1/p" | sort -V | tail -1)
        if [ -n "$newest" ]; then
            dpkg --compare-versions "$newest" le "$ceiling" || { echo "$elf needs ${family}_$newest (limit $ceiling)" >&2; exit 1; }
            printf '%s %s_%s\n' "$(basename "$elf")" "$family" "$newest"
        fi
    done
done
