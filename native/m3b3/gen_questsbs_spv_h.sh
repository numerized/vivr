#!/usr/bin/env bash
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
work_dir="$(mktemp -d "$HERE/.questsbs-spv.XXXXXX")"
trap 'rm -rf "$work_dir"' EXIT
glslangValidator -V --target-env vulkan1.1 -o "$work_dir/questsbs.spv" "$HERE/questsbs.comp" > "$work_dir/questsbs.log" ||
  { cat "$work_dir/questsbs.log"; exit 1; }
spirv-val --target-env vulkan1.1 "$work_dir/questsbs.spv"
python3 - "$work_dir" <<'PY'
import struct, sys
from pathlib import Path
work_dir = Path(sys.argv[1])
b = (work_dir / "questsbs.spv").read_bytes()
w = struct.unpack('<%dI' % (len(b) // 4), b)
with (work_dir / 'questsbs_spv.h').open('w') as f:
    f.write("#pragma once\n#include <stdint.h>\n")
    f.write("static const uint32_t g_questsbs_spv[] = {\n")
    for i in range(0, len(w), 8):
        f.write("  " + ", ".join(f"0x{x:08x}" for x in w[i:i+8]) + ",\n")
    f.write("};\n")
    f.write(f"static const uint32_t g_questsbs_spv_words = {len(w)};\n")
print("questsbs (words):", len(w))
PY
mv -f "$work_dir/questsbs_spv.h" "$HERE/questsbs_spv.h"
