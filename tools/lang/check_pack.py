#!/usr/bin/env python3
"""Checks a language pack's strings.txt against the texts it translates.

    tools/lang/check_pack.py PACK/assets/strings.txt [--app ID=PATH/strings.txt]... [--export FILE]

Sources: every strings.tsv in the OS tree (owner from "# owner:") and the
store apps given with --app (their [de] section). Reports keys the pack
lacks, keys no source has, and texts whose placeholders differ from the
German one (the OS ignores pack texts with a placeholder German lacks).
Plural forms: where a source has KEY.one and KEY.other, the pack may add
KEY.zero, KEY.two, KEY.few and KEY.many (placeholders as in KEY.other).
Exit 1 on unknown keys or placeholder errors; missing keys are warnings
(those texts stay English).

--export FILE writes all source texts as "owner<TAB>key<TAB>de<TAB>en"
(escapes as in strings.txt) for translators, and checks nothing.
"""
import argparse
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PLACEHOLDER = re.compile(r"\{([1-9])\}")
sys.path.insert(0, str(Path(__file__).parent))
import gen_strings  # noqa: E402


def escape(s):
    return s.replace("\\", "\\\\").replace("\n", "\\n")


def read_strings(path):
    """strings.txt -> {section: {key: raw text}} (escapes kept)."""
    out, section = {}, None
    for no, line in enumerate(Path(path).read_text(encoding="utf-8").splitlines(), 1):
        line = line.rstrip("\r")
        if not line or line.startswith("#"):
            continue
        if line.startswith("["):
            section = line[1:-1] if line.endswith("]") else None
            if section is None:
                raise SystemExit(f"{path}:{no}: bad section line")
            out.setdefault(section, {})
            continue
        key, eq, text = line.partition("=")
        if not eq or section is None:
            raise SystemExit(f"{path}:{no}: not key=text inside a section")
        if key in out[section]:
            raise SystemExit(f"{path}:{no}: {key} twice in [{section}]")
        out[section][key] = text
    return out


def sources(apps):
    """{owner: {key: (de, en)}} with escapes as in strings.txt."""
    src = {}
    for tsv in sorted(ROOT.glob("**/strings.tsv")):
        if "build" in tsv.parts[len(ROOT.parts):][0] or "third_party" in tsv.parts or tsv.parent.name == "lang":
            continue
        owner, _, rows = gen_strings.parse(tsv)
        src.setdefault(owner, {}).update({k: (escape(de), escape(en)) for k, _, de, en in rows})
    for spec in apps:
        owner, _, path = spec.partition("=")
        texts = read_strings(path)
        de, en = texts.get("de", {}), texts.get("en", {})
        src.setdefault(owner, {}).update({k: (v, en.get(k, v)) for k, v in de.items()})
    return src


PLURAL_EXTRA = ("zero", "two", "few", "many")


def plural_source(texts, key):
    """KEY.few etc. -> the source key KEY.other if the source has KEY.one and KEY.other."""
    base, dot, form = key.rpartition(".")
    if dot and form in PLURAL_EXTRA and f"{base}.one" in texts and f"{base}.other" in texts:
        return f"{base}.other"
    return None


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("pack", nargs="?")
    ap.add_argument("--app", action="append", default=[], metavar="ID=PATH")
    ap.add_argument("--export")
    args = ap.parse_args()
    src = sources(args.app)
    if args.export:
        with open(args.export, "w", encoding="utf-8") as f:
            for owner in sorted(src):
                for key, (de, en) in src[owner].items():
                    f.write(f"{owner}\t{key}\t{de}\t{en}\n")
        print(f"{sum(len(v) for v in src.values())} texts of {len(src)} owners -> {args.export}")
        return 0
    if not args.pack:
        ap.error("PACK is required")
    pack = read_strings(args.pack)
    errors = missing = 0
    for owner, texts in pack.items():
        if owner not in src:
            print(f"error: [{owner}] is no known owner")
            errors += 1
            continue
        for key, text in texts.items():
            ref = key if key in src[owner] else plural_source(src[owner], key)
            if ref is None:
                print(f"error: [{owner}] {key}: unknown key")
                errors += 1
            elif set(PLACEHOLDER.findall(text)) != set(PLACEHOLDER.findall(src[owner][ref][0])):
                print(f"error: [{owner}] {key}: placeholders differ from German")
                errors += 1
            elif not text.strip():
                print(f"error: [{owner}] {key}: empty")
                errors += 1
    for owner, texts in src.items():
        for key in texts:
            if key not in pack.get(owner, {}):
                print(f"missing: [{owner}] {key}")
                missing += 1
    total = sum(len(v) for v in src.values())
    print(f"{total - missing} of {total} texts translated, {errors} errors")
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
