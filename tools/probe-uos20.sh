#!/bin/sh
# Only read system metadata, limits and bus inventories. No service activation.
set -u
export LC_ALL=C
printf 'SlothFind UOS 20 desktop probe\n'
for file in /etc/os-release /etc/os-version; do
    if [ -r "$file" ]; then
        awk -F= '/^(ID|PRETTY_NAME|VERSION_ID|SystemName|ProductType|MajorVersion|MinorVersion|OsBuild|EditionName|BuildVersion)=/{print}' "$file"
    fi
done
printf 'dpkg_arch=%s\nkernel=%s\nlibc=%s\nsession=%s\ndesktop=%s\n' \
    "$(dpkg --print-architecture)" "$(uname -r)" "$(getconf GNU_LIBC_VERSION)" \
    "${XDG_SESSION_TYPE:-unknown}" "${XDG_CURRENT_DESKTOP:-unknown}"
# These are account-wide ceilings or kernel defaults, not a count of spare watches.
for name in max_user_watches max_user_instances max_queued_events; do
    value=unknown
    if [ -r "/proc/sys/fs/inotify/$name" ]; then
        value=$(cat "/proc/sys/fs/inotify/$name") || value=unknown
    fi
    printf 'inotify_%s=%s\n' "$name" "$value"
done
packages() {
    for pkg do
        found=$(dpkg-query -W -f='${Status} ${Version}' "$pkg" 2>/dev/null) || found=''
        case "$found" in
            'install ok installed '*) printf 'package %s %s\n' "$pkg" "${found#install ok installed }" ;;
            *) printf 'package %s absent\n' "$pkg" ;;
        esac
    done
}
printf 'runtime_packages\n'
packages libc6 libgcc1 libstdc++6 libqt5core5a libqt5gui5 libqt5widgets5 libqt5dbus5 libqt5network5 \
    libglib2.0-0 libsqlite3-0 libxcb-keysyms1 libxcb1 xdg-utils
printf 'desktop_and_optional_packages\n'
packages dde-file-manager dde-grand-search libdfm-search libdfm6-search deepin-anything-server fsearch \
    fcitx fcitx5 qtwayland5 qtbase5-dev gcc-8 cmake
if command -v gdbus >/dev/null 2>&1; then
    for bus in session system; do
        for method in ListNames ListActivatableNames; do
            if all=$(gdbus call "--$bus" --timeout 3 --dest org.freedesktop.DBus --object-path /org/freedesktop/DBus --method "org.freedesktop.DBus.$method" 2>/dev/null); then
                matches=$(printf '%s\n' "$all" | tr "'" '\n' | grep -Ei '^(org\.freedesktop\.FileManager1|com\.deepin\..*(Anything|Search)|org\.deepin\..*(Anything|Search))$' | sort -u | paste -sd, -)
                printf 'dbus %s %s %s\n' "$bus" "$method" "${matches:-none}"
            else printf 'dbus %s %s unavailable\n' "$bus" "$method"; fi
        done
    done
fi
printf 'functional_checks=not_run\n'
