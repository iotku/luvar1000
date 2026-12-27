# Build and test image: native toolchain plus Wine for the component worker.
FROM debian:trixie-slim AS wine64
RUN apt-get update && apt-get install -y --no-install-recommends \
      g++ cmake ninja-build python3 fonts-droid-fallback xvfb xauth xdotool wine wine64 mesa-vulkan-drivers \
 && rm -rf /var/lib/apt/lists/*
ENV WINEDEBUG=-all WINEDLLOVERRIDES="mscoree=;mshtml="

# Adds 32-bit Wine for x86 components.
FROM wine64 AS wine32
RUN dpkg --add-architecture i386 && apt-get update \
 && apt-get install -y --no-install-recommends wine32:i386 libgl1:i386 libglx-mesa0:i386 libgl1-mesa-dri:i386 mesa-vulkan-drivers:i386 \
 && rm -rf /var/lib/apt/lists/*
