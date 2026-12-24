#!/usr/bin/env python3
"""Compare real MicroMosaic OCR output with an Altium PCB List XLSX export."""
import argparse
import json
from pathlib import Path

from openpyxl import load_workbook


def normalize(value):
    return str(value).strip().upper() if value is not None else ""


def designators(path):
    workbook = load_workbook(path, read_only=True, data_only=True)
    try:
        return {
            normalize(row[9])
            for sheet in workbook.worksheets
            for row in sheet.iter_rows(min_col=1, max_col=10, values_only=True)
            if tuple(map(normalize, row[:3])) == ("TEXT", "DESIGNATOR", "TOPOVERLAY")
            and normalize(row[9])
        }
    finally:
        workbook.close()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("xlsx", type=Path)
    parser.add_argument("ocr_json", type=Path)
    parser.add_argument("--min-matches", type=int, default=1)
    args = parser.parse_args()
    expected = designators(args.xlsx)
    if not 1 <= args.min_matches <= len(expected):
        parser.error(f"--min-matches must be between 1 and {len(expected)}; check the XLSX export if empty")
    with args.ocr_json.open(encoding="utf-8") as source:
        report = json.load(source)
    if report.get("schema_version") != 1 or not isinstance(report.get("texts"), list):
        parser.error("expected MicroMosaic ocr.json schema version 1 with a texts array")
    detected = {normalize(item["text"]) for item in report["texts"]} - {""}
    matches = sorted(expected & detected)
    print(f"Board designators: {len(expected)}; unique OCR strings: {len(detected)}")
    print(f"Unique matches: {len(matches)} (minimum: {args.min_matches}): {', '.join(matches)}")
    return 0 if len(matches) >= args.min_matches else 1


if __name__ == "__main__":
    raise SystemExit(main())
