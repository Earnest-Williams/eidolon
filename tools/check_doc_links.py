import argparse
from collections import Counter
from functools import lru_cache
from html import unescape
import os
from pathlib import Path
import re
import subprocess
import unicodedata
from urllib.parse import unquote, urlsplit

LINK = re.compile(
    r"(?<!\\)\]\(\s*(?P<inline><[^>\n]+>|(?:[^\s()]+|\([^()\n]*\))*)"
    r"""(?:[ \t]+(?:"[^"\n]*"|'[^'\n]*'))?\s*\)"""
    r"|^[ \t]{0,3}\[(?!\^)[^\]\n]+\]:[ \t]*(?P<definition><[^>\n]+>|\S+)",
    re.M,
)
FENCE = re.compile(r"^[ \t]{0,3}(`{3,}|~{3,})(.*)$")
INLINE_CODE = re.compile(r"(`+).*?\1")
HTML_ANCHOR = re.compile(r"""<(?:a|[\w-]+)\b[^>]*\b(?:id|name)\s*=\s*["']([^"']+)["']""", re.I)
HEADING = re.compile(r"^[ \t]{0,3}#{1,6}[ \t]+(.+?)[ \t]*#*[ \t]*$")
SETEXT = re.compile(r"^[ \t]{0,3}(?:=+|-+)[ \t]*$")
REPO = "/Earnest-Williams/eidolon/"


def markdown_lines(source):
    marker = None
    for line in source.splitlines(keepends=True):
        match = FENCE.match(line)
        if marker:
            if match and match[1][0] == marker[0] and len(match[1]) >= len(marker) and not match[2].strip():
                marker = None
            yield ""
        elif match:
            marker = match[1]
            yield ""
        else:
            yield line


def destinations(source):
    offset = 0
    for raw, line in zip(source.splitlines(keepends=True), markdown_lines(source), strict=True):
        masked = INLINE_CODE.sub(lambda m: " " * len(m[0]), line)
        for match in LINK.finditer(masked):
            group = "inline" if match["inline"] is not None else "definition"
            start, end = match.span(group)
            yield offset + start, offset + end, raw[start:end]
        offset += len(raw)


def slug(heading):
    heading = re.sub(r"!?\[([^\]]*)\]\([^)]+\)", r"\1", heading)
    heading = re.sub(r"<[^>]+>", "", heading)
    heading = re.sub(r"(?<!\w)_([^_]+)_(?!\w)", r"\1", heading)
    heading = unescape(heading).strip().lower()
    return "".join(
        "-" if c == " " else c for c in heading
        if c in " -_" or unicodedata.category(c)[0] in "LMN"
    )


@lru_cache
def anchors(file):
    found, counts = set(), Counter()
    previous = ""
    for line in markdown_lines(file.read_text(encoding="utf-8")):
        text = line.rstrip("\r\n")
        found.update(HTML_ANCHOR.findall(INLINE_CODE.sub("", text)))
        match = HEADING.match(text)
        primary = slug(match[1]) if match else slug(previous) if previous and SETEXT.fullmatch(text) else ""
        if primary:
            key = primary
            while key in found:
                counts[primary] += 1
                key = f"{primary}-{counts[primary]}"
            found.add(key)
        previous = text if not match and not SETEXT.fullmatch(text) and not text.startswith(("|", ">")) else ""
    return found


def target(root, source, raw):
    url = urlsplit(raw.removeprefix("<").removesuffix(">"))
    path = unquote(url.path)
    if url.scheme or url.netloc:
        prefix = next((REPO + kind + "/main/" for kind in ("blob", "tree")
                       if path.startswith(REPO + kind + "/main/")), None)
        if url.netloc.lower() != "github.com" or not prefix:
            return None
        dest = root / path.removeprefix(prefix)
    else:
        dest = root / path.lstrip("/") if path.startswith("/") else source.parent / path if path else source
    return dest.resolve(), unquote(url.fragment)


def main():
    parser = argparse.ArgumentParser(description="Check repository-local Markdown links and anchors.")
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[1])
    args = parser.parse_args()
    root = args.root.resolve()
    listing = subprocess.check_output(["git", "ls-files", "-z"], cwd=root).split(b"\0")
    files = [root / os.fsdecode(name) for name in listing if name and os.fsdecode(name).lower().endswith(".md")]
    errors, checked = [], 0
    for source in files:
        if not source.is_file():
            errors.append(f"{source.relative_to(root)}: tracked document is missing")
            continue
        content = source.read_text(encoding="utf-8")
        for start, _, raw in destinations(content):
            try:
                resolved = target(root, source, raw)
                if resolved is None:
                    continue
                dest, fragment = resolved
                checked += 1
                if not dest.is_relative_to(root) or not dest.exists():
                    reason = "missing repository target"
                elif fragment and dest.suffix.lower() == ".md" and fragment not in anchors(dest):
                    reason = "missing Markdown anchor"
                else:
                    continue
            except ValueError as error:
                reason = str(error)
            errors.append(f"{source.relative_to(root)}:{content.count(chr(10), 0, start) + 1}: {reason}: {raw}")
    if errors:
        raise SystemExit("\n".join(errors))
    print(f"Checked {checked} repository-local links in {len(files)} Markdown files.")


if __name__ == "__main__":
    main()
