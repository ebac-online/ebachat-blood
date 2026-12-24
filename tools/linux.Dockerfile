# What the Linux build is linked against (tools/build-linux.sh takes its headers and libraries from here)
# and what it is tried on: a virtual screen, software Vulkan, Weston and a session bus.
FROM rust:1.99-bookworm
RUN apt-get update -qq && apt-get install -y -qq --no-install-recommends \
      libwayland-dev libharfbuzz-dev libxkbcommon-dev libxkbcommon-x11-dev libxcb-randr0-dev libvulkan-dev \
 && apt-get install -y -qq --no-install-recommends \
      mesa-vulkan-drivers xvfb xdotool weston openbox dbus-x11 xclip fonts-noto-color-emoji imagemagick \
 && rm -rf /var/lib/apt/lists/*
# nasm for tools/libs.sh; the keyring for the check of the token's store.
RUN apt-get update -qq && apt-get install -y -qq --no-install-recommends nasm gnome-keyring && rm -rf /var/lib/apt/lists/*
# A sound server whose empty output keeps real time, for the player.
RUN apt-get update && apt-get install -y --no-install-recommends pulseaudio pulseaudio-utils && rm -rf /var/lib/apt/lists/*
