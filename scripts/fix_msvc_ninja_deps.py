"""Make Ninja's include prefix match the bytes MSVC actually writes."""
import argparse
from pathlib import Path
import re
import subprocess
import tempfile


def compiler_prefix():
    with tempfile.TemporaryDirectory() as folder:
        source = Path(folder) / "showincludes.cpp"
        source.write_text("#include <stddef.h>\n", encoding="ascii")
        compiler = subprocess.run(
            ["cl.exe", "/nologo", "/Zs", "/utf-8", "/showIncludes", str(source)],
            capture_output=True,
        )
    if compiler.returncode == 0:
        for line in compiler.stdout.splitlines():
            match = re.match(rb"^(.+?)[A-Za-z]:[\\/].*[\\/]stddef\.h$", line, re.I)
            if match:
                return match.group(1).rstrip()
    raise SystemExit("Could not read the MSVC /showIncludes prefix")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true")
    parser.add_argument("rules", type=Path)
    args = parser.parse_args()
    original = args.rules.read_bytes()
    prefix = compiler_prefix()
    entry = re.search(rb"(?m)^msvc_deps_prefix = ([^\r\n]*)", original)
    configured = entry.group(1).rstrip() if entry else b"Note: including file:"
    if configured == prefix:
        return 0
    if args.check:
        return 2
    setting = b"msvc_deps_prefix = " + prefix
    if entry:
        updated = original[:entry.start()] + setting + original[entry.end():]
    else:
        newline = b"\r\n" if b"\r\n" in original else b"\n"
        updated = setting + newline + original
    args.rules.write_bytes(updated)
    print("Corrected Ninja's MSVC include prefix")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
