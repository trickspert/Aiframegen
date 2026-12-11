#!/usr/bin/env python3
"""Turn a compute shader's SPIR-V into HLSL for D3D11 (cs_5_0).

  gen_hlsl.py <spirv-cross> <in.spv> <out.inc> d3d   C++ raw-string with HLSL source
  gen_hlsl.py <spirv-cross> <in.spv> <out.hlsl> vk   HLSL with [[vk::]] bindings, so
      glslang can compile it back to SPIR-V and the Vulkan tests can run the
      exact HLSL the Windows build ships (independent front end, same results).

Register layout (both modes; matches windows/src/d3d_engine.cpp):
  t0 ring (Texture2DArray)  t1 src (Texture2D)      b0 PC (constants)
  u1 pyramid  u2 flow  u3 stats  u4 out (RWTexture2D)  u5 ringStore
  post passes: t8 out (sampled)  u6 final  u7 post grid  u0 (d3d) / u9 (vk) neural look buffer
Samplers are dropped: the shaders only use Load().
"""
import re
import subprocess
import sys

VK_BINDING = {  # resource name -> (binding, set) of the Vulkan engine layout
    "ring": (0, 0), "outImg": (4, 0), "ringStore": (5, 0), "src": (0, 1),
}


def main():
    cross, spv, out, mode = sys.argv[1:5]
    hlsl = subprocess.run([cross, spv, "--hlsl", "--shader-model", "50"], check=True,
                          capture_output=True, text=True).stdout
    lines = []
    for ln in hlsl.splitlines():
        if re.match(r"\s*SamplerState\s", ln):
            continue
        m = re.match(r"(\s*)(\S.*?\s)(\w+)\s*:\s*register\(([tub])(\d+)\);\s*$", ln)
        if m:
            ind, ty, name, kind, reg = m.groups()
            if name == "src":
                reg = "1"
            if mode == "d3d" and kind == "u" and reg == "9":
                reg = "0"  # Neural Look buffer: D3D11.0 compute has only u0-u7
            if mode == "vk":
                b, s = VK_BINDING.get(name, (int(reg), 0))
                ln = f"{ind}[[vk::binding({b}, {s})]] {ty}{name};"
            else:
                ln = f"{ind}{ty}{name} : register({kind}{reg});"
        if mode == "vk" and re.match(r"\s*cbuffer PC\b", ln):
            ln = "[[vk::push_constant]] " + ln.strip()
        elif mode == "d3d" and re.match(r"\s*cbuffer PC\s*$", ln):
            ln = "cbuffer PC : register(b0)"
        lines.append(ln)
    text = "\n".join(lines) + "\n"
    with open(out, "w") as f:
        if mode == "d3d":
            f.write('R"AFGHLSL(' + text + ')AFGHLSL"\n')
        else:
            f.write(text)


if __name__ == "__main__":
    main()
