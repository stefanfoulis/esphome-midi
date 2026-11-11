#!/usr/bin/env python3
"""Generate .clangd from ESPHome/PlatformIO idedata JSON.

Reads the idedata produced by a prior ESPHome compile and emits a .clangd
config file with the correct cross-compiler, include paths, and preprocessor
defines for the ESP32C6 target.

Run via:
    uv run python scripts/gen_clangd.py
    uv run python scripts/gen_clangd.py --idedata examples/.esphome/idedata/midi2.json
    uv run python scripts/gen_clangd.py --out path/to/.clangd
"""
import argparse
import json
import os
import sys
import sysconfig
from pathlib import Path

# Flags that GCC accepts but Clang/clangd does not.
# These are stripped from Add and listed in Remove (to scrub them from
# compile_commands.json entries that clangd infers for nearby files).
CLANGD_UNSUPPORTED = frozenset(
    {
        "-fstrict-volatile-bitfields",
        "-fno-tree-switch-conversion",
        "-fno-jump-tables",
        "-freorder-blocks",
    }
)

# Prefixes for flags that are irrelevant to static analysis.
SKIP_PREFIXES = (
    "-fdebug-prefix-map",
    "-fmacro-prefix-map",
    "-fdiagnostics-color",
    "-gdwarf",
    "-ggdb",
    "-Os",
    "-fdata-sections",
    "-ffunction-sections",
)

# Warning flags that add noise without improving clangd diagnostics.
SKIP_WARNS = frozenset(
    {
        "-Wno-sign-compare",
        "-Wno-unused-parameter",
        "-Wno-unused-variable",
        "-Wno-unused-but-set-variable",
        "-Wno-nonnull-compare",
        "-Wno-enum-conversion",
    }
)


def find_esphome_package() -> str | None:
    """Return the site-packages dir that contains the esphome package, or None."""
    site_pkgs = sysconfig.get_path("purelib")
    if site_pkgs and Path(site_pkgs, "esphome").is_dir():
        return site_pkgs
    return None


def useful_cxx_flags(cxx_flags: list[str]) -> list[str]:
    return [
        f
        for f in cxx_flags
        if not any(f.startswith(p) for p in SKIP_PREFIXES)
        and f not in SKIP_WARNS
        and f not in CLANGD_UNSUPPORTED
    ]


def generate(idedata_path: Path, out_path: Path) -> None:
    idedata_path = idedata_path.resolve()
    if not idedata_path.exists():
        sys.exit(
            f"ERROR: idedata not found at {idedata_path}\n"
            "Run first: uv run esphome compile examples/midi2.yaml"
        )

    with open(idedata_path) as f:
        data = json.load(f)

    build_includes: list[str] = [
        p for p in data["includes"]["build"] if os.path.isdir(p)
    ]
    toolchain_includes: list[str] = [
        p for p in data["includes"]["toolchain"] if os.path.isdir(p)
    ]
    defines: list[str] = data["defines"]
    cxx_path: str = data["cxx_path"]

    # compile_commands.json lives in the build dir (sibling of idedata dir).
    # Use absolute path — clangd resolves CompilationDatabase relative to the
    # .clangd file location, but an absolute path is unambiguous.
    build_dir = str((idedata_path.parent.parent / "build" / idedata_path.stem).resolve())

    esphome_pkg = find_esphome_package()

    lines: list[str] = [
        f"# Generated from {idedata_path}",
        "# Refresh: cd examples/.esphome/build/midi2 && pio run --target compiledb",
        "#   then: uv run python scripts/gen_clangd.py",
        "",
        "CompileFlags:",
        f"  Compiler: {cxx_path}",
        f"  CompilationDatabase: {build_dir}",
        "  Add:",
        "    - --target=riscv32-esp-elf",
    ]

    for d in defines:
        escaped = d.replace('"', '\\"')
        lines.append(f'    - "-D{escaped}"')

    for f in useful_cxx_flags(data["cxx_flags"]):
        lines.append(f'    - "{f}"')

    # ESPHome build src first (generated headers take priority), then the
    # full package so all components resolve even if not in the current build.
    build_src = f"{build_dir}/src"
    lines.append(f"    - -I{build_src}")
    if esphome_pkg:
        lines.append(f"    - -I{esphome_pkg}")

    for p in build_includes:
        if p == build_src:
            continue  # already added above
        lines.append(f"    - -I{p}")

    for p in toolchain_includes:
        lines.append(f"    - -isystem{p}")

    lines += [
        "  Remove:",
        *[f"    - {f}" for f in sorted(CLANGD_UNSUPPORTED)],
        "",
        "Diagnostics:",
        "  # Cross-compiling: suppress missing-include noise from host system paths.",
        "  MissingIncludes: None",
        "",
        "InlayHints:",
        "  Enabled: Yes",
        "  ParameterNames: Yes",
        "  DeducedTypes: Yes",
        "",
    ]

    out_path.write_text("\n".join(lines))
    print(f"Written {out_path} ({len(lines)} lines, {out_path.stat().st_size:,} bytes)")


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument(
        "--idedata",
        default="examples/.esphome/idedata/midi2.json",
        help="Path to the PlatformIO idedata JSON (default: %(default)s)",
    )
    ap.add_argument(
        "--out",
        default=".clangd",
        help="Output path for the .clangd file (default: %(default)s)",
    )
    args = ap.parse_args()
    generate(Path(args.idedata), Path(args.out))


if __name__ == "__main__":
    main()
