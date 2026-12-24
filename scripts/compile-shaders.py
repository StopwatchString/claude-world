#!/usr/bin/env python3
"""Compiles shaders/*.hlsl to SPIR-V (Vulkan), DXIL (Direct3D 12) and MSL
(Metal), and writes them to src/render/shader_data.cpp.

Needs the tools built by scripts/build-shader-tools.sh (or DXC and
SPIRV_CROSS in the environment).
"""
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
TOOLS = Path(os.environ.get("CW_TOOLS", ROOT / "build/tools"))
DXC = os.environ.get("DXC", str(TOOLS / "dxc-build/bin/dxc"))
SPIRV_CROSS = os.environ.get("SPIRV_CROSS", str(TOOLS / "spvc-build/spirv-cross"))


def run(*args):
    done = subprocess.run([str(a) for a in args], capture_output=True, text=True)
    if done.returncode != 0 or "warning:" in done.stderr:
        print(done.stderr, file=sys.stderr)
    if done.returncode != 0:
        sys.exit(f"failed: {' '.join(str(a) for a in args)}")


def metal_bindings(msl, hlsl):
    """SDL wants Metal buffers numbered uniforms first, then storage buffers."""
    source = re.sub(r'#include "(.*?)"', lambda m: (ROOT / "shaders" / m[1]).read_text(), hlsl.read_text())
    uniforms = sorted(int(n) for n in re.findall(r"register\(b(\d+)", source))
    storage = sorted(int(n) for n in re.findall(r"StructuredBuffer<.*?> \w+ : register\(t(\d+)", source))

    def renumber(match):
        kind, index = match[1], int(match[2])
        slot = uniforms.index(index) if kind == "constant" else len(uniforms) + storage.index(index)
        return match[0].replace(f"buffer({index})", f"buffer({slot})")

    return re.sub(r"\b(constant|device) [\w:]+& \w+ \[\[buffer\((\d+)\)\]\]", renumber, msl)


def array(name, data):
    lines = [f"constexpr uint8_t {name}[] = {{"]
    for i in range(0, len(data), 32):
        lines.append("".join(f"{b}," for b in data[i:i + 32]))
    lines.append("};")
    return "\n".join(lines)


def main():
    arrays, cases = [], []
    with tempfile.TemporaryDirectory() as tmp:
        for hlsl in sorted((ROOT / "shaders").glob("*.hlsl")):
            name, stage = hlsl.name.split(".")[:2]
            profile = {"vert": "vs_6_0", "frag": "ps_6_0"}[stage]
            spv, dxil, msl = (Path(tmp) / f"{name}.{stage}.{e}" for e in ("spv", "dxil", "msl"))
            common = [DXC, "-T", profile, "-E", "main", "-HV", "2021", "-O3", "-I", ROOT / "shaders", hlsl]
            run(*common, "-spirv", "-fspv-target-env=vulkan1.0", "-Fo", spv)
            run(*common, "-Fo", dxil)
            run(SPIRV_CROSS, spv, "--msl", "--msl-version", "20300", "--msl-decoration-binding", "--output", msl)
            text = metal_bindings(msl.read_text(), hlsl)
            if os.environ.get("CW_KEEP_MSL"):
                (Path(os.environ["CW_KEEP_MSL"]) / f"{name}.{stage}.metal").write_text(text)
            ident = f"k{name.capitalize()}{stage.capitalize()}"
            for suffix, data in (("Spirv", spv.read_bytes()), ("Dxil", dxil.read_bytes()),
                                 ("Msl", text.encode() + b"\0")):
                arrays.append(array(ident + suffix, data))
            cases.append(f'    {{"{name}.{stage}", {ident}Spirv, {ident}Dxil, {ident}Msl}},')
            print(f"{name}.{stage}: spirv {spv.stat().st_size}, dxil {dxil.stat().st_size}, msl {len(text)}")
    (ROOT / "src/render/shader_data.cpp").write_text("\n".join([
        "// Generated from shaders/ by scripts/compile-shaders.py. Do not edit.",
        '#include "render/shader_data.h"', "", "namespace render {", "", "namespace {", "",
        *arrays, "", "constexpr ShaderCode kShaders[] = {", *cases, "};", "", "} // namespace", "",
        "std::span<const ShaderCode> shader_table()", "{", "    return kShaders;", "}", "",
        "} // namespace render", ""]))


main()
