#!/usr/bin/env python3
"""One small fix to the engine's Vulkan code, made on the build runner before the game is compiled. Usage: fix_engine.py <engine>

The engine asks "is there a memory type with these properties?" but only accepts a type that has exactly these and no others.
Drivers that list host memory only as host-cached (Intel Arc, Intel laptop chips on the newer xe kernel driver, NVK, Mesa's
software driver) then lose bindless support without a word, and the first pipeline is created with an empty layout: the game
crashes at the start. A type with extra properties is fine, and the function that later picks the type already accepts one.
Doing it twice changes nothing. Stops if the engine's text is not what this was written for."""
import re, sys
path = sys.argv[1] + "/Engine/Source/Runtime/VulkanRHI/Private/VulkanMemory.cpp"
text = open(path, encoding="utf-8", newline="").read()
start = text.index("::SupportsMemoryType(")
end = text.index("return false;", start)
body = text[start:end]
if "& Properties) == Properties" in body:
    print("engine fix: already there")
    sys.exit()
new, n = re.subn(r"\(([\w.\[\]]+) == Properties\)", r"((\1 & Properties) == Properties)", body)
if n != 1:
    sys.exit(f"::error::engine fix: {n} places match, expected 1")
open(path, "w", encoding="utf-8", newline="").write(text[:start] + new + text[end:])
print("engine fix: applied")
