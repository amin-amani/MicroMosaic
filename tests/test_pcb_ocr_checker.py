#!/usr/bin/env python3
"""CLI tests for tests/test_pcb_ocr.py (MM-018). Generated workbooks and JSON only; needs openpyxl."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

from openpyxl import Workbook

CHECKER = Path(__file__).resolve().with_name("test_pcb_ocr.py")


def row(value, kind="Text", role="Designator", layer="TopOverlay"):
    """A PCB List row: type, string type and layer in columns A-C, the text in column J."""
    return [kind, role, layer] + [None] * 6 + [value]


class CheckerCli(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.dir = Path(temporary.name)

    def workbook(self, *sheets):
        book = Workbook()
        book.remove(book.active)
        for index, rows in enumerate(sheets or [[row("R1"), row("C2"), row("U3")]]):
            sheet = book.create_sheet(f"Sheet{index}")
            for cells in rows:
                sheet.append(cells)
        path = self.dir / "export.xlsx"
        book.save(path)
        return path

    def report(self, texts=("R1",), **replace):
        document = {"schema_version": 1, "texts": [{"text": t} for t in texts]}
        document.update(replace)
        return self.raw(json.dumps(document).encode())

    def raw(self, data):
        path = self.dir / "ocr.json"
        path.write_bytes(data)
        return path

    def run_cli(self, xlsx, report, *options):
        return subprocess.run([sys.executable, str(CHECKER), str(xlsx), str(report), *options],
                              capture_output=True, text=True, timeout=60)

    def assert_result(self, result, code, *fragments):
        output = result.stdout + result.stderr
        self.assertEqual(result.returncode, code, output)
        self.assertNotIn("Traceback", output)
        for fragment in fragments:
            self.assertIn(fragment, output)

    def assert_input_error(self, result, *fragments):
        self.assert_result(result, 2, "error:", *fragments)
        self.assertNotIn("Unique matches", result.stdout)

    def test_threshold_met_exactly_and_missed_by_one(self):
        book, report = self.workbook(), self.report(["R1", "C2"])
        self.assert_result(self.run_cli(book, report, "--min-matches", "2"), 0,
                           "Board designators: 3", "Unique matches: 2 (minimum: 2): C2, R1")
        self.assert_result(self.run_cli(book, report, "--min-matches", "3"), 1, "Unique matches: 2 (minimum: 3)")
        self.assert_result(self.run_cli(book, self.report([])), 1, "Unique matches: 0 (minimum: 1)")

    def test_case_whitespace_duplicates_and_blanks(self):
        book = self.workbook([row(" r1 "), row("R1"), row("c2"), row("   "), row(None), ["Text"]])
        result = self.run_cli(book, self.report(["r1", " R1\t", "C2 ", "", "  "]), "--min-matches", "2")
        self.assert_result(result, 0, "Board designators: 2; unique OCR strings: 2", "Unique matches: 2")

    def test_all_worksheets_are_read(self):
        book = self.workbook([row("R1")], [row("C2")])
        self.assert_result(self.run_cli(book, self.report(["C2", "R1"]), "--min-matches", "2"), 0, "C2, R1")

    def test_matching_is_exact(self):
        book = self.workbook([row("R10")])
        self.assert_result(self.run_cli(book, self.report(["R1", "R 10", "R100", "R1O"])), 1, "Unique matches: 0")

    def test_only_column_j_of_top_overlay_designator_text_counts(self):
        book = self.workbook([
            row("R1"),
            row("C2", role="Comment"), row("U3", role="Free"), row("J4", layer="BottomOverlay"),
            row("D5", kind="Track"), ["Text", "Designator", "TopOverlay", "Q6"], ["unrelated", "L7"],
        ])
        everything = self.report(["R1", "C2", "U3", "J4", "D5", "Q6", "L7"])
        self.assert_result(self.run_cli(book, everything), 0, "Board designators: 1;", "(minimum: 1): R1")

    def test_minimum_outside_the_reference(self):
        book, report = self.workbook(), self.report()
        for value in ("0", "-1", "4", "many"):
            with self.subTest(value=value):
                self.assert_input_error(self.run_cli(book, report, "--min-matches", value), "--min-matches")

    def test_no_eligible_designators(self):
        book = self.workbook([row("R1", role="Comment")])
        self.assert_input_error(self.run_cli(book, self.report()), "check the XLSX export")

    def test_unsupported_schema_and_shape(self):
        book = self.workbook()
        documents = [{"schema_version": 2}, {"schema_version": "1"}, {"schema_version": True},
                     {"schema_version": 1.0}, {"schema_version": None}]
        for replace in documents:
            with self.subTest(replace=replace):
                self.assert_input_error(self.run_cli(book, self.report(**replace)), "schema version 1")
        for data in (b"[]", b"null", b'{"texts": []}', b'{"schema_version": 1}',
                     b'{"schema_version": 1, "texts": {}}'):
            with self.subTest(data=data):
                self.assert_input_error(self.run_cli(book, self.raw(data)), "schema version 1")

    def test_malformed_text_items(self):
        book = self.workbook()
        for item in ("R1", None, [], {}, {"text": None}, {"text": 5}):
            with self.subTest(item=item):
                report = self.report(texts=[])
                report.write_text(json.dumps({"schema_version": 1, "texts": [{"text": "R1"}, item]}))
                self.assert_input_error(self.run_cli(book, report), "string 'text'")

    def test_unreadable_json(self):
        book = self.workbook()
        for data in (b"", b"{", b"\xff\xfe", b"[" * 100000):
            with self.subTest(data=data[:8]):
                self.assert_input_error(self.run_cli(book, self.raw(data)), "cannot read OCR JSON")

    def test_missing_inputs(self):
        self.assert_input_error(self.run_cli(self.workbook(), self.dir / "absent.json"), "cannot read OCR JSON")
        self.assert_input_error(self.run_cli(self.dir / "absent.xlsx", self.report()), "cannot read workbook")

    def test_damaged_and_unsupported_workbooks(self):
        report = self.report()
        legacy = self.dir / "report.XLS"
        legacy.write_bytes(b"\xd0\xcf\x11\xe0\xa1\xb1\x1a\xe1" + b"\0" * 64)
        self.assert_input_error(self.run_cli(legacy, report), "legacy .xls", "clean tabular .xlsx")
        for name, data in (("renamed.xlsx", legacy.read_bytes()), ("text.xlsx", b"not a workbook"),
                           ("table.csv", b"R1\n"), ("empty.xlsx", b"PK\x05\x06" + b"\0" * 18)):
            with self.subTest(name=name):
                path = self.dir / name
                path.write_bytes(data)
                self.assert_input_error(self.run_cli(path, report), "clean tabular .xlsx")


if __name__ == "__main__":
    unittest.main()
