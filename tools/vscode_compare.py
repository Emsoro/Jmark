#!/usr/bin/env python3
"""Compare Jmark's visible Markdown text with VSCode's markdown-it baseline.

VSCode's built-in Markdown preview is markdown-it based (html on, typographer
off, linkify on) plus its own extensions, notably footnotes.  This script uses
markdown-it + markdown-it-footnote as a reproducible baseline and compares
normalised visible text from three sources:

  * JmarkSpecProbe (the real Jmark parser),
  * markdown-it HTML,
  * the official spec HTML shipped in tests/fixtures.

It is a text-level comparison, not a screenshot or CSS geometry comparison.
"""
from __future__ import annotations

import argparse
import json
import os
import subprocess
import sys
from collections import defaultdict
from datetime import datetime

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)

import spec_report as sr  # noqa: E402


def markdown_it_html(renderer: str, docs: list[str]) -> list[str]:
    result = subprocess.run(
        ["node", renderer],
        input=json.dumps(docs).encode("utf-8"),
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        check=True,
    )
    return json.loads(result.stdout.decode("utf-8"))


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--probe", default=os.path.join(ROOT, "build", "release", "JmarkSpecProbe.exe"))
    parser.add_argument("--renderer", default=os.path.join(HERE, "vscode-compare", "render.js"))
    parser.add_argument("--out", default=os.path.join(ROOT, "build", "release", "vscode-comparison.md"))
    parser.add_argument("--failures", type=int, default=80)
    args = parser.parse_args()

    if not os.path.isfile(args.probe):
        print(f"Probe not found: {args.probe}", file=sys.stderr)
        return 2
    if not os.path.isfile(args.renderer):
        print(f"Renderer not found: {args.renderer}", file=sys.stderr)
        return 2

    groups = [
        ("commonmark", sr.load_json_examples(os.path.join(sr.FIXTURES, "commonmark-spec.json"))),
        ("gfm", sr.load_txt_examples(os.path.join(sr.FIXTURES, "gfm-spec.txt"), "gfm")),
        ("gfm-ext", sr.load_txt_examples(os.path.join(sr.FIXTURES, "gfm-extensions.txt"), "gfm-ext")),
    ]
    examples = [example for _, group in groups for example in group]
    rendered = markdown_it_html(args.renderer, [example.markdown for example in examples])

    rows = []
    for example, markup in zip(examples, rendered):
        baseline = sr.html_visible(markup)
        spec = sr.html_visible(example.html)
        jmark = sr.probe_text(args.probe, example.markdown)
        rows.append((example, baseline, spec, jmark,
                     jmark == baseline, baseline == spec))

    by_fixture: dict[str, list[bool]] = defaultdict(list)
    baseline_by_fixture: dict[str, list[bool]] = defaultdict(list)
    by_section: dict[tuple[str, str], list[bool]] = defaultdict(list)
    for example, _, _, _, same, baselineOk in rows:
        by_fixture[example.fixture].append(same)
        baseline_by_fixture[example.fixture].append(baselineOk)
        by_section[(example.fixture, example.section)].append(same)

    total = len(rows)
    same = sum(row[4] for row in rows)
    baselineOk = sum(row[5] for row in rows)

    package = {}
    package_path = os.path.join(HERE, "vscode-compare", "package.json")
    if os.path.isfile(package_path):
        with open(package_path, "r", encoding="utf-8") as handle:
            package = json.load(handle)
    versions = (package.get("dependencies") or {})

    lines = [
        "# Jmark vs VSCode markdown-it baseline",
        "",
        f"- Generated: {datetime.now().isoformat(timespec='seconds')}",
        "- Baseline: markdown-it with `html:true`, `linkify:true`, `typographer:false`, `breaks:false`, plus markdown-it-footnote.",
        "- Scope: normalised visible text. CSS metrics, colours and DOM trees are not compared.",
        "- Note: VSCode also ships preview-specific extensions; this baseline is reproducible, not a byte-for-byte VSCode build.",
        "",
        "## Summary",
        "",
        "| Fixture | Examples | Jmark = baseline | baseline = spec |",
        "| --- | ---: | ---: | ---: |",
    ]
    for fixture, flags in by_fixture.items():
        ok = sum(flags)
        ref = sum(baseline_by_fixture[fixture])
        lines.append(f"| {fixture} | {len(flags)} | {ok} ({100.0 * ok / len(flags):.1f}%) | "
                     f"{ref} ({100.0 * ref / len(flags):.1f}%) |")
    lines += [
        f"| **Overall** | **{total}** | **{same} ({100.0 * same / total:.1f}%)** | "
        f"**{baselineOk} ({100.0 * baselineOk / total:.1f}%)** |",
        "",
        f"Dependencies: `markdown-it` {versions.get('markdown-it', '?')}, "
        f"`markdown-it-footnote` {versions.get('markdown-it-footnote', '?')}.",
        "",
        "## Sections, worst first",
        "",
        "| Fixture | Section | Examples | Jmark = baseline |",
        "| --- | --- | ---: | ---: |",
    ]
    sections = sorted(by_section.items(), key=lambda item: (sum(item[1]) / len(item[1]), item[0]))
    for (fixture, section), flags in sections:
        ok = sum(flags)
        lines.append(f"| {fixture} | {section} | {len(flags)} | "
                     f"{ok} ({100.0 * ok / len(flags):.1f}%) |")

    lines += ["", f"## First {args.failures} Jmark/baseline mismatches", ""]
    failures = [row for row in rows if not row[4]][:args.failures]
    if not failures:
        lines.append("No mismatches.")
    for example, baseline, spec, jmark, _, _ in failures:
        lines += [
            f"### {example.id} — {example.section}",
            "",
            "Markdown:",
            "",
            "````text",
            sr.clip(example.markdown),
            "````",
            "",
            "markdown-it visible text:",
            "",
            "```text",
            sr.clip(baseline),
            "```",
            "",
            "Jmark visible text:",
            "",
            "```text",
            sr.clip(jmark),
            "```",
            "",
        ]

    os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
    with open(args.out, "w", encoding="utf-8") as handle:
        handle.write("\n".join(lines) + "\n")

    print(f"Jmark = markdown-it: {same}/{total} ({100.0 * same / total:.1f}%)")
    print(f"markdown-it = spec: {baselineOk}/{total} ({100.0 * baselineOk / total:.1f}%)")
    print(f"Report: {args.out}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
