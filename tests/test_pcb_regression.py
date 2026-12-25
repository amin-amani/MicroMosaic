#!/usr/bin/env python3
"""Synthetic tests for scripts/pcb_regression.py. The "binary" here is a tiny fake, not pcb-mosaic."""
import copy
import hashlib
import json
import os
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

TOOL = Path(__file__).resolve().parents[1] / 'scripts' / 'pcb_regression.py'
NAMES = ['a.png', 'b.png', 'c.png', 'd.png']
ROWS = [['a.png', 'b.png'], ['c.png', 'd.png']]
CENTERS = {'a.png': [100, 100], 'b.png': [200, 100], 'c.png': [100, 200], 'd.png': [200, 200]}
K, X0, Y0 = 2.5, 10.0, 20.0


def transform(center, size=(101, 81)):
    """Pure translation that puts the image center at the given map point."""
    return [1, 0, (center[0] - X0) * K - (size[0] - 1) / 2, 0, 1, (center[1] - Y0) * K - (size[1] - 1) / 2]


def report(centers=CENTERS, unplaced=()):
    images = []
    for i, name in enumerate(NAMES):
        image = {'index': i, 'name': name, 'width': 101, 'height': 81, 'map_localized_directly': True,
                 'placed': name not in unplaced}
        if image['placed']:
            image['transform_macro_to_output'] = transform(centers[name])
        images.append(image)
    return {'tool': 'pcb-mosaic',
            'inputs': {'map': '/x/map.png', 'macro_dir': '/x', 'macro_count': 4, 'map_width': 400, 'map_height': 300},
            'output': {'mode': 'single', 'width': 500, 'height': 400, 'scale_output_px_per_median_macro_px': 1,
                       'coverage_percent': 80.0,
                       'output_to_map': {'valid': True, 'output_px_per_map_px': K,
                                         'map_x_of_output_origin': X0, 'map_y_of_output_origin': Y0}},
            'alignment': {'model': 'similarity', 'rms_similarity_px': 1.5, 'rms_affine_px': 1.0,
                          'model_note': 'kept similarity; x'},
            'images': images, 'pairs': [{'status': 'accepted'}],
            'hard_seams': [{'a': 'a.png', 'b': 'b.png'}], 'warnings': ['w'], 'extra_unknown_field': 1}


def reference(hashes=None, map_hash='0' * 64):
    hashes = hashes or {n: '1' * 64 for n in NAMES}
    return {'version': 1, 'map': {'sha256': map_hash}, 'map_size': [400, 300],
            'cases': {'case': {'rows': copy.deepcopy(ROWS),
                               'images': {n: {'sha256': hashes[n], 'center_map_px': list(CENTERS[n])}
                                          for n in NAMES}}}}


class Base(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix='pcb regression ')
        self.addCleanup(temp.cleanup)
        self.tmp = Path(temp.name).resolve()
        self.count = 0

    def write(self, data, name=None):
        self.count += 1
        path = self.tmp / (name or 'f%d.json' % self.count)
        path.write_text(data if isinstance(data, str) else json.dumps(data), encoding='utf-8')
        return path

    def tool(self, *args):
        return subprocess.run([sys.executable, str(TOOL), *map(str, args)], capture_output=True, text=True,
                              timeout=60)

    def compare(self, old, new, *extra, ref=None, code=0):
        self.count += 1
        out = self.tmp / ('result%d.json' % self.count)
        args = ['compare', '--baseline', self.write(old), '--candidate', self.write(new), '--json-out', out, *extra]
        if ref is not None:
            args += ['--reference', self.write(ref), '--reference-case', 'case']
        done = self.tool(*args)
        self.assertEqual(done.returncode, code, done.stderr)
        self.assertNotIn('Traceback', done.stderr)
        if code == 2:
            self.assertFalse(out.exists())
            return done
        return json.loads(out.read_text()), done.stdout


class Compare(Base):
    def test_identical_and_deterministic(self):
        first, text = self.compare(report(), report(), '--fail-on-lost-placement')
        second, _ = self.compare(report(), report(), '--fail-on-lost-placement')
        self.assertEqual(first, second)
        self.assertEqual(first['verdict'], {'placement': 'unchanged', 'gate': 'passed'})
        self.assertEqual({m['delta'] for m in first['metrics'].values()}, {0})
        self.assertIsNone(first['reference'])
        self.assertIn('not verified', text)

    def test_reordered_images_match_by_name(self):
        new = report()
        new['images'].reverse()
        self.assertEqual(self.compare(report(), new)[0]['images']['changes'], [])

    def test_equal_count_swap_and_gate(self):
        old, new = report(unplaced=['a.png']), report(unplaced=['b.png'])
        result, text = self.compare(old, new)
        self.assertEqual(result['verdict'], {'placement': 'mixed', 'gate': 'off'})
        self.assertEqual(result['metrics']['placed_images']['delta'], 0)
        self.assertEqual((result['images']['lost'], result['images']['newly_placed']), (['b.png'], ['a.png']))
        self.assertIn('LOST placement (1): b.png', text)
        result, _ = self.compare(old, new, '--fail-on-lost-placement', code=1)
        self.assertEqual(result['verdict']['gate'], 'failed')

    def test_recovery_passes_gate(self):
        result, _ = self.compare(report(unplaced=['a.png']), report(), '--fail-on-lost-placement')
        self.assertEqual(result['verdict']['placement'], 'recoveries')
        self.assertEqual(result['metrics']['hard_seams']['comparable'], 'caution')

    def test_directional_deltas_model_and_scale(self):
        new = report()
        new['output'].update(coverage_percent=75.5, mode='tiles', scale_output_px_per_median_macro_px=2)
        new['alignment'].update(model='affine', rms_similarity_px=2.0)
        new['hard_seams'] = []
        new['images'][0]['map_localized_directly'] = False
        result, _ = self.compare(report(), new)
        metrics = result['metrics']
        self.assertEqual(metrics['coverage_percent']['delta'], -4.5)
        self.assertIn('percentage points', metrics['coverage_percent']['unit'])
        self.assertEqual(metrics['rms_similarity_px']['delta'], 0.5)
        self.assertEqual(metrics['hard_seams']['delta'], -1)
        self.assertEqual(metrics['direct_map_localizations']['delta'], -1)
        self.assertTrue(result['alignment_model']['changed'])
        self.assertTrue(result['output']['scale']['changed'])
        self.assertTrue(result['output']['mode']['changed'])

    def test_legacy_optional_fields_and_bridging(self):
        old = report()
        del old['output']['output_to_map']
        del old['extra_unknown_field']
        new = report()
        new['experimental_group_bridging'] = {'bridges': []}
        self.compare(old, new)

    def test_unavailable_metrics_are_na(self):
        old = report()
        old['alignment'].update(rms_affine_px=0, model_note='similarity is the default model')
        new = report()
        del new['alignment']['rms_similarity_px']
        result, text = self.compare(old, new)
        for key in ('rms_affine_px', 'rms_similarity_px'):
            self.assertIsNone(result['metrics'][key]['delta'])
            self.assertEqual(result['metrics'][key]['comparable'], 'no')
        self.assertIsNone(result['metrics']['rms_affine_px']['before'])
        self.assertIn('N/A', text)
        none = report()
        none['pairs'] = []
        none['alignment'].update(rms_similarity_px=0, rms_affine_px=0)
        self.assertIsNone(self.compare(none, none)[0]['metrics']['rms_similarity_px']['before'])

    def test_incompatible_and_invalid(self):
        def renamed(r):
            r['images'][0]['name'] = 'z.png'
            r['hard_seams'] = []

        def set_in(*path_and_value):
            *path, key, value = path_and_value

            def apply(r):
                for step in path:
                    r = r[step]
                r[key] = value
            return apply

        cases = [renamed, set_in('images', 1, 'name', 'a.png'), set_in('inputs', 'macro_count', 3),
                 set_in('inputs', 'map_width', 401), set_in('images', 0, 'width', 102),
                 set_in('images', 0, 'placed', 1), set_in('inputs', 'macro_count', True),
                 set_in('output', 'coverage_percent', True), set_in('output', 'coverage_percent', 101),
                 set_in('output', 'coverage_percent', '80'), set_in('alignment', 'rms_similarity_px', -1),
                 set_in('alignment', 'model', 'magic'), set_in('hard_seams', {}), set_in('warnings', [1]),
                 set_in('images', 0, 'transform_macro_to_output', [1, 2]),
                 set_in('output', 'output_to_map', 'output_px_per_map_px', 0)]
        for change in cases:
            bad = report()
            change(bad)
            with self.subTest(case=cases.index(change)):
                self.compare(report(), bad, code=2)
        for raw in ('{', '[]', '{"a":1,"a":2}', json.dumps(report()).replace('80.0', 'NaN'),
                    json.dumps(report()).replace('80.0', '1e999'), '[' * 100000):
            self.compare(report(), raw, code=2)

    def test_usage_errors_and_no_overwrite(self):
        old = self.write(report())
        before = old.read_bytes()
        self.assertEqual(self.tool('compare', '--baseline', old, '--candidate', old, '--json-out', old).returncode, 2)
        self.assertEqual(old.read_bytes(), before)
        self.assertEqual(self.tool('compare', '--baseline', old).returncode, 2)
        self.assertEqual(self.tool('compare', '--baseline', old, '--candidate', old, '--reference', old).returncode, 2)
        self.assertEqual(self.tool('compare', '--baseline', old, '--candidate', self.tmp / 'none').returncode, 2)
        self.assertEqual(self.tool('--help').returncode, 0)


class Reference(Base):
    def test_projection_with_scale_and_offset(self):
        result, text = self.compare(report(), report(), ref=reference())
        ref = result['reference']
        self.assertEqual(ref['content_identity'], 'unverified')
        self.assertEqual(ref['candidate']['centers']['count'], 4)
        self.assertAlmostEqual(ref['candidate']['centers']['max'], 0, places=6)
        for key, order in ref['candidate']['order'].items():
            self.assertEqual(order['violation_count'], 0, key)
        self.assertEqual({k: v['evaluated'] for k, v in ref['candidate']['order'].items()},
                         {'same_row_x': 2, 'different_row_y': 4, 'horizontal_neighbors_x': 2,
                          'vertical_neighbors_y': 2})
        self.assertIn('not pixel truth', text)

    def test_deviation_swapped_order_and_reversed_rows(self):
        moved = dict(CENTERS, **{'a.png': [103, 104]})
        result, _ = self.compare(report(), report(moved), ref=reference())
        self.assertEqual(result['reference']['candidate']['centers']['worst'][0], {'name': 'a.png', 'deviation': 5.0})
        self.assertEqual(result['reference']['changes']['center_deviation']['max']['delta'], 5.0)
        swapped = dict(CENTERS, **{'a.png': CENTERS['b.png'], 'b.png': CENTERS['a.png']})
        result, _ = self.compare(report(), report(swapped), ref=reference())
        order = result['reference']['candidate']['order']
        self.assertEqual(order['horizontal_neighbors_x']['violations'], [['a.png', 'b.png']])
        self.assertEqual(result['reference']['changes']['order_on_common_images']['same_row_x']['delta'], 1)
        flipped = {n: [x, 300 - y] for n, (x, y) in CENTERS.items()}
        result, _ = self.compare(report(), report(flipped), ref=reference())
        self.assertEqual(result['reference']['candidate']['order']['different_row_y']['violation_count'], 4)

    def test_null_gap_is_not_bridged_and_zero_denominator(self):
        data = reference()
        data['cases']['case']['rows'] = [['a.png', None, 'b.png'], ['c.png', 'd.png']]
        result, _ = self.compare(report(), report(), ref=data)
        order = result['reference']['candidate']['order']
        self.assertEqual(order['horizontal_neighbors_x']['total_pairs'], 1)
        self.assertEqual(order['same_row_x']['total_pairs'], 2)
        data['cases']['case']['rows'] = [['a.png'], [None, 'b.png'], [None, None, 'c.png'], [None, None, None, 'd.png']]
        result, _ = self.compare(report(), report(), ref=data)
        empty = result['reference']['candidate']['order']['horizontal_neighbors_x']
        self.assertEqual((empty['evaluated'], empty['violation_fraction']), (0, None))

    def test_unplaced_and_common_subset(self):
        moved = dict(CENTERS, **{'b.png': [260, 100]})
        result, _ = self.compare(report(moved, unplaced=['a.png']), report(unplaced=['c.png']),
                                 '--fail-on-lost-placement', ref=reference(), code=1)
        ref = result['reference']
        self.assertEqual((ref['changes']['recovered'], ref['changes']['lost']), (['a.png'], ['c.png']))
        self.assertEqual(ref['baseline']['expected_unplaced'], ['a.png'])
        self.assertEqual(ref['changes']['common_images'], 2)
        self.assertEqual(ref['changes']['center_deviation']['max'], {'before': 60.0, 'after': 0.0, 'delta': -60.0})

    def test_missing_mapping_is_na(self):
        new = report()
        new['output']['output_to_map'] = {'valid': False}
        result, _ = self.compare(report(), new, ref=reference())
        centers = result['reference']['candidate']['centers']
        self.assertEqual((centers['count'], centers['median']), (0, None))
        self.assertIn('valid is false', centers['unavailable_reason'])
        self.assertIsNone(result['reference']['changes']['center_deviation']['median']['delta'])

    def test_invalid_reference(self):
        def mutate(function):
            data = reference()
            function(data, data['cases']['case'])
            return data

        for bad in (mutate(lambda d, c: d.update(version=2)),
                    mutate(lambda d, c: d['map'].update(sha256='xyz')),
                    mutate(lambda d, c: d.update(map_size=[401, 300])),
                    mutate(lambda d, c: d.update(cases={})),
                    mutate(lambda d, c: c['images']['a.png'].update(sha256='A' * 64)),
                    mutate(lambda d, c: c['images']['a.png'].update(center_map_px=[1])),
                    mutate(lambda d, c: c['images']['a.png'].update(center_map_px=[True, 1])),
                    mutate(lambda d, c: c['images']['a.png'].update(center_map_px=[401, 1])),
                    mutate(lambda d, c: c['rows'][0].append('a.png')),
                    mutate(lambda d, c: c['rows'][0].append('z.png')),
                    mutate(lambda d, c: c['rows'].pop()),
                    mutate(lambda d, c: (c['rows'].pop(), c['images'].pop('c.png'), c['images'].pop('d.png')))):
            self.compare(report(), report(), ref=bad, code=2)


FAKE = '''#!%s
import json, sys
from pathlib import Path
args = sys.argv[1:]
value = lambda flag: args[args.index(flag) + 1]
mode = %r
print('fake binary', mode)
if mode == 'fail':
    print('boom', file=sys.stderr)
    sys.exit(3)
if mode == 'mutate':
    image_extensions = {'.jpg', '.jpeg', '.png', '.tif', '.tiff', '.bmp', '.webp'}
    macro = next(p for p in Path(value('--macros')).iterdir()
                 if p.is_file() and p.suffix.lower() in image_extensions)
    macro.write_bytes(b'changed')
if mode != 'silent':
    out = Path(value('--output'))
    out.mkdir(parents=True)
    (out / 'report.json').write_text(%r)
'''


def jpeg_with_orientation(value):
    tiff = b'II*\0' + struct.pack('<IHHHIHHI', 8, 1, 0x0112, 3, 1, value, 0, 0)
    body = b'Exif\0\0' + tiff
    return b'\xff\xd8\xff\xe1' + struct.pack('>H', len(body) + 2) + body + b'\xff\xd9'


@unittest.skipUnless(os.name == 'posix', 'the fake executable needs a shebang')
class Runner(Base):
    def setUp(self):
        super().setUp()
        macros = self.tmp / 'case dir' / 'macro files'
        macros.mkdir(parents=True)
        for name in NAMES:
            (macros / name).write_bytes(name.encode())
        (macros / 'notes.txt').write_text('ignored')
        self.map = self.tmp / 'case dir' / 'map.png'
        self.map.write_bytes(b'BM synthetic map')
        self.case = {'version': 1, 'case_id': 'synthetic', 'map': 'map.png', 'macros': 'macro files',
                     'settings': {'output_mode': 'single', 'scale': 1, 'roi': [0, 0, 10, 10]}}

    def fake(self, mode='ok', data=None):
        self.count += 1
        path = self.tmp / ('fake binary %d' % self.count)
        path.write_text(FAKE % (sys.executable, mode, json.dumps(data or report())))
        path.chmod(0o755)
        return path

    def launch(self, old=None, new=None, extra=(), out='out dir'):
        case = self.write(self.case, 'case dir/case.json')
        return self.tool('run', '--case', case, '--baseline-bin', old or self.fake(),
                         '--candidate-bin', new or self.fake(), '--out', self.tmp / out, *extra)

    def record(self, out='out dir'):
        return json.loads((self.tmp / out / 'run.json').read_text())

    def hashed_reference(self):
        data = reference({n: hashlib.sha256(n.encode()).hexdigest() for n in NAMES},
                         hashlib.sha256(self.map.read_bytes()).hexdigest())
        return self.write(data)

    def test_success_artifacts_and_overwrite_refusal(self):
        done = self.launch()
        self.assertEqual(done.returncode, 0, done.stderr)
        out = self.tmp / 'out dir'
        for name in ('run.json', 'comparison.json', 'comparison.txt', 'baseline/stdout.log',
                     'baseline/output/report.json', 'candidate/output/report.json'):
            self.assertTrue((out / name).is_file(), name)
        record = self.record()
        self.assertEqual(record['status'], 'completed')
        command = record['commands']['candidate']
        self.assertEqual(command[command.index('--roi') + 1], '0,0,10,10')
        comparison = (out / 'comparison.json').read_text()
        self.assertNotIn(str(self.tmp), comparison)
        provenance = json.loads(comparison)['provenance']
        self.assertEqual(provenance['input_fingerprint'], record['input_fingerprint'])
        again = self.launch(out='second')
        self.assertEqual(again.returncode, 0, again.stderr)
        self.assertEqual((self.tmp / 'second' / 'comparison.json').read_text().count('input_fingerprint'), 1)
        self.assertEqual(self.launch().returncode, 2)
        self.assertEqual((out / 'comparison.json').read_text(), comparison)

    def test_gate_writes_before_exit_1(self):
        done = self.launch(new=self.fake(data=report(unplaced=['a.png'])), extra=['--fail-on-lost-placement'])
        self.assertEqual(done.returncode, 1, done.stderr)
        self.assertTrue((self.tmp / 'out dir' / 'comparison.json').is_file())

    def test_failing_stages_keep_diagnostics(self):
        for index, mode in enumerate(('fail', 'silent', 'mutate')):
            with self.subTest(mode=mode):
                (self.tmp / 'case dir' / 'macro files' / 'a.png').write_bytes(b'a.png')
                out = 'failed %d' % index
                done = self.launch(new=self.fake(mode), out=out)
                self.assertEqual(done.returncode, 2, done.stdout)
                self.assertEqual(self.record(out)['failed_stage'], 'candidate')
                self.assertTrue((self.tmp / out / 'candidate' / 'stderr.log').is_file())
                self.assertFalse((self.tmp / out / 'comparison.json').exists())

    def test_rejected_before_launch(self):
        for settings in ({'output': '/x'}, {'map': 'y'}, {'scale': True}, {'tile_size': 1.5}, {'model': 'x'}):
            self.case['settings'] = settings
            self.assertEqual(self.launch().returncode, 2, settings)
        self.case['settings'] = {}
        self.assertEqual(self.launch(out='case dir/macro files/out').returncode, 2)
        self.assertEqual(self.launch(old=self.tmp / 'missing').returncode, 2)
        self.assertFalse((self.tmp / 'out dir').exists())

    def test_reference_verified_and_bad_hash(self):
        extra = ['--reference', self.hashed_reference(), '--reference-case', 'case']
        done = self.launch(extra=extra)
        self.assertEqual(done.returncode, 0, done.stderr)
        result = json.loads((self.tmp / 'out dir' / 'comparison.json').read_text())
        self.assertEqual(result['reference']['content_identity'], 'verified_raw_input_sha256')
        self.assertEqual(result['reference']['candidate']['centers']['count'], 4)
        (self.tmp / 'case dir' / 'macro files' / 'b.png').write_bytes(b'other')
        done = self.launch(extra=extra, out='bad hash')
        self.assertEqual(done.returncode, 2)
        self.assertIn('does not match the reference', done.stderr)
        self.assertFalse((self.tmp / 'bad hash').exists())

    def test_ambiguous_exif_orientation_is_na(self):
        for orientation, count in ((1, 4), (3, 0), (6, 4)):
            self.map.write_bytes(jpeg_with_orientation(orientation))
            out = 'exif %d' % orientation
            done = self.launch(extra=['--reference', self.hashed_reference(), '--reference-case', 'case'], out=out)
            self.assertEqual(done.returncode, 0, done.stderr)
            result = json.loads((self.tmp / out / 'comparison.json').read_text())
            self.assertEqual(result['reference']['candidate']['centers']['count'], count, orientation)


if __name__ == '__main__':
    unittest.main()
