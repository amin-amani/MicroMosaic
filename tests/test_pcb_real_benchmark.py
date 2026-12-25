"""Synthetic end-to-end tests for the private offline batch driver (MM-020-B).

Everything runs on a synthetic fixture and a stubbed subprocess; the real
reference, fixtures and diagnostic executable are never needed here.
"""
import argparse
import json
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
import pcb_localization as loc  # noqa: E402
import pcb_real_benchmark as bench  # noqa: E402
import pcb_regression as reg  # noqa: E402


def sha(path):
    return reg.file_sha256(path)


def synthetic_reference(map_path, images, rows):
    return {'version': 1, 'map': {'sha256': sha(map_path)}, 'map_size': [100, 100],
            'cases': {case: {'images': {n: {'sha256': v['sha256'], 'center_map_px': v['center_map_px']}
                                        for n, v in imgs.items()},
                             'rows': rows[case]} for case, imgs in images.items()}}


class Base(unittest.TestCase):
    """A synthetic fixture, reference, sources.json, diag binary and patched REPO."""

    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp(prefix='mm020b-'))
        self.fixture = self.tmp / 'fixture'
        (self.fixture / 'map').mkdir(parents=True)
        self.map = self.fixture / 'map' / 'map.jpg'
        self.map.write_bytes(b'synthetic map bytes')
        self.images, rows = {}, {}
        for case, count in bench.CASES.items():
            (self.fixture / case).mkdir()
            images = {}
            for i in range(count):
                name = 'm%d.jpg' % i
                path = self.fixture / case / name
                path.write_bytes(('macro %s %d' % (case, i)).encode())
                images[name] = {'sha256': sha(path),
                                'center_map_px': [(i % 10) * 9.0, (i % 20) * 4.5]}
            self.images[case] = images
            rows[case] = [[n] for n in images]
        self.reference = self.tmp / 'reference.json'
        self.reference.write_text(json.dumps(synthetic_reference(self.map, self.images, rows)),
                                  encoding='utf-8')
        self.repo = self.tmp / 'repo'
        (self.repo / 'docs' / 'fixtures').mkdir(parents=True)
        (self.repo / 'scripts').mkdir()
        (self.repo / 'scripts' / 'pcb_localization.py').write_text('# stub\n')
        self.sources = {'version': 1, 'sources': {
            'pcb-layout-reference-v1': {'sha256': sha(self.reference)},
            'pcb-fixtures-v1': {'bytes': 0, 'prefix_4096_sha256': '0' * 64}}}
        (self.repo / 'docs' / 'fixtures' / 'sources.json').write_text(json.dumps(self.sources))
        self.diag = self.tmp / 'diag.exe'
        self.diag.write_bytes(b'\x7fELF synthetic diagnostic')
        self.out = self.tmp / 'out'
        self._originals = (bench.reg.REPO, bench.subprocess.run)
        bench.reg.REPO = self.repo
        self.calls = []
        bench.subprocess.run = self._fake_subprocess()

    def tearDown(self):
        bench.reg.REPO, bench.subprocess.run = self._originals
        shutil.rmtree(self.tmp, ignore_errors=True)

    # ---------------------------------------------------------------- stubs
    def _fake_subprocess(self):
        def fake(command, **kwargs):
            self.calls.append(command)
            out = Path(command[command.index('--out') + 1])
            case_id = command[command.index('--case-id') + 1]
            (out / 'raw').mkdir(parents=True)
            fingerprint = reg.fingerprint({'map': Path(command[command.index('--map') + 1]),
                                           'macros': Path(command[command.index('--macros') + 1])})
            variants = {}
            for v in loc.VARIANTS:
                variants[v] = {'parameters': {}, 'changed_parameters': [], 'seconds': 1.0,
                               'direct': [], 'gains': [], 'losses': [], 'retained': [],
                               'still_failed': [], 'stable_gains': [],
                               'stability_status': 'evaluated', 'unstable_across_seeds': [],
                               'invalid_observations': ['a'] if v == 'baseline' else ['a', 'b'],
                               'suspicious': [], 'errors': [], 'reference': None}
            result = {'schema_version': 1, 'tool': 'pcb_localization', 'case_id': case_id,
                      'inputs': {'fingerprint': fingerprint['sha256'], 'macro_count': 0,
                                 'verified_against_reference': True},
                      'environment': {'diag_sha256': sha(self.diag), 'seeds': [1, 2]},
                      'parity': {'baseline_vs_native': [], 'native_report': None},
                      'decision_eligible': True, 'variants': variants}
            reg.write_new(out / 'results.json', reg.to_json(result))
            (out / 'summary.md').write_text('# summary\n', encoding='utf-8')
            labels = ['native'] + ['%s%s' % (v, s) for v in loc.VARIANTS
                                   for s in ('', '.seed1', '.seed2')]
            for label in labels:
                (out / 'raw' / (label + '.json')).write_text('{}', encoding='utf-8')
                (out / 'raw' / (label + '.log')).write_text('log noise', encoding='utf-8')
            return subprocess.CompletedProcess(command, 0)
        return fake

    def args(self, **overrides):
        values = {'root': self.fixture, 'map': self.map, 'reference': self.reference,
                  'out': self.out, 'archive': None, 'diag': self.diag, 'opencv_dir': None,
                  'seeds': '1,2', 'timeout': 1800.0}
        values.update(overrides)
        return argparse.Namespace(**values)


class Batch(Base):
    def test_incomplete_matrix(self):
        with self.assertRaises(bench.reg.Failure):
            list(bench.rows('test', {'variants': {}}))

    def test_exclusions_and_parity(self):
        variants = {k: dict(direct=[], gains=[], losses=[], stable_gains=[], suspicious=[],
                            errors=[], still_failed=[],
                            invalid_observations=['a'] if k == 'baseline' else ['a', 'b'])
                    for k in bench.loc.VARIANTS}
        rows = list(bench.rows('test', {'decision_eligible': False, 'variants': variants}))
        self.assertEqual(len(rows), len(bench.loc.VARIANTS))
        for row in rows:
            self.assertFalse(row[2])
            self.assertEqual(row[3], 1 if row[1] == 'baseline' else 2)

    def test_end_to_end_both_cases_raw_completeness_and_zip_hygiene(self):
        bench.run(self.args())
        self.assertEqual(len(self.calls), len(bench.CASES))
        for command in self.calls:
            self.assertIn('--threads', command)
            self.assertEqual(command[command.index('--threads') + 1], '1')
            self.assertEqual(command[command.index('--seeds') + 1], '1,2')
        csv_lines = (self.out / 'matrix.csv').read_text(encoding='utf-8').splitlines()
        self.assertEqual(len(csv_lines), 1 + len(bench.loc.VARIANTS) * len(bench.CASES))
        index = json.loads((self.out / 'index.json').read_text(encoding='utf-8'))
        self.assertEqual(index['reference_sha256'], sha(self.reference))
        expected_raw = 1 + len(loc.VARIANTS) * 3
        members = set(index['files']) | {'index.json'}
        archive = Path(str(self.out) + '.zip')
        with __import__('zipfile').ZipFile(archive) as z:
            packed = set(z.namelist())
        self.assertEqual(packed, members)
        self.assertEqual(len(packed), len(bench.CASES) * (2 + expected_raw) + 2)
        for case in bench.CASES:
            raws = [m for m in packed if m.startswith(case + '/raw/')]
            self.assertEqual(len(raws), expected_raw)
            self.assertFalse(any(m.endswith('.log') for m in packed))
        for member in packed:
            self.assertFalse(member.startswith('/'))
            self.assertIn(Path(member).suffix, {'.md', '.json', '.csv'})
        for path, digest in index['files'].items():
            self.assertEqual(sha(self.out / path), digest)

    def test_tampered_sample2_fails_before_any_run(self):
        victim = sorted(self.images['macro-sample2'])[0]
        path = self.fixture / 'macro-sample2' / victim
        path.write_bytes(b'tampered bytes')
        with self.assertRaises(bench.reg.Failure):
            bench.run(self.args())
        self.assertEqual(self.calls, [])
        self.assertFalse(self.out.exists())
        self.assertFalse(Path(str(self.out) + '.zip').exists())

    def test_refuses_to_overwrite_existing_output(self):
        bench.run(self.args())
        with self.assertRaises(bench.reg.Failure):
            bench.run(self.args())

    def test_subprocess_error_propagates(self):
        def broken(command, **kwargs):
            self.calls.append(command)
            raise subprocess.CalledProcessError(2, command)
        bench.subprocess.run = broken
        with self.assertRaises(subprocess.CalledProcessError):
            bench.run(self.args())

    def test_missing_raw_files_are_detected(self):
        real_run = bench.subprocess.run

        def incomplete(command, **kwargs):
            real_run(command, **kwargs)
            out = Path(command[command.index('--out') + 1])
            if command[command.index('--case-id') + 1] == 'macro-sample2':
                (out / 'raw' / 'native.json').unlink()

        bench.subprocess.run = incomplete
        with self.assertRaises(bench.reg.Failure):
            bench.run(self.args())

    def test_archive_verification(self):
        archive = self.tmp / 'fixture.rar'
        payload = b'A' * 123
        archive.write_bytes(payload)
        self.sources['sources']['pcb-fixtures-v1'] = {
            'bytes': 123, 'full_sha256': sha(archive)}
        (self.repo / 'docs' / 'fixtures' / 'sources.json').write_text(json.dumps(self.sources))
        bench.run(self.args(archive=archive))
        self.assertEqual(len(self.calls), len(bench.CASES))
        bad = self.tmp / 'bad.rar'
        bad.write_bytes(b'B' * 123)
        self.out2 = self.tmp / 'out2'
        with self.assertRaises(bench.reg.Failure):
            bench.run(self.args(out=self.out2, archive=bad))
        self.assertFalse(self.out2.exists())


if __name__ == '__main__':
    unittest.main()
