"""Offline verification of the actual portable C receiver; no ROS/HAL/device IO."""

import argparse
import binascii
import hashlib
import json
import os
from pathlib import Path
import shlex
import shutil
import struct
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parent


def require(condition, message):
    if not condition:
        raise ValueError(message)


def check_reference():
    reference = ROOT / "reference"
    manifest = json.loads((reference / "SOURCE.json").read_text(encoding="utf-8"))
    for name, expected in manifest["files"].items():
        actual = hashlib.sha256((reference / name).read_bytes()).hexdigest()
        if actual != expected:
            raise ValueError(f"reference SHA256 mismatch: {name}")
    frames = {}
    for name in ("normal", "exact_expiry", "both_missing"):
        folder = reference / "fixtures" / name
        data = bytes.fromhex((folder / "risk.hex").read_text(encoding="utf-8"))
        expected = json.loads((folder / "expected.json").read_text(encoding="utf-8"))
        source = json.loads((folder / "input.json").read_text(encoding="utf-8"))
        require(len(data) == 64, f"{name}: fixture length")
        require(hashlib.sha256(data).hexdigest() == manifest["fixture_binary_sha256"][name],
                f"{name}: reconstructed bytes differ from the original risk.bin hash")
        require(binascii.crc_hqx(data[:48], 0xFFFF) == struct.unpack_from("<H", data, 48)[0],
                f"{name}: fixture CRC")
        require(struct.unpack_from("<I", data, 8)[0] == int(expected["session_id"][:8], 16),
                f"{name}: fixture session")
        require(struct.unpack_from("<I", data, 12)[0] == expected["seq"], f"{name}: fixture sequence")
        require(struct.unpack_from("<Q", data, 16)[0] == (expected["sample_ns"] or 0), f"{name}: fixture sample time")
        require(struct.unpack_from("<Q", data, 24)[0] == source["generated_ns"], f"{name}: fixture generation time")
        codes = {"UNKNOWN": 0, "CLEAR": 1, "CAUTION": 2, "DANGER": 3}
        require(list(data[40:43]) == [codes[expected["risk"][d]] for d in ("left", "straight", "right")],
                f"{name}: fixture risk values")
        frames[name] = data
    print(f"PASS source hashes ({len(manifest['files'])} files) and 3 original fixtures", flush=True)
    return frames


def run(command):
    print("+ " + shlex.join(map(str, command)), flush=True)
    subprocess.run(command, check=True, cwd=ROOT, timeout=60)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default=shutil.which("cc") or shutil.which("gcc"),
                        help="native GCC/Clang executable (path, not a shell command)")
    parser.add_argument("--sanitize", action="store_true", help="enable ASan/UBSan if supported by the host compiler")
    parser.add_argument("--arm-cc", help="optional installed arm-none-eabi-gcc; compile objects for Cortex-M33, no link/flash")
    args = parser.parse_args()
    if not args.cc:
        parser.error("native C compiler required; specify --cc")
    frames = check_reference()
    build = ROOT / "build"
    build.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="verify-", dir=build) as temp:
        folder = Path(temp)
        header = "\n".join(
            f"static const uint8_t fixture_{name}[64] = {{" +
            ", ".join(f"0x{b:02x}" for b in data) + "};"
            for name, data in frames.items())
        (folder / "fixtures.h").write_text(header + "\n", encoding="ascii")
        sources = [ROOT / "src" / "sxr1.c", ROOT / "src" / "sxr1_receiver.c"]
        warnings = ["-std=c11", "-Wall", "-Wextra", "-Werror", "-Wconversion", "-Wshadow", "-pedantic"]
        executable = folder / ("test_sxr1.exe" if os.name == "nt" else "test_sxr1")
        flags = ["-fsanitize=address,undefined", "-fno-omit-frame-pointer"] if args.sanitize else []
        run([args.cc, *warnings, "-O2", *flags, "-I", ROOT / "include", "-I", folder,
             *sources, ROOT / "tests" / "test_sxr1.c", "-o", executable])
        run([executable])
        if args.arm_cc:
            for source in sources:
                run([args.arm_cc, *warnings, "-Os", "-mcpu=cortex-m33", "-mthumb",
                     "-ffreestanding", "-I", ROOT / "include", "-c", source,
                     "-o", folder / (source.stem + ".o")])
            print("PASS Cortex-M33 freestanding object compilation (not a firmware image)", flush=True)


if __name__ == "__main__":
    main()
