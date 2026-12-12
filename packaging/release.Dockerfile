# Qt 5.11 and glibc 2.28 are part of the UOS 20 amd64 compatibility contract.
FROM debian:buster-slim@sha256:bb3dc79fddbca7e8903248ab916bb775c96ec61014b3d02b4f06043b604726dc AS toolchain
ENV DEBIAN_FRONTEND=noninteractive LC_ALL=C.UTF-8
# Buster is archived. Check signatures, but allow the stale archive timestamp.
RUN printf 'deb http://archive.debian.org/debian buster main\ndeb http://archive.debian.org/debian-security buster/updates main\n' > /etc/apt/sources.list && \
    apt-get -o Acquire::Check-Valid-Until=false update && \
    apt-get install -y --no-install-recommends \
        build-essential cmake pkg-config qtbase5-dev qtbase5-dev-tools libglib2.0-dev \
        libsqlite3-dev libxcb1-dev libxcb-keysyms1-dev dpkg-dev binutils desktop-file-utils \
        xdg-utils python3 dbus xvfb xauth xdotool xclip openbox x11-utils x11-apps \
        stalonetray fonts-noto-cjk && \
    rm -rf /var/lib/apt/lists/* && \
    useradd --create-home builder
USER builder
WORKDIR /home/builder

FROM toolchain AS build
COPY --chown=builder:builder CMakeLists.txt /src/
COPY --chown=builder:builder assets/ /src/assets/
COPY --chown=builder:builder src/ /src/src/
COPY --chown=builder:builder tests/ /src/tests/
COPY --chown=builder:builder packaging/slothfind.desktop /src/packaging/
COPY --chown=builder:builder docs/QUICKSTART.md docs/BETA-TESTS.md /src/docs/
COPY --chown=builder:builder tools/ /src/tools/
ARG RELEASE_TAG
RUN --network=none /src/tools/build-beta.sh "$RELEASE_TAG"

FROM scratch
COPY --from=build /home/builder/packages/ /
