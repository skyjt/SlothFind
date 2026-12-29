#!/bin/sh
# Run in a clean build directory as a normal user (see packaging/release.Dockerfile).
set -eu
export LC_ALL=C.UTF-8
src=$(cd "$(dirname "$0")/.." && pwd)
cmake -S "$src" -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr -DBUILD_TESTING=ON
deb_version=$(cat build/slothfind-deb-version)
version=$(printf '%s' "$deb_version" | sed 's/~beta/-beta./')
if ! printf '%s\n' "$version" | grep -Eq '^[0-9]+\.[0-9]+\.[0-9]+(-beta\.[1-9][0-9]*)?$' ||
    [ "${1:-v$version}" != "v$version" ]; then
    echo "Expected tag v$version for this build, got ${1:-none}" >&2
    exit 1
fi

cmake --build build -- -j2
(
    cd build
    # CMake omits some tests when a desktop dependency is missing.
    ctest -N > tests.list
    for test in index_cache core_contract live_index cli_file_tree desktop_workflow resident_x11 live_search_x11 drop_x11; do
        grep -q ": $test$" tests.list || { echo "Missing test: $test" >&2; exit 1; }
    done
    ctest --output-on-failure
)

"$src/tools/package-dev.sh" build deb
deb="slothfind_${deb_version}_amd64.deb"
(cd deb && sha256sum -c "$deb.sha256")
test "$(dpkg-deb -f "deb/$deb" Architecture)" = amd64
test "$(dpkg-deb -f "deb/$deb" Version)" = "$deb_version"
dpkg-deb -x "deb/$deb" unpacked
# Ensure the desktop theme ships the same artwork that Qt embeds.
for size in 16 20 24 32 48 128; do
    icon="slothfind-$size.png"
    if [ "$size" = 128 ]; then icon=slothfind.png; fi
    cmp "$src/assets/$icon" "unpacked/usr/share/icons/hicolor/${size}x${size}/apps/slothfind.png"
done
cli=unpacked/usr/bin/slothfind-cli
test "$("$cli" --version)" = "slothfind-cli $version"
test "$(QT_QPA_PLATFORM=offscreen unpacked/usr/bin/slothfind --version)" = "slothfind $version"

# Use the application version in asset names, preserving Debian's ~beta ordering inside the DEB.
mkdir packages
installer="slothfind_${version}_amd64.deb"
cp "deb/$deb" "packages/$installer"
(cd packages && sha256sum "$installer" > "$installer.sha256")
python3 "$src/tools/make-beta-kit.py" "$cli" "packages/SlothFind-$version-tests.zip"
python3 "$src/tools/make-beta-kit.py" "$cli" "packages/SlothFind-$version-amd64.zip" --deb "packages/$installer"
cd packages
for file in *.zip; do sha256sum "$file" > "$file.sha256"; done
sha256sum -c ./*.sha256
