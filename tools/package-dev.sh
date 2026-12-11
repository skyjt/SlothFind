#!/bin/sh
# Build from a Release tree configured with CMAKE_INSTALL_PREFIX=/usr.
set -eu
umask 022
export LC_ALL=C
[ "$#" -eq 2 ] || { echo 'Usage: package-dev.sh BUILD_DIR OUTPUT_DIR' >&2; exit 2; }
build=$(realpath "$1")
mkdir -p "$2"
out=$(realpath "$2")
tools_dir=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
[ "$(dpkg --print-architecture)" = amd64 ] || { echo 'This development package targets UOS 20 amd64.' >&2; exit 1; }
stage=$(mktemp -d)
trap 'rm -rf -- "$stage"' EXIT HUP INT TERM
pkg="$stage/pkg"
DESTDIR="$pkg" cmake --build "$build" --target install
version=$(cat "$build/slothfind-deb-version")
if command -v desktop-file-validate >/dev/null 2>&1; then
    desktop-file-validate "$pkg/usr/share/applications/slothfind.desktop"
fi
"$tools_dir/check-abi.sh" "$pkg/usr/bin/slothfind" "$pkg/usr/bin/slothfind-cli"
mkdir -p "$stage/debian" "$pkg/DEBIAN"
cat > "$stage/debian/control" <<'CONTROL'
Source: slothfind
Section: utils
Priority: optional
Maintainer: SlothFind project
Standards-Version: 4.3.0

Package: slothfind
Architecture: amd64
Description: SlothFind native file name search
CONTROL
deps=$(cd "$stage" && dpkg-shlibdeps -O -e"$pkg/usr/bin/slothfind" -e"$pkg/usr/bin/slothfind-cli")
deps=${deps#shlibs:Depends=}
[ -n "$deps" ] || { echo 'Missing runtime dependencies' >&2; exit 1; }
# Symbol inspection cannot detect the SQL grammar floor for WITHOUT ROWID tables.
sqlite_floor=3.8.2
sqlite_abi=$(printf '%s\n' "$deps" | sed -n 's/.*libsqlite3-0 (>= \([^)]*\)).*/\1/p')
if [ -n "$sqlite_abi" ] && dpkg --compare-versions "$sqlite_abi" gt "$sqlite_floor"; then
    sqlite_floor=$sqlite_abi
fi
deps=$(printf '%s\n' "$deps" | sed -E "s/libsqlite3-0( \\(>= [^)]+\\))?/libsqlite3-0 (>= $sqlite_floor)/")
cat > "$pkg/DEBIAN/control" <<CONTROL
Package: slothfind
Version: $version
Section: utils
Priority: optional
Architecture: amd64
Maintainer: SlothFind project
Depends: $deps, xdg-utils
Description: SlothFind local file name search (development build)
 Native Qt 5 desktop application with live local directory indexing and
 command-line search. Built for UOS 20 amd64 compatibility evaluation.
CONTROL
chmod 0755 "$pkg/DEBIAN"
if [ -n "$(find "$pkg" -perm /022 -print -quit)" ]; then
    echo 'A packaged path is writable by group or other users.' >&2
    exit 1
fi
package="slothfind_${version}_amd64.deb"
dpkg-deb --root-owner-group --build "$pkg" "$stage/$package"
install -m 0644 "$stage/$package" "$out/$package"
(cd "$out" && sha256sum "$package" > "$package.sha256")
