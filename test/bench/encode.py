#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Regenerate the portable byte fixture using the BF531 GNU assembler."""

from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory


def main():
    assembler, objcopy, clang_format = sys.argv[1:]
    directory = Path(__file__).resolve().parent
    sections = ("k1", "irq", "k2", "k3", "k4", "k5")
    lines = ["// SPDX-License-Identifier: GPL-3.0-only",
             "// Generated from kernels.s by GNU as 2.42 for BF531.", "#pragma once", "",
             "#include <array>", "#include <cstdint>", "", "namespace blackfin::bench {", ""]
    with TemporaryDirectory() as scratch:
        work = Path(scratch)
        obj = work / "kernels.o"
        subprocess.run([assembler, "-mcpu=bf531", directory / "kernels.s", "-o", obj], check=True)
        for name in sections:
            binary = work / f"{name}.bin"
            subprocess.run([objcopy, "-O", "binary", "-j", f".{name}", obj, binary], check=True)
            data = binary.read_bytes()
            bytes_text = ", ".join(f"0x{byte:02x}" for byte in data)
            lines += [f"inline constexpr std::array<std::uint8_t, {len(data)}> {name}_program{{",
                      bytes_text + ",", "};", ""]
    lines += ["}", ""]
    result = subprocess.run([clang_format, "--assume-filename", directory / "program.hpp"],
                            input="\n".join(lines), capture_output=True, check=True, text=True)
    (directory / "program.hpp").write_text(result.stdout)


if __name__ == "__main__":
    main()
