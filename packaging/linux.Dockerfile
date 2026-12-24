# Builds claude-world for x86-64 Linux, on any machine (scripts/bundle.sh).
# Debian 12's glibc keeps the result usable on distributions from 2022 on;
# libc++ is linked in.
FROM debian:12
RUN dpkg --add-architecture amd64 \
 && apt-get update \
 && apt-get install -y --no-install-recommends ca-certificates cmake make pkg-config python3 \
      clang-19 lld-19 llvm-19 libc6-dev:amd64 libgcc-12-dev:amd64 linux-libc-dev:amd64 \
      libc++-19-dev:amd64 libc++abi-19-dev:amd64 libunwind-19-dev:amd64 \
      libx11-dev:amd64 libxext-dev:amd64 libxrandr-dev:amd64 libxcursor-dev:amd64 libxfixes-dev:amd64 \
      libxi-dev:amd64 libxss-dev:amd64 libxtst-dev:amd64 libxkbcommon-dev:amd64 libwayland-dev:amd64 \
      libdecor-0-dev:amd64 libdrm-dev:amd64 libgbm-dev:amd64 libegl-dev:amd64 libgl-dev:amd64 \
      libudev-dev:amd64 libdbus-1-dev:amd64 libusb-1.0-0-dev:amd64 libwayland-bin \
 && rm -rf /var/lib/apt/lists/*
