"""Command-line interface and report rendering."""

import argparse
from dataclasses import asdict
from itertools import groupby
import json
import os
from pathlib import Path
import re
import sys

from . import __version__
from .scanner import SEVERITIES, load_rules, scan_path, scanned_files
from .toolchains import generate

COLORS = {"blocker": "31", "warning": "33", "info": "36"}


def _summary(findings, files_scanned):
    counts = dict.fromkeys(SEVERITIES, 0)
    for finding in findings:
        counts[finding.severity] += 1
    hundredths = sum(counts[level] * rate for level, rate in zip(SEVERITIES, (50, 10, 2)))
    return {
        "files_scanned": files_scanned,
        "total_findings": len(findings),
        "counts": counts,
        "effort_days": {"estimate": hundredths / 100,
                        "low": round(hundredths * 0.75 / 100, 2),
                        "high": round(hundredths * 1.5 / 100, 2)},
    }


def render(fmt, findings, files_scanned, rules, color=False):
    summary = _summary(findings, files_scanned)
    if fmt == "json":
        used = {finding.rule_id for finding in findings}
        rule_meta = {rule.id: {"title": rule.title, "severity": rule.severity,
                               "category": rule.category, "why": rule.why, "fix": rule.fix,
                               "confidence": rule.confidence, "reference": rule.reference}
                     for rule in rules if rule.id in used}
        return json.dumps({"schema_version": 1, "target": "QNX SDP 8.0", "summary": summary,
                           "rules": rule_meta,
                           "findings": [asdict(finding) for finding in findings]}, indent=2) + "\n"

    by_id = {rule.id: rule for rule in rules}
    counts = ", ".join(f"{count} {level}" for level, count in summary["counts"].items())
    effort = summary["effort_days"]
    title = "PortPilot for QNX — SDP 8.0 porting report"
    lines = [f"# {title}" if fmt == "md" else title,
             f"Scanned {files_scanned} file(s). {counts}.",
             f"Estimated effort: {effort['estimate']:.2f} days "
             f"({effort['low']:.2f}–{effort['high']:.2f} days)."]
    if not findings:
        lines += ["", "No findings."]
    for filename, group in groupby(findings, key=lambda finding: finding.file):
        lines += ["", f"## {filename}" if fmt == "md" else filename]
        for finding in group:
            rule = by_id[finding.rule_id]
            evidence = " ".join(finding.matched_text.split())
            if fmt == "md":
                fence = "`" * (1 + max((len(m.group()) for m in re.finditer(r"`+", evidence)),
                                       default=0))
                lines.append(f"- [ ] **{rule.severity.upper()} {rule.id}** · line {finding.line} · "
                             f"{rule.title} ({fence}{evidence}{fence})  ")
                lines.append(f"  {rule.why} {rule.fix} ({rule.confidence} confidence. {rule.reference}.)")
            else:
                severity = rule.severity.upper()
                if color:
                    severity = f"\033[{COLORS[rule.severity]}m{severity}\033[0m"
                lines += [f"  {finding.line}: {severity} {rule.id} — {rule.title} [{evidence}]",
                          f"    {rule.fix}"]
    return "\n".join(lines) + "\n"


def main(argv=None):
    parser = argparse.ArgumentParser(prog="portpilot", description="Scan C/C++ for QNX 8.0 porting issues.")
    parser.add_argument("--version", action="version", version=f"%(prog)s {__version__}")
    commands = parser.add_subparsers(dest="command", required=True)
    scan = commands.add_parser("scan", help="scan a source file or tree")
    scan.add_argument("path", type=Path)
    scan.add_argument("--format", choices=("text", "json", "md"), default="text")
    scan.add_argument("--out", type=Path, help="write the report to this file")
    scan.add_argument("--fail-on", choices=("blocker", "warning", "never"), default="never")
    scan.add_argument("--toolchain", choices=("cmake", "make", "none"), default="none",
                      help="generate a cross-build starter in the current directory")
    scan.add_argument("--force", action="store_true",
                      help="overwrite an existing generated toolchain file")
    commands.add_parser("rules", help="list the QNX SDP 8.0 rule database")
    args = parser.parse_args(argv)

    try:
        rules = load_rules()
        if args.command == "rules":
            for rule in rules:
                print(f"{rule.id:24} {rule.severity:7} {rule.title} [{rule.confidence}]")
            return 0
        if args.out and args.toolchain != "none":
            toolchain_name = {"cmake": "qnx-toolchain.cmake", "make": "qnx.mk"}[args.toolchain]
            if args.out.resolve() == (Path.cwd() / toolchain_name).resolve():
                raise ValueError("Report and toolchain output paths must be different")
        if args.out and args.out.resolve() in scanned_files(args.path):
            raise ValueError(f"Report path {args.out} is a scanned source file; refusing to overwrite it")
        findings, files_scanned = scan_path(args.path, rules)
        color = args.out is None and sys.stdout.isatty() and "NO_COLOR" not in os.environ
        report = render(args.format, findings, files_scanned, rules, color)
        if args.out is None:
            sys.stdout.write(report)
            sys.stdout.flush()
        else:
            args.out.write_text(report, encoding="utf-8")
        if args.toolchain != "none":
            path = generate(args.toolchain, Path.cwd(), overwrite=args.force)
            print(f"Wrote {path.name}", file=sys.stderr)
        levels = {"blocker": {"blocker"}, "warning": {"blocker", "warning"}, "never": set()}
        return int(any(finding.severity in levels[args.fail_on] for finding in findings))
    except (OSError, ValueError, TypeError, RuntimeError, re.error) as error:
        print(f"portpilot: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
