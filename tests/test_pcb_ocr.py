#!/usr/bin/env python3
"""Compare real MicroMosaic OCR output with an Altium PCB List XLSX export.

Exit status: 0 = threshold met, 1 = fewer matches than --min-matches, 2 = usage or input error.
"""
import argparse
import json
from pathlib import Path
from xml.etree.ElementTree import ParseError
from zipfile import BadZipFile

from openpyxl import load_workbook
from openpyxl.utils.exceptions import InvalidFileException

XLSX_HINT = "export a clean tabular .xlsx workbook"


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
    if args.xlsx.suffix.lower() == ".xls":
        parser.error(f"legacy .xls files are not supported; {XLSX_HINT}")
    try:
        expected = designators(args.xlsx)
    # KeyError and ValueError are what openpyxl raises for missing or damaged workbook parts.
    except (OSError, InvalidFileException, BadZipFile, ParseError, KeyError, ValueError) as error:
        parser.error(f"cannot read workbook {args.xlsx} ({error}); {XLSX_HINT}")
    if not 1 <= args.min_matches <= len(expected):
        parser.error(f"--min-matches must be between 1 and {len(expected)}; check the XLSX export if empty")
    try:
        with args.ocr_json.open(encoding="utf-8") as source:
            report = json.load(source)
    # ValueError covers invalid JSON and invalid UTF-8.
    except (OSError, ValueError, RecursionError) as error:
        parser.error(f"cannot read OCR JSON {args.ocr_json} ({error})")
    if (not isinstance(report, dict) or type(report.get("schema_version")) is not int
            or report["schema_version"] != 1 or not isinstance(report.get("texts"), list)):
        parser.error("expected MicroMosaic ocr.json schema version 1 with a texts array")
    if not all(isinstance(item, dict) and isinstance(item.get("text"), str) for item in report["texts"]):
        parser.error("every item of the texts array must be an object with a string 'text'")
    detected = {normalize(item["text"]) for item in report["texts"]} - {""}
    matches = sorted(expected & detected)
    print(f"Board designators: {len(expected)}; unique OCR strings: {len(detected)}")
    print(f"Unique matches: {len(matches)} (minimum: {args.min_matches}): {', '.join(matches)}")
    return 0 if len(matches) >= args.min_matches else 1


if __name__ == "__main__":
    raise SystemExit(main())
