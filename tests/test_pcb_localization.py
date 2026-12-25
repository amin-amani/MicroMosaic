#!/usr/bin/env python3
"""Tests for the MM-020 benchmark. Synthetic data only.

Driver tests use a fake diagnostic executable (POSIX). Tests of the real executable run when
PCB_LOCALIZE_DIAG names a built pcb-localize-diag, and are reported as skipped otherwise.
"""
import hashlib
import json
import os
import random
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib
from pathlib import Path

SCRIPTS = Path(__file__).resolve().parents[1] / 'scripts'
TOOL = SCRIPTS / 'pcb_localization.py'
sys.path.insert(0, str(SCRIPTS))
import pcb_localization as loc  # noqa: E402

DIAG = os.environ.get('PCB_LOCALIZE_DIAG')


def write_png(path, width, height, rows):
    def chunk(tag, body):
        return struct.pack('>I', len(body)) + tag + body + struct.pack('>I', zlib.crc32(tag + body))
    raw = b''.join(b'\0' + bytes(row) for row in rows)
    path.write_bytes(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, 0, 0, 0, 0))
                     + chunk(b'IDAT', zlib.compress(raw, 1)) + chunk(b'IEND', b''))


class Base(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix='pcb loc ')
        self.addCleanup(temp.cleanup)
        self.tmp = Path(temp.name).resolve()

    def tool(self, *args):
        return subprocess.run([sys.executable, str(TOOL), *map(str, args)], capture_output=True, text=True,
                              timeout=280)

    def reference(self, centers, size, map_path, macros):
        sha = lambda p: hashlib.sha256(p.read_bytes()).hexdigest()
        data = {'version': 1, 'map': {'sha256': sha(map_path)}, 'map_size': list(size), 'cases': {'c': {
            'rows': [sorted(centers)],
            'images': {n: {'sha256': sha(macros / n), 'center_map_px': c} for n, c in centers.items()}}}}
        path = self.tmp / ('ref%d.json' % len(list(self.tmp.glob('ref*.json'))))
        path.write_text(json.dumps(data))
        return path


FAKE = '''#!%s
import json, sys
from pathlib import Path
args = sys.argv[1:]
value = lambda f: args[args.index(f) + 1]
variant = value('--variant')
params = dict(macro_sift=2500, map_sift=6000, map_long_side_cap=3000, clahe_clip=2, ratio=0.85,
              model='similarity', ransac_iterations=4000, ransac_confidence=0.999, work_size=1600)
params.update({'ratio_075': {'ratio': 0.75}, 'affine_full': {'model': 'affine'}}.get(variant, {}))
if %r:
    params['work_size'] += variant != 'native' and variant != 'baseline'
Path(__file__ + '.argv').open('a').write(json.dumps(args) + '\\n')
macros = []
for p in sorted(Path(value('--macros')).iterdir()):
    good = p.name == 'a.png' and variant != 'ratio_075' or p.name == 'b.png' and variant == 'affine_full'
    item = dict(name=p.name, width=11, height=11, direct=good, inliers=40 if good else 0,
                note='ok' if good else 'few_inliers', rms_map_px=1.0 if good else None, error=None, attempts=[])
    if good:
        item['transform_macro_to_map'] = [1, 0, 5, 0, 1, 5]
    else:
        item['attempts'] = [dict(fit_ok=True, gate='few_inliers', inliers=8, long_side=800,
                                 center_map_px=[13, 14])]
    macros.append(item)
Path(value('--out')).write_text(json.dumps(dict(schema_version=1, tool='pcb-localize-diag', variant=variant,
    parameters=params, opencv_version='x', threads=1, map=dict(width=100, height=80), macros=macros)))
'''


@unittest.skipUnless(os.name == 'posix', 'the fake executable needs a shebang')
class Driver(Base):
    def setUp(self):
        super().setUp()
        self.macros = self.tmp / 'macro dir'
        self.macros.mkdir()
        for name in ('a.png', 'b.png'):
            (self.macros / name).write_bytes(name.encode())
        self.map = self.tmp / 'map.png'
        self.map.write_bytes(b'BM synthetic')

    def fake(self, leaky=False):
        path = self.tmp / ('fake%d' % leaky)
        path.write_text(FAKE % (sys.executable, leaky))
        path.chmod(0o755)
        return path

    def launch(self, out='out', *extra, diag=None):
        return self.tool('run', '--diag', diag or self.fake(), '--map', self.map, '--macros', self.macros,
                         '--out', self.tmp / out, '--variants', 'ratio_075,affine_full', '--seeds', '1', *extra)

    def test_gains_losses_schema_and_evaluation(self):
        reference = self.reference({'a.png': [10, 10], 'b.png': [13, 10]}, (100, 80), self.map, self.macros)
        done = self.launch('out', '--reference', reference, '--reference-case', 'c')
        self.assertEqual(done.returncode, 0, done.stderr)
        result = json.loads((self.tmp / 'out' / 'results.json').read_text())
        self.assertEqual(result['schema_version'], 1)
        variants = result['variants']
        self.assertEqual(variants['ratio_075']['losses'], ['a.png'])
        self.assertEqual(variants['affine_full']['gains'], ['b.png'])
        self.assertEqual(variants['affine_full']['stable_gains'], ['b.png'])
        self.assertEqual(variants['baseline']['reference']['direct_distance'], {'a.png': 0.0})
        self.assertEqual(variants['baseline']['reference']['best_rejected']['b.png']['distance'], 4.0)
        self.assertEqual(variants['affine_full']['reference']['common_with_baseline']['count'], 1)
        self.assertEqual(result['parity']['baseline_vs_native'], [])
        self.assertIn('not', (self.tmp / 'out' / 'summary.md').read_text())

    def test_empty_seeds_disable_stability_evaluation(self):
        done = self.launch('empty-seeds', '--seeds', '')
        self.assertEqual(done.returncode, 0, done.stderr)
        result = json.loads((self.tmp / 'empty-seeds' / 'results.json').read_text())
        for variant in result['variants'].values():
            self.assertEqual(variant['stable_gains'], [])
            self.assertEqual(variant['stability_status'], 'not_evaluated')

    def test_per_image_errors_are_excluded_and_reported(self):
        script = self.tmp / 'error-diag'
        script.write_text(FAKE.replace("error=None, attempts=[]",
                                        "error=('execution failed' if p.name == 'b.png' and variant == 'affine_full' else None), attempts=[]")
                         % (sys.executable, False))
        script.chmod(0o755)
        done = self.launch('errors', diag=script)
        self.assertEqual(done.returncode, 0, done.stderr)
        result = json.loads((self.tmp / 'errors' / 'results.json').read_text())
        affine = result['variants']['affine_full']
        self.assertEqual(affine['gains'], [])
        self.assertEqual(affine['stable_gains'], [])
        self.assertEqual(affine['invalid_observations'], ['b.png'])
        self.assertEqual(affine['errors'], ['b.png'])
        self.assertNotIn('b.png', affine['still_failed'])

    def test_baseline_replicate_success_prevents_stable_gain(self):
        script = self.tmp / 'replicate-diag'
        source = FAKE.replace(
            "good = p.name == 'a.png' and variant != 'ratio_075' or p.name == 'b.png' and variant == 'affine_full'",
            "good = (p.name == 'a.png' and variant != 'ratio_075' or "
            "p.name == 'b.png' and (variant == 'affine_full' or "
            "variant == 'baseline' and '--seed' in args and value('--seed') == '1'))")
        script.write_text(source % (sys.executable, False))
        script.chmod(0o755)
        done = self.launch('replicates', '--seeds', '1,2', diag=script)
        self.assertEqual(done.returncode, 0, done.stderr)
        result = json.loads((self.tmp / 'replicates' / 'results.json').read_text())
        self.assertEqual(result['variants']['affine_full']['stable_gains'], [])
        self.assertIn('b.png', result['variants']['affine_full']['gains'])

    def test_native_baseline_mismatch_disables_decision_eligibility(self):
        script = self.tmp / 'parity-diag'
        script.write_text(FAKE.replace("note='ok' if good else 'few_inliers'",
                                        "note='native mismatch' if variant == 'native' else ('ok' if good else 'few_inliers')")
                         % (sys.executable, False))
        script.chmod(0o755)
        done = self.launch('parity', diag=script)
        self.assertEqual(done.returncode, 0, done.stderr)
        result = json.loads((self.tmp / 'parity' / 'results.json').read_text())
        self.assertNotEqual(result['parity']['baseline_vs_native'], [])
        self.assertFalse(result['decision_eligible'])

    def test_reference_never_reaches_the_executable(self):
        results = []
        for index, x in enumerate((10, 70)):
            reference = self.reference({'a.png': [x, 10], 'b.png': [13, 10]}, (100, 80), self.map, self.macros)
            done = self.launch('out%d' % index, '--reference', reference, '--reference-case', 'c')
            self.assertEqual(done.returncode, 0, done.stderr)
            data = json.loads((self.tmp / ('out%d' % index) / 'results.json').read_text())
            results.append(data['images'])
        self.assertEqual(results[0], results[1])
        argv = (self.tmp / 'fake0.argv').read_text()
        self.assertNotIn('ref', argv.replace(str(self.tmp), ''))

    def test_uncontrolled_variant_is_rejected(self):
        done = self.launch(diag=self.fake(leaky=True))
        self.assertEqual(done.returncode, 2)
        self.assertIn('changed', done.stderr)

    def test_native_report_rms_mismatch_is_reported(self):
        native = self.tmp / 'native.json'
        native.write_text(json.dumps({
            'tool': 'pcb-mosaic', 'inputs': {'macro_count': 2},
            'output': {'mode': 'single'}, 'alignment': {'model': 'similarity'},
            'images': [
                {'name': 'a.png', 'width': 11, 'height': 11, 'placed': True,
                 'map_localized_directly': True, 'map_inliers': 40,
                 'map_rms_map_px': 9.25, 'map_note': 'ok'},
                {'name': 'b.png', 'width': 11, 'height': 11, 'placed': False,
                 'map_localized_directly': False, 'map_inliers': 0,
                 'map_rms_map_px': None, 'map_note': 'few_inliers'}],
            'groups': [], 'hard_seams': [], 'warnings': [], 'pairs': []}))
        reference = self.reference({'a.png': [10, 10], 'b.png': [13, 10]}, (100, 80), self.map, self.macros)
        done = self.launch('out', '--reference', reference, '--reference-case', 'c',
                           '--native-report', native)
        self.assertEqual(done.returncode, 0, done.stderr)
        mismatches = json.loads((self.tmp / 'out' / 'results.json').read_text())['parity']['native_report']
        self.assertIn({'name': 'a.png', 'field': 'rms_map_px', 'report': 9.25, 'tool': 1.0},
                      mismatches)

    def test_diagnostic_timeout_is_reported(self):
        slow = self.tmp / 'slow-diag'
        slow.write_text('#!%s\nimport time\ntime.sleep(5)\n' % sys.executable)
        slow.chmod(0o755)
        done = self.launch('timeout-out', '--timeout', '0.1', diag=slow)
        self.assertEqual(done.returncode, 2)
        self.assertIn('timed out', done.stderr)

    def test_bad_inputs_and_collisions(self):
        reference = self.reference({'a.png': [1, 1], 'b.png': [2, 2]}, (100, 80), self.map, self.macros)
        (self.macros / 'b.png').write_bytes(b'changed')
        done = self.launch('h', '--reference', reference, '--reference-case', 'c')
        self.assertEqual(done.returncode, 2)
        self.assertIn('SHA-256', done.stderr)
        self.assertFalse((self.tmp / 'h').exists())
        (self.tmp / 'exists').mkdir()
        self.assertEqual(self.launch('exists').returncode, 2)
        self.assertEqual(self.launch('macro dir/out').returncode, 2)
        self.assertEqual(self.launch('v', '--variants', 'nope').returncode, 2)
        self.assertEqual(self.launch('s', '--seeds', 'x').returncode, 2)
        self.assertEqual(self.launch('p', diag=self.tmp / 'absent').returncode, 2)


class Inventory(Base):
    def test_unplaced_images_are_described_from_recorded_fields(self):
        def image(name, group, placed, direct):
            return {'name': name, 'width': 10, 'height': 10, 'group': group, 'placed': placed,
                    'map_localized_directly': direct, 'map_inliers': 12 if direct else 0,
                    'map_note': 'ok' if direct else 'few_inliers'}
        report = {'tool': 'pcb-mosaic', 'inputs': {'macro_count': 3, 'map_width': 9, 'map_height': 9},
                  'output': {'mode': 'single', 'coverage_percent': 1}, 'alignment': {'model': 'similarity'},
                  'images': [image('a', 0, True, True), image('b', 1, False, True), image('c', 1, False, False)],
                  'groups': [{'id': 1, 'images': ['b', 'c'], 'map_note': 'weak'}], 'hard_seams': [],
                  'warnings': [], 'pairs': [
                      {'a': 'a', 'b': 'c', 'status': 'rejected', 'reason': 'too_few_inliers', 'inliers': 9},
                      {'a': 'b', 'b': 'c', 'status': 'accepted', 'inliers': 30}]}
        path = self.tmp / 'r.json'
        path.write_text(json.dumps(report))
        out = self.tmp / 'i.json'
        done = self.tool('inventory', '--report', path, '--out', out)
        self.assertEqual(done.returncode, 0, done.stderr)
        entry = json.loads(out.read_text())['unplaced']['c']
        self.assertEqual(entry['accepted_partners'], ['b'])
        self.assertEqual(entry['strongest_cross_group_pair']['reason'], 'too_few_inliers')
        self.assertEqual(self.tool('inventory', '--report', path, '--out', out).returncode, 2)
        path.write_text('{')
        self.assertEqual(self.tool('inventory', '--report', path, '--out', self.tmp / 'j').returncode, 2)

    def test_group_count_rule(self):
        report = {'groups': [{'id': 0, 'images': ['a', 'b']}]}
        def macros(a, b):
            return {'a': {'direct': a > 0, 'inliers': a}, 'b': {'direct': b > 0, 'inliers': b}}
        rows = loc.group_anchors(report, {'one_weak': macros(29, 0), 'strong': macros(30, 0),
                                          'two': macros(10, 10)})[0]['variants']
        self.assertEqual([rows[k]['meets_count_rule'] for k in ('one_weak', 'strong', 'two')], [False, True, True])


@unittest.skipUnless(DIAG, 'set PCB_LOCALIZE_DIAG to test the real executable')
class Executable(Base):
    """Known geometry: each macro is a 2x nearest-neighbour enlargement of a map crop (scale 0.5)."""
    ORIGINS = {'m0.png': (60, 50), 'm1.png': (400, 300)}

    def setUp(self):
        super().setUp()
        rng = random.Random(20)
        width, height = 800, 600
        board = [bytearray([90] * width) for _ in range(height)]
        for _ in range(2600):
            x, y, w, h = rng.randrange(width), rng.randrange(height), rng.randrange(3, 16), rng.randrange(3, 16)
            value = rng.randrange(256)
            for row in board[y:y + h]:
                row[x:x + w] = bytes([value]) * len(row[x:x + w])
        self.map = self.tmp / 'map.png'
        write_png(self.map, width, height, board)
        self.macros = self.tmp / 'macros'
        self.macros.mkdir()
        for name, (x0, y0) in self.ORIGINS.items():
            crop = [row[x0:x0 + 320] for row in board[y0:y0 + 220]]
            big = [bytes(v for v in row for _ in (0, 1)) for row in crop]
            write_png(self.macros / name, 640, 440, [row for row in big for _ in (0, 1)])
        write_png(self.macros / 'z_blank.png', 640, 440, [bytes([90]) * 640] * 440)

    def diag(self, variant, name, *extra):
        out = self.tmp / name
        done = subprocess.run([DIAG, '--map', str(self.map), '--macros', str(self.macros), '--variant', variant,
                               '--out', str(out), *extra], capture_output=True, text=True, timeout=200)
        self.assertEqual(done.returncode, 0, done.stderr)
        data = json.loads(out.read_text(), parse_constant=self.fail)
        return data, {m['name']: m for m in data['macros']}

    def test_self_test(self):
        done = subprocess.run([DIAG, '--self-test'], capture_output=True, text=True, timeout=60)
        self.assertEqual(done.returncode, 0, done.stderr)

    def test_known_geometry_scale_blank_parity_and_determinism(self):
        _, native = self.diag('native', 'n.json')
        _, first = self.diag('baseline', 'a.json')
        _, second = self.diag('baseline', 'b.json')
        for name, (x0, y0) in self.ORIGINS.items():
            item = first[name]
            self.assertTrue(item['direct'], item)
            x, y = loc.center(item)
            self.assertLess(abs(x - (x0 + 159.5)), 1.5)
            self.assertLess(abs(y - (y0 + 109.5)), 1.5)
            for attempt in item['attempts']:
                if attempt['gate'] == 'passed':     # every working scale reports original-pixel units
                    self.assertAlmostEqual(attempt['scale_map_px_per_macro_px'], 0.5, delta=0.01)
            winner = item['attempts'][item['winner']]
            self.assertEqual(winner['inliers'], max(a['inliers'] for a in item['attempts'] if a['gate'] == 'passed'))
        blank = first['z_blank.png']
        self.assertFalse(blank['direct'])
        self.assertIsNone(blank['rms_map_px'])
        self.assertEqual({a['gate'] for a in blank['attempts']}, {'too_few_keypoints'})
        self.assertEqual(loc.parity(first, native, ('direct', 'inliers', 'note', 'transform_macro_to_map')), [])
        keys = ('direct', 'inliers', 'note', 'transform_macro_to_map', 'winner')
        self.assertEqual(loc.parity(first, second, keys), [])

    def test_seed_zero_is_repeatable_and_nonzero(self):
        first_data, first = self.diag('baseline', 'seed-zero-a.json', '--seed', '0')
        second_data, second = self.diag('baseline', 'seed-zero-b.json', '--seed', '0')
        self.assertEqual(first_data['seed'], 0)
        keys = ('direct', 'inliers', 'note', 'rms_map_px', 'transform_macro_to_map')
        self.assertEqual(loc.parity(first, second, keys), [])

    def test_each_variant_changes_only_its_factor(self):
        base = self.diag('baseline', 'base.json')[0]['parameters']
        for variant, expected in loc.VARIANTS.items():
            parameters = self.diag(variant, variant + '.json')[0]['parameters']
            self.assertEqual({k for k in base if parameters[k] != base[k]}, expected, variant)

    def test_bad_inputs(self):
        def code(*args):
            return subprocess.run([DIAG, *map(str, args)], capture_output=True, timeout=100).returncode
        good = ['--map', self.map, '--macros', self.macros, '--variant', 'baseline']
        self.assertEqual(code(*good, '--out', self.map), 2)
        self.assertEqual(code(*good, '--out', self.tmp / 'o', '--reference', 'x'), 2)
        self.assertEqual(code('--map', self.tmp / 'no.png', '--macros', self.macros, '--variant', 'baseline',
                              '--out', self.tmp / 'o'), 2)
        (self.macros / 'broken.jpg').write_bytes(b'not an image')
        _, items = self.diag('baseline', 'broken.json')
        self.assertIn('cannot read image', items['broken.jpg']['error'])


if __name__ == '__main__':
    unittest.main()
