#!/usr/bin/env bash
set -euo pipefail

export DEBIAN_FRONTEND=noninteractive

# Ensure non-interactive bash shells (which source ~/.bashrc via BASH_ENV) don't exit early.
if [ -f "${HOME}/.bashrc" ]; then
    sed -i '/case \$- in/,/esac/d' "${HOME}/.bashrc" 2>/dev/null || true
fi

SUDO=""
if [ "$(id -u)" -ne 0 ]; then
    SUDO="sudo"
fi

PACKAGES=(
    build-essential
    cmake
    pkg-config
    qtbase5-dev
    qtbase5-dev-tools
    libglib2.0-dev
    libxcb1-dev
    libxcb-keysyms1-dev
    dpkg-dev
    binutils
    desktop-file-utils
    xdg-utils
    python3
    dbus
    xvfb
    xauth
    xdotool
    xclip
    openbox
    x11-utils
    x11-apps
    stalonetray
)

MISSING=()
for pkg in "${PACKAGES[@]}"; do
    if ! dpkg-query -W -f='${Status}\n' "$pkg" 2>/dev/null | grep -q '^install ok installed$'; then
        MISSING+=("$pkg")
    fi
done

if [ "${#MISSING[@]}" -gt 0 ]; then
    ${SUDO} apt-get update
    ${SUDO} apt-get install -y --no-install-recommends "${MISSING[@]}"
fi

# Build the pinned Debian 10 (buster) reference toolchain image for UOS 20 amd64 ABI checks
# and .deb packaging when Docker is available.
if command -v docker >/dev/null 2>&1 && docker info >/dev/null 2>&1; then
    if ! docker image inspect slothfind-uos20-ref:buster >/dev/null 2>&1; then
        docker build -t slothfind-uos20-ref:buster - <<'EOF'
FROM debian:buster-slim@sha256:bb3dc79fddbca7e8903248ab916bb775c96ec61014b3d02b4f06043b604726dc
ENV DEBIAN_FRONTEND=noninteractive
RUN printf 'deb http://archive.debian.org/debian buster main\ndeb http://archive.debian.org/debian-security buster/updates main\n' > /etc/apt/sources.list && \
    apt-get -o Acquire::Check-Valid-Until=false update && \
    apt-get install -y --no-install-recommends \
      build-essential \
      cmake \
      pkg-config \
      qtbase5-dev \
      qtbase5-dev-tools \
      libglib2.0-dev \
      libxcb1-dev \
      libxcb-keysyms1-dev \
      dpkg-dev \
      binutils \
      desktop-file-utils \
      xdg-utils \
      python3 \
      dbus \
      xvfb \
      xauth \
      xdotool \
      xclip \
      openbox \
      x11-utils \
      x11-apps \
      stalonetray && \
    rm -rf /var/lib/apt/lists/*
EOF
    fi
fi
