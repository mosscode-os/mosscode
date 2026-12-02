#!/usr/bin/env python3
"""Checks the Mosscode layer rules from layers.conf.

Source checks (always):
  - every component is listed in layers.conf
  - CMake dependencies (REQUIRES, PRIV_REQUIRES, target_link_libraries)
    only point to allowed layers
  - #include lines only use headers of allowed components; apps only the
    gate headers and the C standard library

Symbol check (with --libs): the static libraries of the device build are
scanned with nm; owned symbols (e.g. nvs_open) may only be referenced by
their owner component.

Violations listed in layers.baseline are tolerated; the list may only shrink.
Exit code 0 = clean, 1 = violations, 2 = usage or config error.
"""

import argparse
import configparser
import fnmatch
import re
import subprocess
import sys
from dataclasses import dataclass, field
from pathlib import Path

STD_HEADERS = {
    "assert.h", "ctype.h", "errno.h", "float.h", "inttypes.h", "limits.h", "math.h",
    "stdalign.h", "stdarg.h", "stdatomic.h", "stdbool.h", "stddef.h", "stdint.h",
    "stdio.h", "stdlib.h", "string.h", "time.h",
    "new",  # C++: placement new only, no allocation
}
SOURCE_SUFFIXES = {".c", ".h", ".cpp", ".hpp", ".cc"}
INCLUDE_RE = re.compile(r'^\s*#\s*include\s*[<"]([^>"]+)[>"]', re.MULTILINE)
CMAKE_KEYWORDS = {
    "SRCS", "SRC_DIRS", "INCLUDE_DIRS", "PRIV_INCLUDE_DIRS", "REQUIRES", "PRIV_REQUIRES",
    "EMBED_FILES", "EMBED_TXTFILES", "LDFRAGMENTS", "EXCLUDE_SRCS", "WHOLE_ARCHIVE", "KCONFIG",
    "KCONFIG_PROJBUILD",
}
LINK_KEYWORDS = {"PUBLIC", "PRIVATE", "INTERFACE"}
BOOT = "boot"


class ConfigError(Exception):
    pass


@dataclass
class Config:
    layers: dict
    component_dirs: list
    same_layer: set
    app_layer: int
    app_headers: set
    owners: list = field(default_factory=list)
    # Libraries apps may use: component name -> include directory. Pure
    # libraries without access to the OS (e.g. a book engine), not services.
    app_libs: dict = field(default_factory=dict)

    @staticmethod
    def load(path: Path) -> "Config":
        cp = configparser.ConfigParser(interpolation=None, delimiters=("=",), inline_comment_prefixes=None)
        cp.optionxform = str
        try:
            with open(path, encoding="utf-8") as f:
                cp.read_file(f)
        except (OSError, configparser.Error) as e:
            raise ConfigError(f"{path}: {e}") from e
        for section in ("layers", "rules"):
            if section not in cp:
                raise ConfigError(f"{path}: section [{section}] missing")
        layers = {}
        for comp, value in cp["layers"].items():
            value = value.strip()
            if value == BOOT:
                layers[comp] = BOOT
            elif value.isdigit():
                layers[comp] = int(value)
            else:
                raise ConfigError(f"{path}: layer of {comp} must be a number or '{BOOT}'")
        rules = cp["rules"]
        try:
            return Config(
                layers=layers,
                component_dirs=rules.get("component_dirs", "components").split(),
                same_layer={int(x) for x in rules.get("same_layer", "").split()},
                app_layer=int(rules["app_layer"]),
                app_headers=set(rules.get("app_headers", "").split()),
                owners=[(pat, comp.strip()) for pat, comp in cp["owners"].items()] if "owners" in cp else [],
                app_libs=dict(x.split("=", 1) for x in rules.get("app_libs", "").split()),
            )
        except (KeyError, ValueError) as e:
            raise ConfigError(f"{path}: bad [rules]: {e}") from e


@dataclass
class Component:
    name: str
    path: Path
    requires: set
    headers: set  # header paths relative to the component's include dir


def find_components(root: Path, cfg: Config) -> dict:
    comps = {}
    for d in cfg.component_dirs:
        base = root / d
        if not base.is_dir():
            continue
        candidates = [base] if (base / "CMakeLists.txt").is_file() else sorted(p for p in base.iterdir() if p.is_dir())
        for p in candidates:
            cmake = p / "CMakeLists.txt"
            if not cmake.is_file():
                continue
            text = cmake.read_text(encoding="utf-8")
            headers = set()
            inc = p / "include"
            if inc.is_dir():
                headers = {h.relative_to(inc).as_posix() for h in inc.rglob("*") if h.suffix in {".h", ".hpp"}}
            comps[p.name] = Component(p.name, p, parse_requires(text, p.name), headers)
    return comps


def _strip_cmake_comments(text: str) -> str:
    return "\n".join(line.split("#", 1)[0] for line in text.splitlines())


def parse_requires(cmake_text: str, own_name: str) -> set:
    """Dependencies named in idf_component_register() and target_link_libraries()."""
    text = _strip_cmake_comments(cmake_text)
    deps = set()
    for m in re.finditer(r"idf_component_register\s*\((.*?)\)", text, re.DOTALL):
        current = None
        for tok in m.group(1).split():
            tok = tok.strip('"')
            if tok in CMAKE_KEYWORDS:
                current = tok
            elif current in ("REQUIRES", "PRIV_REQUIRES"):
                deps.add(tok)
    for m in re.finditer(r"target_link_libraries\s*\((.*?)\)", text, re.DOTALL):
        toks = [t.strip('"') for t in m.group(1).split()]
        deps.update(t for t in toks[1:] if t not in LINK_KEYWORDS)
    deps.discard(own_name)
    return deps


@dataclass(frozen=True)
class Violation:
    kind: str  # "config", "requires", "include" or "symbol"
    key: str
    message: str


class Checker:
    def __init__(self, root: Path, cfg: Config, comps: dict):
        self.root = root
        self.cfg = cfg
        self.comps = comps
        self.header_owner = {}
        for c in comps.values():
            for h in c.headers:
                self.header_owner.setdefault(h, c.name)
        self.app_allowed = {self.header_owner[h] for h in cfg.app_headers if h in self.header_owner}

    def layer(self, comp):
        return self.cfg.layers.get(comp)

    def is_app(self, comp) -> bool:
        return self.layer(comp) == self.cfg.app_layer

    def allowed(self, src: str, dst: str) -> bool:
        """May component src use our component dst?"""
        ls, ld = self.layer(src), self.layer(dst)
        if ls == BOOT:
            return True
        if ld == BOOT or ls is None or ld is None:
            return False
        if self.is_app(src):
            # a pure library listed in app_libs, also one of our components (L0)
            return dst in self.app_allowed or (dst in self.cfg.app_libs and ld < ls)
        return ld < ls or (ld == ls and ls in self.cfg.same_layer)

    def rel(self, p: Path) -> str:
        return p.relative_to(self.root).as_posix()

    def check_sources(self) -> list:
        out = []
        for name in sorted(self.comps):
            comp = self.comps[name]
            if name not in self.cfg.layers:
                out.append(Violation("config", f"config:{name}", f"{name}: not listed in layers.conf"))
                continue
            for dep in sorted(comp.requires):
                if dep in self.comps:
                    if not self.allowed(name, dep):
                        out.append(Violation("requires", f"requires:{name}->{dep}",
                                             f"{name} (L{self.layer(name)}) must not depend on {dep} (L{self.layer(dep)})"))
                elif self.is_app(name) and dep not in self.cfg.app_libs:
                    out.append(Violation("requires", f"requires:{name}->{dep}",
                                         f"app {name} must not depend on platform component {dep}"))
            for src in sorted(comp.path.rglob("*")):
                if src.suffix not in SOURCE_SUFFIXES or not src.is_file():
                    continue
                out.extend(self._check_includes(name, comp, src))
        return out

    def _check_includes(self, name, comp, src) -> list:
        out = []
        text = src.read_text(encoding="utf-8", errors="replace")
        for inc in INCLUDE_RE.findall(text):
            owner = self.header_owner.get(inc)
            if owner is None and (src.parent / inc).is_file():
                owner = name  # private header next to the source
            key = f"include:{self.rel(src)}:{inc}"
            if self.is_app(name):
                if owner == name or inc in STD_HEADERS or self._app_lib_header(inc):
                    continue
                if inc not in self.cfg.app_headers:
                    out.append(Violation("include", key, f"{self.rel(src)}: app includes {inc}; apps may only use "
                                         f"{', '.join(sorted(self.cfg.app_headers))} and the C library"))
                continue
            if owner and owner != name and not self.allowed(name, owner):
                out.append(Violation("include", key, f"{self.rel(src)}: {name} (L{self.layer(name)}) includes {inc} "
                                     f"from {owner} (L{self.layer(owner)})"))
        return out

    def _app_lib_header(self, inc: str) -> bool:
        return any((self.root / d / inc).is_file() for d in self.cfg.app_libs.values())

    def check_symbols(self, libs_dir: Path, nm: str) -> list:
        out = []
        for name in sorted(self.comps):
            libs = sorted(libs_dir.rglob(f"lib{name}.a"))
            if not libs:
                continue
            for sym in sorted(undefined_symbols(libs[0], nm)):
                for pattern, owner in self.cfg.owners:
                    if owner != name and fnmatch.fnmatchcase(sym, pattern):
                        out.append(Violation("symbol", f"symbol:{name}:{sym}",
                                             f"{name} references {sym}; only {owner} may use {pattern}"))
        return out


def undefined_symbols(lib: Path, nm: str) -> set:
    try:
        res = subprocess.run([nm, "-u", str(lib)], capture_output=True, text=True, check=True)
    except (OSError, subprocess.CalledProcessError) as e:
        raise ConfigError(f"nm failed on {lib}: {e}") from e
    syms = set()
    for line in res.stdout.splitlines():
        parts = line.split()
        if len(parts) == 2 and parts[0] == "U":
            syms.add(parts[1])
    return syms


def load_baseline(path: Path) -> set:
    if not path.is_file():
        return set()
    lines = (line.split("#", 1)[0].strip() for line in path.read_text(encoding="utf-8").splitlines())
    return {line for line in lines if line}


def run(root: Path, libs: Path = None, nm: str = "nm", out=sys.stdout) -> int:
    cfg = Config.load(root / "layers.conf")
    checker = Checker(root, cfg, find_components(root, cfg))
    found = checker.check_sources()
    kinds = {"config", "requires", "include"}
    if libs:
        found += checker.check_symbols(libs, nm)
        kinds.add("symbol")

    baseline = {k for k in load_baseline(root / "layers.baseline") if k.split(":", 1)[0] in kinds}
    keys = {v.key for v in found}
    new = [v for v in found if v.key not in baseline]
    fixed = sorted(baseline - keys)

    for v in new:
        print(f"VIOLATION {v.message}\n          key: {v.key}", file=out)
    for k in fixed:
        print(f"FIXED     {k} - remove it from layers.baseline", file=out)
    tolerated = len(found) - len(new)
    checked = "sources and symbols" if libs else "sources"
    print(f"layers: {len(checker.comps)} components, {checked} checked, "
          f"{len(new)} new, {tolerated} in baseline, {len(fixed)} fixed", file=out)
    return 1 if new or fixed else 0


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--root", type=Path, default=Path(__file__).resolve().parent.parent, help="repo root")
    ap.add_argument("--libs", type=Path, help="build dir with component libraries (e.g. build/esp-idf)")
    ap.add_argument("--nm", default="nm", help="nm binary, e.g. xtensa-esp32s3-elf-nm")
    args = ap.parse_args(argv)
    try:
        return run(args.root.resolve(), args.libs, args.nm)
    except ConfigError as e:
        print(f"error: {e}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
