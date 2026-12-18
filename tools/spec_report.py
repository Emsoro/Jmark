#!/usr/bin/env python3
"""Text-level Markdown/GFM spec report for Jmark.

The official specs describe HTML output, while Jmark paints visible text.  This
report extracts the visible text from the reference HTML and compares it with
the text produced by JmarkSpecProbe (the real buffer + block + inline parser).
It is not a pixel or DOM-equivalence test; it is a fast way to find constructs
that Jmark drops, keeps literally, or mis-parses.
"""
from __future__ import annotations

import argparse
import html.parser
import json
import os
import re
import subprocess
import sys
from collections import defaultdict
from dataclasses import dataclass
from datetime import datetime
from html import unescape

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FIXTURES = os.path.join(ROOT, "tests", "fixtures")

BLOCK_START = {
    "p", "div", "blockquote", "pre", "ul", "ol", "li", "table",
    "h1", "h2", "h3", "h4", "h5", "h6", "section", "article", "dl", "dt", "dd",
}
BLOCK_END = BLOCK_START | {"tr"}


class VisibleTextParser(html.parser.HTMLParser):
    def __init__(self) -> None:
        super().__init__(convert_charrefs=True)
        self.parts: list[str] = []
        self.skip = 0
        self.table_depth = 0

    def handle_starttag(self, tag: str, attrs: list[tuple[str, str | None]]) -> None:
        if tag in ("script", "style"):
            self.skip += 1
            return
        if self.skip:
            return
        if tag == "table":
            self.table_depth += 1
        if tag == "br":
            self.parts.append("\n")
        elif tag == "img":
            alt = dict(attrs).get("alt") or ""
            self.parts.append("[图] " + alt)
        elif tag in ("td", "th"):
            self.parts.append("\t")
        elif tag in BLOCK_START:
            self.parts.append("\n")

    def handle_startendtag(self, tag: str, attrs: list[tuple[str, str | None]]) -> None:
        self.handle_starttag(tag, attrs)
        if tag in BLOCK_START | {"img", "hr", "br", "td", "th"}:
            self.handle_endtag(tag)

    def handle_endtag(self, tag: str) -> None:
        if tag in ("script", "style"):
            if self.skip:
                self.skip -= 1
            return
        if self.skip:
            return
        if tag == "table" and self.table_depth:
            self.table_depth -= 1
        if tag in BLOCK_END:
            self.parts.append("\n")

    def handle_data(self, data: str) -> None:
        if self.skip:
            return
        # HTML pretty-printing puts each <td> on its own source line. Those
        # newlines are formatting, not visible cell line breaks.
        if self.table_depth and not data.strip():
            return
        self.parts.append(data)

    def text(self) -> str:
        return "".join(self.parts)


def normalise(text: str) -> str:
    text = text.replace("\r\n", "\n").replace("\r", "\n")
    lines = []
    for line in text.split("\n"):
        line = re.sub(r"\s+", " ", line).strip()
        if line:
            lines.append(line)
    return "\n".join(lines)


def html_visible(markup: str) -> str:
    parser = VisibleTextParser()
    parser.feed(markup)
    parser.close()
    return normalise(parser.text())


@dataclass
class Example:
    fixture: str
    number: int
    section: str
    markdown: str
    html: str

    @property
    def id(self) -> str:
        return f"{self.fixture}#{self.number}"


def load_json_examples(path: str) -> list[Example]:
    with open(path, "r", encoding="utf-8") as handle:
        data = json.load(handle)
    return [
        Example(
            fixture="commonmark",
            number=int(item.get("example", i + 1)),
            section=item.get("section", "Unknown"),
            markdown=item.get("markdown", ""),
            html=item.get("html", ""),
        )
        for i, item in enumerate(data)
    ]


FENCE_RE = re.compile(r"^(`{3,}|~{3,})\s+example\s*$")
HEADING_RE = re.compile(r"^#{1,6}\s+(.+?)\s*$")


def load_txt_examples(path: str, name: str) -> list[Example]:
    with open(path, "r", encoding="utf-8") as handle:
        text = handle.read()
    # cmark-gfm's spec.txt renders tabs as visible arrows in the source text.
    if name == "gfm":
        text = text.replace("→", "\t")
    lines = text.split("\n")

    examples: list[Example] = []
    section = name
    i = 0
    number = 0
    while i < len(lines):
        match = FENCE_RE.match(lines[i].rstrip())
        if not match:
            heading = HEADING_RE.match(lines[i])
            if heading:
                section = heading.group(1)
            i += 1
            continue

        fence = match.group(1)
        i += 1
        body: list[str] = []
        while i < len(lines) and not re.fullmatch(re.escape(fence[0]) + "{" + str(len(fence)) + ",}", lines[i].rstrip()):
            body.append(lines[i])
            i += 1
        i += 1  # closing fence

        try:
            split = next(j for j, line in enumerate(body) if line.rstrip() == ".")
        except StopIteration:
            continue
        number += 1
        examples.append(
            Example(
                fixture=name,
                number=number,
                section=section,
                markdown="\n".join(body[:split]),
                html="\n".join(body[split + 1:]),
            )
        )
    return examples


def probe_text(probe: str, markdown: str) -> str:
    result = subprocess.run(
        [probe],
        input=markdown.encode("utf-8"),
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        check=True,
    )
    raw = result.stdout
    if not raw.startswith(b"JMSP1\n"):
        raise RuntimeError("Unexpected probe header: " + repr(raw[:40]))
    size_end = raw.index(b"\n", 6)
    size = int(raw[6:size_end])
    start = size_end + 1
    payload = raw[start:start + size]
    return normalise(payload.decode("utf-8", errors="replace"))


def clip(text: str, limit: int = 900) -> str:
    return text if len(text) <= limit else text[:limit] + "\n… [truncated]"


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--probe", default=os.path.join(ROOT, "build", "release", "JmarkSpecProbe.exe"))
    parser.add_argument("--out", default=os.path.join(ROOT, "build", "release", "spec-report.md"))
    parser.add_argument("--failures", type=int, default=120)
    args = parser.parse_args()

    if not os.path.isfile(args.probe):
        print(f"Probe not found: {args.probe}", file=sys.stderr)
        return 2

    groups = [
        ("CommonMark 0.31.2", load_json_examples(os.path.join(FIXTURES, "commonmark-spec.json"))),
        ("GFM spec", load_txt_examples(os.path.join(FIXTURES, "gfm-spec.txt"), "gfm")),
        ("GFM extensions", load_txt_examples(os.path.join(FIXTURES, "gfm-extensions.txt"), "gfm-ext")),
    ]

    results: list[tuple[Example, str, str, bool]] = []
    for _, examples in groups:
        for example in examples:
            expected = html_visible(example.html)
            actual = probe_text(args.probe, example.markdown)
            results.append((example, expected, actual, expected == actual))

    by_fixture: dict[str, list[bool]] = defaultdict(list)
    by_section: dict[tuple[str, str], list[bool]] = defaultdict(list)
    for example, _, _, ok in results:
        by_fixture[example.fixture].append(ok)
        by_section[(example.fixture, example.section)].append(ok)

    total = len(results)
    passed = sum(1 for r in results if r[3])
    rate = 100.0 * passed / total if total else 0.0

    lines = [
        "# Jmark Markdown / GFM spec report",
        "",
        f"- Generated: {datetime.now().isoformat(timespec='seconds')}",
        "- Method: visible-text agreement between the reference HTML and Jmark's real parser.",
        "- Not tested: CSS pixel geometry, colours, and DOM fidelity.",
        "",
        "## Summary by fixture",
        "",
        "| Fixture | Examples | Passed | Rate |",
        "| --- | ---: | ---: | ---: |",
    ]
    for fixture, flags in by_fixture.items():
        ok = sum(flags)
        lines.append(f"| {fixture} | {len(flags)} | {ok} | {100.0 * ok / len(flags):.1f}% |")
    lines += [
        f"| **Overall** | **{total}** | **{passed}** | **{rate:.1f}%** |",
        "",
        "## Sections, worst first",
        "",
        "| Fixture | Section | Examples | Passed | Rate |",
        "| --- | --- | ---: | ---: | ---: |",
    ]
    sections = sorted(
        by_section.items(),
        key=lambda item: (sum(item[1]) / len(item[1]), item[0]),
    )
    for (fixture, section), flags in sections:
        ok = sum(flags)
        lines.append(f"| {fixture} | {section} | {len(flags)} | {ok} | {100.0 * ok / len(flags):.1f}% |")

    lines += ["", f"## First {args.failures} mismatches", ""]
    failures = [r for r in results if not r[3]][:args.failures]
    if not failures:
        lines.append("No mismatches.")
    for example, expected, actual, _ in failures:
        lines += [
            f"### {example.id} — {example.section}",
            "",
            "Markdown:",
            "",
            "````text",
            clip(example.markdown),
            "````",
            "",
            "Expected visible text:",
            "",
            "```text",
            clip(expected),
            "```",
            "",
            "Jmark visible text:",
            "",
            "```text",
            clip(actual),
            "```",
            "",
        ]

    os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
    with open(args.out, "w", encoding="utf-8") as handle:
        handle.write("\n".join(lines) + "\n")

    print(f"{passed}/{total} examples match ({rate:.1f}%)")
    print(f"Report: {args.out}")
    for (fixture, section), flags in sections[:8]:
        ok = sum(flags)
        print(f"  {fixture}: {section}: {ok}/{len(flags)} ({100.0 * ok / len(flags):.1f}%)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
