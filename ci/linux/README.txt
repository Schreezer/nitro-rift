NITRO RIFT for Linux (x86_64), version 0.1.0

EXPERIMENTAL: this build was made and started on a cloud machine without a graphics card. Nobody has played it on a real
Linux PC yet. Please report what you see: https://github.com/Schreezer/nitro-rift/issues

TO PLAY
  Open a terminal in this folder and run:   ./NitroRift.sh

YOU NEED
  - A 64-bit PC with a graphics card that supports Vulkan 1.3 and mesh shaders
    (roughly: NVIDIA GTX 16 / RTX 20 or newer, AMD RX 6000 or newer)
  - A recent driver: NVIDIA 570 or newer, or Mesa 25 or newer for AMD

CONTROLS
  Keyboard, Xbox or PlayStation controller. On Linux a PS5 controller rumbles, but its triggers and light bar stay plain.

IF SOMETHING IS WRONG
  - Black or blurry window, or the mouse is off, on Wayland:   ./NitroRift.sh -sdlvideodriver=x11
  - Uneven motion on a 144 Hz or 75 Hz screen: Settings > FRAME RATE > UNCAPPED
  - Too slow: Settings, choose the Performance video mode
  - Saves and settings are in ~/.config/Epic/NeonApex/Saved

LICENCE
  See LICENSE and THIRD_PARTY.md in this folder.
  NITRO RIFT uses Unreal(R) Engine. Unreal(R) is a trademark or registered trademark of Epic Games, Inc. in the United States
  of America and elsewhere. Unreal(R) Engine, Copyright 1998 - 2026, Epic Games, Inc. All rights reserved.
  The Unreal Engine code in this game is provided "as is". To the extent the law allows, there are no representations,
  warranties or conditions of any kind for it, and neither the maker of this game nor Epic Games is liable for any damage that
  comes from its use.
