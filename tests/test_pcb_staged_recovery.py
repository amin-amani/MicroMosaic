#!/usr/bin/env python3
"""Synthetic tests for scripts/pcb_staged_recovery.py (MM-021). No private data.

Live-mode tests need PCB_LOCALIZE_DIAG (a built pcb-localize-diag) and are reported as skipped without it.
"""
import hashlib
import json
import os
import subprocess
import sys
import unittest
import warnings
import zipfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parent / 'scripts'))
import pcb_staged_recovery as sr  # noqa: E402
import test_pcb_localization as base_tests  # noqa: E402  (PNG writer and textured fixture)

TOOL = HERE.parent / 'scripts' / 'pcb_staged_recovery.py'
DIAG = os.environ.get('PCB_LOCALIZE_DIAG')
NAMES = ['a.png', 'b.png', 'c.png', 'd.png']
CENTERS = {'a.png': [100, 100], 'b.png': [200, 100], 'c.png': [100, 200], 'd.png': [200, 200]}
RUNS = [('', None), ('.seed1', 1), ('.seed2', 2)]
# Which images each variant localizes, per run. ratio and unlimited overlap on b; c and d are disjoint.
HITS = {'baseline': ['a.png'], 'ratio_075': ['a.png', 'b.png', 'c.png'],
        'map_sift_unlimited': ['a.png', 'b.png', 'd.png']}


def sha(data):
    return hashlib.sha256(data).hexdigest()


def item(name, hit, shift=0):
    x, y = CENTERS[name]
    transform = [1, 0, x + shift - 5, 0, 1, y - 5]
    attempt = {'fit_ok': True, 'gate': 'passed' if hit else 'low_inlier_ratio', 'also_failed': [],
               'inliers': 40 if hit else 12, 'inlier_ratio': 0.5 if hit else 0.05, 'spread': 0.3,
               'ratio_survivors': 80, 'scale_map_px_per_macro_px': 1, 'center_map_px': [x + 1, y],
               'transform_macro_to_map': transform}
    return {'name': name, 'width': 11, 'height': 11, 'direct': hit, 'inliers': 40 if hit else 0,
            'rms_map_px': 1 if hit else None, 'note': 'ok' if hit else 'low_inlier_ratio', 'error': None,
            'time_ms': 10, 'winner': 0 if hit else None, 'transform_macro_to_map': transform if hit else None,
            'suspicious_geometry': False, 'attempts': [attempt]}


class Fixture:
    """A consistent results archive; tests mutate .files or .hits before packing."""

    def __init__(self, root, hits=None):
        self.root = root
        self.hits = {(v, r): list((hits or HITS)[v]) for v in sr.REQUIRED for r, _ in RUNS}
        self.reference = {'version': 1, 'map': {'sha256': '1' * 64}, 'map_size': [400, 300], 'cases': {'case': {
            'rows': [['a.png', 'b.png'], ['c.png', 'd.png']],
            'images': {n: {'sha256': sha(n.encode()), 'center_map_px': list(CENTERS[n])} for n in NAMES}}}}
        self.edit = {}
        self.parity_break = False

    def build(self):
        files = {}
        for variant in sr.REQUIRED:
            for suffix, seed in RUNS:
                macros = [item(n, n in self.hits[variant, suffix]) for n in NAMES]
                data = {'schema_version': 1, 'tool': 'pcb-localize-diag', 'variant': variant,
                        'parameters': dict(sr.BASE_PARAMETERS, **sr.EXPECTED_CHANGES[variant]),
                        'opencv_version': 'x', 'threads': 1, 'seed': seed,
                        'map': {'width': 400, 'height': 300, 'keypoints': 10, 'time_ms': 100}, 'macros': macros}
                files['case/raw/%s%s.json' % (variant, suffix)] = data
        native = json.loads(json.dumps(files['case/raw/baseline.json']))
        native['variant'] = 'native'
        if self.parity_break:
            native['macros'][0]['inliers'] = 39
        files['case/raw/native.json'] = native
        files['case/results.json'] = {
            'schema_version': 1, 'tool': 'pcb_localization', 'case_id': 'case', 'decision_eligible': True,
            'parity': {'baseline_vs_native': []},
            'environment': {'opencv_version': 'x', 'threads': 1, 'seeds': [1, 2], 'diag_sha256': '2' * 64},
            'inputs': {'verified_against_reference': True, 'map_sha256': '1' * 64,
                       'macro_sha256': {n: sha(n.encode()) for n in NAMES}},
            'variants': {v: {'direct': sorted(self.hits[v, ''])} for v in sr.REQUIRED}}
        for name, change in self.edit.items():
            change(files[name])
        return {n: json.dumps(d).encode() for n, d in files.items()}

    def pack(self, members=None, index=None, extra=(), name='results.zip'):
        members = members if members is not None else self.build()
        reference = self.root / 'reference.json'
        reference.write_text(json.dumps(self.reference))
        self.reference_sha = sha(reference.read_bytes())
        index = index if index is not None else {n: sha(d) for n, d in members.items()}
        path = self.root / name
        path.unlink(missing_ok=True)
        with zipfile.ZipFile(path, 'w') as archive, warnings.catch_warnings():
            warnings.simplefilter('ignore')
            for member, data in members.items():
                archive.writestr(member, data)
            archive.writestr('index.json', json.dumps({'reference_sha256': self.reference_sha, 'files': index}))
            for member, data in extra:
                archive.writestr(member, data)
        return path, reference


class Replay(base_tests.Base):
    count = 0

    def run_replay(self, fixture, code=0, digest=None, **pack):
        path, reference = fixture.pack(**pack)
        self.count += 1
        out = self.tmp / ('out%d' % self.count)
        done = subprocess.run([sys.executable, str(TOOL), 'replay', '--results', str(path), '--results-sha256',
                               digest or sha(path.read_bytes()), '--reference', str(reference),
                               '--reference-sha256', fixture.reference_sha, '--out', str(out)],
                              capture_output=True, text=True, timeout=120)
        self.assertEqual(done.returncode, code, done.stderr)
        self.assertNotIn('Traceback', done.stderr)
        if code:
            self.assertFalse(out.exists())
            return done.stderr
        return json.loads((out / 'replay.json').read_text())

    def test_overlap_order_retention_and_pooled(self):
        result = self.run_replay(Fixture(self.tmp))
        case = result['cases']['case']
        strategies = case['strategies']
        self.assertEqual(len(strategies['baseline>unlimited>ratio']['hits']), 4)
        self.assertEqual(strategies['baseline>ratio']['gains'], ['b.png', 'c.png'])
        self.assertEqual(strategies['baseline>ratio']['stable_gains'], ['b.png', 'c.png'])
        for metrics in strategies.values():
            self.assertEqual((metrics['retained_baseline'], metrics['losses']), (1, []))
        self.assertEqual(case['overlap']['main'], {'both': ['b.png'], 'ratio_only': ['c.png'],
                                                   'unlimited_only': ['d.png'], 'neither': []})
        self.assertTrue(case['overlap']['agreement_of_shared_gains']['b.png']['agree'])
        self.assertEqual(strategies['baseline>ratio>unlimited']['attempts_by_stage_main'],
                         {'baseline': 4, 'ratio_075': 3, 'map_sift_unlimited': 1})
        self.assertEqual(result['pooled']['baseline']['images'], 4)
        self.assertEqual(strategies['baseline']['reference']['all']['n'], 1)
        self.assertEqual(case['cost']['baseline>ratio']['kind'], 'additive projection, not measured')

    def test_first_success_wins(self):
        def observed(status, x=0):
            return {'status': status, 'center': [x, 0], 'scale': 1, 'inliers': 0}
        both = {'baseline': observed('hit', 1), 'ratio_075': observed('hit', 2)}
        self.assertEqual(sr.decide(('baseline', 'ratio_075'), both)['center'], [1, 0])
        self.assertEqual(sr.decide(('ratio_075', 'baseline'), both)['stage'], 'ratio_075')
        # An invalid stage is excluded, never retried; a later invalid stage is never consulted.
        bad = {'baseline': observed('invalid'), 'ratio_075': observed('hit')}
        self.assertEqual(sr.decide(('baseline', 'ratio_075'), bad)['status'], 'excluded')
        kept = {'baseline': observed('hit'), 'ratio_075': observed('invalid')}
        self.assertEqual(sr.decide(('baseline', 'ratio_075'), kept)['status'], 'hit')
        miss = {'baseline': observed('miss'), 'ratio_075': observed('miss')}
        self.assertEqual(sr.decide(('baseline', 'ratio_075'), miss)['attempted'], ['baseline', 'ratio_075'])

    def test_error_observation_is_excluded_not_missed(self):
        fixture = Fixture(self.tmp)

        def break_b(data):
            data['macros'][1].update(error='boom', note='error', attempts=[])
        fixture.edit['case/raw/baseline.json'] = break_b
        fixture.edit['case/raw/native.json'] = lambda d: d['macros'][1].update(note='error')
        strategies = self.run_replay(fixture)['cases']['case']['strategies']
        self.assertEqual(strategies['baseline>ratio']['excluded'], ['b.png'])
        self.assertNotIn('b.png', strategies['baseline>ratio']['gains'])
        self.assertNotIn('b.png', strategies['ratio_075']['gains'])

    def test_unstable_seed_and_route_switch(self):
        fixture = Fixture(self.tmp)
        fixture.hits['ratio_075', '.seed2'] = ['a.png', 'b.png']
        metrics = self.run_replay(fixture)['cases']['case']['strategies']['baseline>ratio>unlimited']
        self.assertEqual(metrics['unstable'], ['c.png'])
        self.assertEqual(metrics['route_switches'], ['c.png'])
        self.assertNotIn('c.png', metrics['stable_gains'])

    def test_empty_metrics(self):
        result = self.run_replay(Fixture(self.tmp, hits={v: [] for v in sr.REQUIRED}))
        metrics = result['cases']['case']['strategies']['baseline']
        self.assertEqual(metrics['reference']['all'], {'n': 0, 'median': None, 'p95': None, 'max': None})
        self.assertEqual(metrics['displacement_from_baseline']['n'], 0)
        self.assertEqual(result['cases']['case']['missed']['a.png']['closest_rejected_fit']['px'], 1.0)

    def test_reference_centers_cannot_change_decisions(self):
        first = self.run_replay(Fixture(self.tmp))
        moved = Fixture(self.tmp)
        for entry in moved.reference['cases']['case']['images'].values():
            entry['center_map_px'] = [7, 7]
        second = self.run_replay(moved)
        self.assertEqual(first['decisions_sha256'], second['decisions_sha256'])
        for name, metrics in first['cases']['case']['strategies'].items():
            self.assertEqual(metrics['hits'], second['cases']['case']['strategies'][name]['hits'])
        identity = sr.reference_identity(self.tmp / 'reference.json', moved.reference_sha)
        self.assertNotIn('center', json.dumps(identity))

    def test_tampered_archives_fail_closed(self):
        fixture = Fixture(self.tmp)
        members = fixture.build()
        index = {n: sha(d) for n, d in members.items()}
        changed = dict(members, **{'case/raw/baseline.json': members['case/raw/baseline.json'] + b' '})
        self.assertIn('digest mismatch', self.run_replay(fixture, 2, members=changed, index=index))
        self.assertIn('membership', self.run_replay(fixture, 2, extra=[('case/raw/extra.json', b'{}')]))
        self.assertIn('duplicate', self.run_replay(fixture, 2, extra=[('case/results.json', b'{}')]))
        for unsafe in ('../x.json', '/x.json', 'case/./x.json', 'case\\x.json', 'c:x.json'):
            self.assertIn('unsafe', self.run_replay(fixture, 2, extra=[(unsafe, b'{}')]), unsafe)
        link = zipfile.ZipInfo('case/link')
        link.external_attr = 0o120777 << 16
        self.assertIn('regular file', self.run_replay(fixture, 2, extra=[(link, b'x')]))
        self.assertIn('--results-sha256', self.run_replay(fixture, 2, digest='0' * 64))

    def test_mismatched_names_seeds_parameters_and_counts(self):
        def rename(data):
            data['macros'][0]['name'] = 'z.png'
        for name, change, message in (
                ('case/raw/ratio_075.json', rename, 'image set differs'),
                ('case/raw/ratio_075.seed1.json', lambda d: d.update(seed=2), 'seed mismatch'),
                ('case/raw/ratio_075.json', lambda d: d['parameters'].update(ratio=0.8), 'parameters'),
                ('case/results.json', lambda d: d.update(case_id='other'), 'case identity'),
                ('case/results.json', lambda d: d['inputs']['macro_sha256'].update({'a.png': '0' * 64}),
                 'image digests'),
                ('case/results.json', lambda d: d['variants']['ratio_075'].update(direct=[]), 'direct set differs'),
                ('case/raw/baseline.json', lambda d: d['macros'][0].update(winner=None), 'attempts')):
            fixture = Fixture(self.tmp)
            fixture.edit[name] = change
            self.assertIn(message, self.run_replay(fixture, 2), message)
        fixture = Fixture(self.tmp)
        members = fixture.build()
        del members['case/raw/ratio_075.seed2.json']
        self.assertIn('raw files', self.run_replay(fixture, 2, members=members))

    def test_parity_failure_makes_case_ineligible(self):
        fixture = Fixture(self.tmp)
        fixture.parity_break = True
        self.assertIn('no case is eligible', self.run_replay(fixture, 2))

    def test_wrong_reference(self):
        fixture = Fixture(self.tmp)
        path, reference = fixture.pack()
        with self.assertRaises(sr.Failure):
            sr.reference_identity(reference, '0' * 64)


class Live(base_tests.Executable):
    """Reuses the textured, known-geometry fixture of the localization tests."""

    def test_single_stage_route_equals_variant_and_order_is_kept(self):
        _, alone = self.diag('baseline', 'variant.json')
        out = self.tmp / 'route.json'
        done = subprocess.run([DIAG, '--map', str(self.map), '--macros', str(self.macros), '--route',
                               'baseline', '--out', str(out)], capture_output=True, text=True, timeout=200)
        self.assertEqual(done.returncode, 0, done.stderr)
        staged = {m['name']: m for m in json.loads(out.read_text())['macros']}
        for name, expected in alone.items():
            for key in ('direct', 'inliers', 'transform_macro_to_map'):
                self.assertEqual(staged[name][key], expected[key], (name, key))
        for bad in (['--route', 'baseline,baseline'], ['--route', 'native'],
                    ['--route', 'baseline', '--variant', 'baseline']):
            code = subprocess.run([DIAG, '--map', str(self.map), '--macros', str(self.macros), *bad, '--out',
                                   str(self.tmp / 'bad.json')], capture_output=True, timeout=60).returncode
            self.assertEqual(code, 2, bad)

    def test_live_cli_measures_and_reconciles(self):
        out = self.tmp / 'live'
        done = subprocess.run([sys.executable, str(TOOL), 'live', '--diag', DIAG, '--map', str(self.map),
                               '--macros', str(self.macros), '--seeds', '1', '--out', str(out)],
                              capture_output=True, text=True, timeout=250)
        self.assertEqual(done.returncode, 0, done.stderr)
        result = json.loads((out / 'live.json').read_text())
        case = result['cases']['case']
        self.assertEqual(sorted(case['strategies']['baseline>ratio>unlimited']['hits']), ['m0.png', 'm1.png'])
        # Both textured images hit at once; the blank one goes through every stage in order.
        self.assertEqual(case['strategies']['baseline>ratio>unlimited']['attempts_by_stage_main'],
                         {'baseline': 3, 'ratio_075': 1, 'map_sift_unlimited': 1})
        self.assertGreater(case['cost']['baseline']['seconds_median_of_runs'], 0)
        self.assertIn('measured', case['cost']['baseline']['kind'])
        self.assertEqual(set(result['live_vs_replay_of_live_controls']), set(sr.STRATEGIES))


def load_tests(loader, tests, pattern):
    """Only this module's tests: the imported base classes are not collected a second time."""
    suite = unittest.TestSuite()
    suite.addTests(loader.loadTestsFromTestCase(Replay))
    names = [n for n in vars(Live) if n.startswith('test_')]
    if DIAG:
        suite.addTests(Live(n) for n in names)
    else:
        skip = unittest.FunctionTestCase(lambda: (_ for _ in ()).throw(
            unittest.SkipTest('set PCB_LOCALIZE_DIAG to test live mode')), description='live mode')
        suite.addTest(skip)
    return suite


if __name__ == '__main__':
    unittest.main()
