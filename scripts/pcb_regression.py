#!/usr/bin/env python3
"""Local before/after regression tooling for pcb-mosaic (MM-019). Python 3.9+, standard library only.

  compare  compare two native report.json files offline
  run      run two local builds on one identical case, then compare

Exit codes: 0 valid comparison (not necessarily an improvement), 1 explicit gate failed,
2 usage, input, execution or incomparable-data error.
"""
import argparse
import hashlib
import json
import math
import os
import re
import statistics
import subprocess
import sys
from pathlib import Path

SCHEMA_VERSION = 1
REPO = Path(__file__).resolve().parents[1]
# The same extensions as listImages() in src/analysis.cpp.
IMAGE_EXTENSIONS = {'.jpg', '.jpeg', '.png', '.tif', '.tiff', '.bmp', '.webp'}
EPS = 1e-6          # map px; smaller differences are ties in the order diagnostics
WORST_COUNT = 5


class Failure(Exception):
    """Any condition that must end with exit status 2."""


def need(ok, message):
    if not ok:
        raise Failure(message)


# ---------------------------------------------------------------- strict JSON and field checks
def _unique(pairs):
    result = dict(pairs)
    need(len(result) == len(pairs), 'duplicate JSON key')
    return result


def _nonfinite(text):
    raise Failure('non-finite number ' + text)


def _float(text):
    value = float(text)
    if not math.isfinite(value):
        _nonfinite(text)
    return value


def load_json(path, what):
    try:
        with open(path, encoding='utf-8-sig') as stream:
            data = json.load(stream, object_pairs_hook=_unique, parse_constant=_nonfinite, parse_float=_float)
    except Failure as error:
        raise Failure('%s: %s' % (what, error)) from None
    except (OSError, ValueError, RecursionError) as error:
        raise Failure('%s: cannot read JSON (%s)' % (what, error)) from None
    need(isinstance(data, dict), what + ': top level must be an object')
    return data


def number(value, what, low=None, high=None):
    need(type(value) in (int, float), what + ' must be a number')
    need(-1e15 <= value <= 1e15, what + ' is out of range')
    need(low is None or value >= low, '%s must be >= %s' % (what, low))
    need(high is None or value <= high, '%s must be <= %s' % (what, high))
    return value


def integer(value, what, low=0):
    need(type(value) is int, what + ' must be an integer')
    number(value, what, low)
    return value


def typed(value, kind, what):
    need(isinstance(value, kind), '%s must be a %s' % (what, kind.__name__))
    return value


def text(value, what):
    need(isinstance(value, str) and value != '', what + ' must be a non-empty string')
    return value


# ---------------------------------------------------------------- native report
def parse_report(path, what):
    data = load_json(path, what)
    need(data.get('tool', 'pcb-mosaic') == 'pcb-mosaic', what + ': not a pcb-mosaic report')
    inputs = typed(data.get('inputs'), dict, what + ': inputs')
    count = integer(inputs.get('macro_count'), what + ': inputs.macro_count', 1)
    map_size = [integer(inputs.get(k), what + ': inputs.' + k, 1) for k in ('map_width', 'map_height')]

    images = {}
    for item in typed(data.get('images'), list, what + ': images'):
        typed(item, dict, what + ': images[]')
        name = text(item.get('name'), what + ': images[].name')
        need(name not in images, what + ': duplicate image name ' + repr(name))
        entry = {'size': [integer(item.get(k), '%s: images[].%s' % (what, k), 1) for k in ('width', 'height')],
                 'placed': typed(item.get('placed'), bool, what + ': images[].placed'),
                 'direct': None, 'transform': None}
        if 'map_localized_directly' in item:
            entry['direct'] = typed(item['map_localized_directly'], bool, what + ': images[].map_localized_directly')
        if 'transform_macro_to_output' in item:
            values = typed(item['transform_macro_to_output'], list, what + ': transform_macro_to_output')
            need(len(values) == 6, what + ': transform_macro_to_output needs 6 numbers')
            entry['transform'] = [number(v, what + ': transform value') for v in values]
        images[name] = entry
    need(len(images) == count, '%s: images has %d entries, inputs.macro_count is %d' % (what, len(images), count))

    output = typed(data.get('output'), dict, what + ': output')
    out = {'mode': text(output.get('mode'), what + ': output.mode'),
           'coverage': number(output.get('coverage_percent'), what + ': output.coverage_percent', 0, 100),
           'scale': None, 'roi': None, 'size': None, 'to_map': None,
           'to_map_reason': 'report has no output.output_to_map'}
    if 'scale_output_px_per_median_macro_px' in output:
        out['scale'] = number(output['scale_output_px_per_median_macro_px'], what + ': output scale', 0)
        need(out['scale'] > 0, what + ': output scale must be positive')
    if 'width' in output or 'height' in output:
        out['size'] = [integer(output.get(k), '%s: output.%s' % (what, k), 1) for k in ('width', 'height')]
    if 'roi_map_px' in output:
        roi = typed(output['roi_map_px'], list, what + ': output.roi_map_px')
        need(len(roi) == 4, what + ': output.roi_map_px needs 4 numbers')
        out['roi'] = [number(v, what + ': roi value') for v in roi]
    if 'output_to_map' in output:
        mapping = typed(output['output_to_map'], dict, what + ': output.output_to_map')
        if not typed(mapping.get('valid'), bool, what + ': output_to_map.valid'):
            out['to_map_reason'] = 'output_to_map.valid is false (no reliable map registration)'
        else:
            keys = ('output_px_per_map_px', 'map_x_of_output_origin', 'map_y_of_output_origin')
            present = [number(mapping[k], what + ': ' + k) for k in keys if k in mapping]
            if len(present) == 3:
                need(present[0] > 0, what + ': output_px_per_map_px must be positive')
                out['to_map'] = present
            else:
                out['to_map_reason'] = 'output_to_map is incomplete'

    alignment = typed(data.get('alignment'), dict, what + ': alignment')
    model = alignment.get('model')
    need(model in ('similarity', 'affine'), what + ': alignment.model must be similarity or affine')
    pairs = data.get('pairs')
    accepted = None
    if pairs is not None:
        typed(pairs, list, what + ': pairs')
        accepted = sum(typed(p, dict, what + ': pairs[]').get('status') == 'accepted' for p in pairs)
    rms = {}
    for key in ('rms_similarity_px', 'rms_affine_px'):
        value = alignment.get(key)
        reason = None
        if value is None:
            reason = 'not in report'
        else:
            number(value, '%s: alignment.%s' % (what, key), 0)
            # The product writes 0 when the fit was not computed.
            if accepted == 0:
                reason = 'no accepted pairs'
            elif key == 'rms_affine_px' and alignment.get('model_note') == 'similarity is the default model':
                reason = 'affine fit not evaluated'
            elif value == 0 and accepted is None:
                reason = '0 without pair data may mean not computed'
        rms[key] = (None if reason else value, reason)

    seams = typed(data.get('hard_seams'), list, what + ': hard_seams')
    for seam in seams:
        typed(seam, dict, what + ': hard_seams[]')
        for side in ('a', 'b'):
            need(text(seam.get(side), what + ': hard_seams[].' + side) in images,
                 what + ': hard seam names an unknown image')
    warnings = typed(data.get('warnings'), list, what + ': warnings')
    need(all(isinstance(w, str) for w in warnings), what + ': warnings must be strings')
    return {'map_size': map_size, 'images': images, 'output': out, 'model': model, 'rms': rms,
            'seams': len(seams), 'warnings': len(warnings)}


def check_compatible(a, b):
    need(a['map_size'] == b['map_size'], 'incompatible reports: map dimensions differ')
    only_a, only_b = sorted(set(a['images']) - set(b['images'])), sorted(set(b['images']) - set(a['images']))
    need(not only_a and not only_b,
         'incompatible reports: image sets differ (only baseline: %s; only candidate: %s)' % (only_a[:5], only_b[:5]))
    for name in sorted(a['images']):
        need(a['images'][name]['size'] == b['images'][name]['size'],
             'incompatible reports: image dimensions differ for ' + repr(name))


# ---------------------------------------------------------------- human reference
def parse_reference(path, case_id):
    data = load_json(path, 'reference')
    need(data.get('version') == 1 and type(data.get('version')) is int, 'reference: version must be 1')

    def sha(entry, what):
        value = typed(entry, dict, what).get('sha256')
        need(isinstance(value, str) and re.fullmatch(r'[0-9a-f]{64}', value), what + '.sha256 is malformed')
        return value

    map_sha = sha(data.get('map'), 'reference: map')
    size = typed(data.get('map_size'), list, 'reference: map_size')
    need(len(size) == 2, 'reference: map_size needs [width, height]')
    size = [integer(v, 'reference: map_size', 1) for v in size]
    cases = typed(data.get('cases'), dict, 'reference: cases')
    need(case_id in cases, 'reference: case %r not found (available: %s)' % (case_id, sorted(cases)))
    case = typed(cases[case_id], dict, 'reference: case')
    images = {}
    for name, entry in typed(case.get('images'), dict, 'reference: images').items():
        text(name, 'reference: image name')
        what = 'reference: images[%r]' % name
        digest = sha(entry, what)
        center = typed(entry.get('center_map_px'), list, what + '.center_map_px')
        need(len(center) == 2, what + '.center_map_px needs [x, y]')
        images[name] = {'sha256': digest,
                        'center': [number(v, what + '.center_map_px', 0, limit) for v, limit in zip(center, size)]}
    need(images, 'reference: case has no images')
    rows = typed(case.get('rows'), list, 'reference: rows')
    seen = []
    for row in rows:
        for cell in typed(row, list, 'reference: rows[]'):
            if cell is not None:
                seen.append(text(cell, 'reference: cell'))
    need(len(seen) == len(set(seen)), 'reference: an image appears twice in rows')
    need(set(seen) == set(images), 'reference: rows and images name different sets')
    return {'case_id': case_id, 'map_sha256': map_sha, 'map_size': size, 'rows': rows, 'images': images}


def project_centers(report, frame_reason):
    """Returns ({name: [map x, map y]}, {name: why it could not be projected})."""
    points, skipped = {}, {}
    to_map = report['output']['to_map']
    for name, image in report['images'].items():
        if not image['placed']:
            skipped[name] = 'unplaced'
        elif frame_reason:
            skipped[name] = frame_reason
        elif to_map is None:
            skipped[name] = report['output']['to_map_reason']
        elif image['transform'] is None:
            skipped[name] = 'placed image has no transform_macro_to_output'
        else:
            t, (width, height) = image['transform'], image['size']
            cx, cy = (width - 1) / 2.0, (height - 1) / 2.0   # as footprint() in src/common.hpp
            k, x0, y0 = to_map
            point = [x0 + (t[0] * cx + t[1] * cy + t[2]) / k, y0 + (t[3] * cx + t[4] * cy + t[5]) / k]
            need(all(math.isfinite(v) for v in point), 'projected center is not finite for ' + repr(name))
            points[name] = point
    return points, skipped


def order_pairs(rows):
    """Expected pairs (first must have the smaller coordinate on the given axis)."""
    cells = [(r, c, n) for r, row in enumerate(rows) for c, n in enumerate(row) if n is not None]
    at = {(r, c): n for r, c, n in cells}
    result = {'same_row_x': [], 'different_row_y': [], 'horizontal_neighbors_x': [], 'vertical_neighbors_y': []}
    for i, (r, _, name) in enumerate(cells):        # row-major, so the first of a pair is left or above
        for r2, _, other in cells[i + 1:]:
            result['same_row_x' if r == r2 else 'different_row_y'].append((name, other))
    for r, c, name in cells:                        # a null cell is never bridged
        if (r, c + 1) in at:
            result['horizontal_neighbors_x'].append((name, at[(r, c + 1)]))
        if (r + 1, c) in at:
            result['vertical_neighbors_y'].append((name, at[(r + 1, c)]))
    return result


def order_check(pairs, points, axis, only=None):
    violations, ties, evaluated = [], 0, 0
    for first, second in pairs:
        usable = first in points and second in points
        if not usable or (only is not None and (first, second) not in only):
            continue
        evaluated += 1
        difference = points[second][axis] - points[first][axis]
        if abs(difference) <= EPS:
            ties += 1
        elif difference < 0:
            violations.append([first, second])
    return {'total_pairs': len(pairs), 'evaluated': evaluated, 'skipped': len(pairs) - evaluated, 'ties': ties,
            'violation_count': len(violations), 'violations': sorted(violations),
            'violation_fraction': round(len(violations) / evaluated, 6) if evaluated else None}


def axis_of(key):
    return 0 if key.endswith('_x') else 1


def deviation_summary(deviations):
    if not deviations:
        return {'count': 0, 'median': None, 'max': None, 'worst': []}
    worst = sorted(deviations.items(), key=lambda item: (-item[1], item[0]))[:WORST_COUNT]
    return {'count': len(deviations), 'median': round(statistics.median(deviations.values()), 6),
            'max': round(max(deviations.values()), 6),
            'worst': [{'name': n, 'deviation': round(d, 6)} for n, d in worst]}


def evaluate_reference(reference, baseline, candidate, verified, frame_reason):
    names = set(reference['images'])
    pairs = order_pairs(reference['rows'])
    truth = {n: e['center'] for n, e in reference['images'].items()}
    result = {'case_id': reference['case_id'], 'expected_images': len(names),
              'content_identity': 'verified_raw_input_sha256' if verified else 'unverified',
              'unit': 'map px',
              'reference_self_order': {k: order_check(v, truth, axis_of(k)) for k, v in pairs.items()}}
    sides = {}
    for label, report in (('baseline', baseline), ('candidate', candidate)):
        need(report['map_size'] == reference['map_size'],
             'reference map_size %s does not match the %s report map size %s'
             % (reference['map_size'], label, report['map_size']))
        need(set(report['images']) == names,
             'reference image names do not match the %s report (only reference: %s; only report: %s)'
             % (label, sorted(names - set(report['images']))[:5], sorted(set(report['images']) - names)[:5]))
        points, skipped = project_centers(report, frame_reason)
        deviations = {n: math.hypot(p[0] - truth[n][0], p[1] - truth[n][1]) for n, p in points.items()}
        sides[label] = (points, deviations)
        centers = deviation_summary(deviations)
        centers['not_evaluated'] = [{'name': n, 'reason': skipped[n]} for n in sorted(skipped)]
        centers['unavailable_reason'] = None if points else '; '.join(sorted(set(skipped.values())))
        result[label] = {'expected_unplaced': sorted(n for n in names if not report['images'][n]['placed']),
                         'centers': centers,
                         'order': {k: order_check(v, points, axis_of(k)) for k, v in pairs.items()}}
    (points_a, dev_a), (points_b, dev_b) = sides['baseline'], sides['candidate']
    common = set(points_a) & set(points_b)
    before = deviation_summary({n: dev_a[n] for n in common})
    after = deviation_summary({n: dev_b[n] for n in common})
    order = {}
    for key, items in pairs.items():
        shared = {(a, b) for a, b in items if a in common and b in common}
        old = order_check(items, points_a, axis_of(key), shared)
        new = order_check(items, points_b, axis_of(key), shared)
        order[key] = {'evaluated': len(shared), 'before': old['violation_count'], 'after': new['violation_count'],
                      'delta': new['violation_count'] - old['violation_count'] if shared else None}
    result['changes'] = {
        'recovered': sorted(n for n in names
                            if not baseline['images'][n]['placed'] and candidate['images'][n]['placed']),
        'lost': sorted(n for n in names if baseline['images'][n]['placed'] and not candidate['images'][n]['placed']),
        'common_images': len(common),
        'center_deviation': {k: {'before': before[k], 'after': after[k],
                                 'delta': round(after[k] - before[k], 6) if common else None}
                             for k in ('median', 'max')},
        'order_on_common_images': order}
    return result


# ---------------------------------------------------------------- comparison
def metric(unit, before, after, comparable='yes', notes=(), reasons=(None, None)):
    delta = None
    if before is not None and after is not None and comparable != 'no':
        delta = round(after - before, 6)
        delta = int(delta) if isinstance(before, int) and isinstance(after, int) else delta
    entry = {'unit': unit, 'before': before, 'after': after, 'delta': delta, 'comparable': comparable,
             'notes': list(notes)}
    if any(reasons):
        entry['unavailable'] = {'before': reasons[0], 'after': reasons[1]}
        entry['comparable'] = 'no'
    return entry


def compare_reports(a, b, gate, provenance=None, reference=None, frame_reason=None):
    check_compatible(a, b)
    names = sorted(a['images'])
    ia, ib = a['images'], b['images']
    lost = [n for n in names if ia[n]['placed'] and not ib[n]['placed']]
    gained = [n for n in names if not ia[n]['placed'] and ib[n]['placed']]
    changes = []
    for n in names:
        change = {'name': n}
        for key, field in (('placed', 'placed'), ('map_localized_directly', 'direct')):
            if ia[n][field] != ib[n][field]:
                change[key] = {'before': ia[n][field], 'after': ib[n][field]}
        if len(change) > 1:
            changes.append(change)

    warnings = []
    if provenance is None:
        provenance = {'mode': 'report_only'}
        warnings.append('report-only comparison: input content, settings and binaries are not verified '
                        '(matching names and dimensions do not prove identical data)')
    oa, ob = a['output'], b['output']
    population = ['placed image set changed; fit and seams describe different populations, lower is not '
                  'automatically better'] if lost or gained else []
    scale_note = []
    for key, label in (('scale', 'output scale'), ('mode', 'output mode'), ('roi', 'ROI'),
                       ('size', 'output size')):
        if oa[key] != ob[key]:
            warnings.append(label + ' differs between baseline and candidate')
    if oa['scale'] != ob['scale']:
        scale_note = ['output scale differs']
    coverage_notes, coverage_state = list(scale_note), 'yes'
    if oa['roi'] != ob['roi']:
        coverage_state, coverage_notes = 'no', ['ROI differs: coverage has a different denominator']
    elif oa['size'] != ob['size'] or lost or gained or scale_note:
        coverage_state = 'caution'
        coverage_notes.append('relative to each run\'s own output region, which can differ')
    model_note = ['selected alignment model changed'] if a['model'] != b['model'] else []
    if model_note:
        warnings.append(model_note[0])
    fit_state = 'caution' if population or model_note or scale_note else 'yes'

    def placed(report):
        return sum(e['placed'] for e in report['images'].values())

    def direct(report):
        values = [e['direct'] for e in report['images'].values()]
        return (None, 'map_localized_directly missing') if None in values else (sum(values), None)

    metrics = {
        'placed_images': metric('images', placed(a), placed(b)),
        'unplaced_images': metric('images', len(names) - placed(a), len(names) - placed(b)),
        'total_images': metric('images', len(names), len(names)),
        'direct_map_localizations': metric('images', direct(a)[0], direct(b)[0],
                                           reasons=(direct(a)[1], direct(b)[1])),
        'coverage_percent': metric('percentage points (delta), percent (values)', oa['coverage'], ob['coverage'],
                                   coverage_state, coverage_notes),
        'hard_seams': metric('seams', a['seams'], b['seams'], fit_state, population + model_note + scale_note),
        'warnings': metric('warnings', a['warnings'], b['warnings']),
    }
    for key in ('rms_similarity_px', 'rms_affine_px'):
        (va, ra), (vb, rb) = a['rms'][key], b['rms'][key]
        notes = population + model_note + scale_note
        if key == 'rms_affine_px':
            notes = notes + ['diagnostic fit; not necessarily the selected model']
        metrics[key] = metric('px', va, vb, fit_state, notes, (ra, rb))

    placement = 'mixed' if lost and gained else 'losses' if lost else 'recoveries' if gained else 'unchanged'
    result = {
        'schema_version': SCHEMA_VERSION,
        'delta_definition': 'candidate minus baseline',
        'verdict': {'placement': placement, 'gate': ('failed' if lost else 'passed') if gate else 'off'},
        'provenance': provenance,
        'warnings': warnings,
        'alignment_model': {'before': a['model'], 'after': b['model'], 'changed': a['model'] != b['model']},
        'output': {key: {'before': oa[key], 'after': ob[key], 'changed': oa[key] != ob[key]}
                   for key in ('mode', 'scale', 'roi', 'size')},
        'metrics': metrics,
        'images': {'lost': lost, 'newly_placed': gained,
                   'unplaced_before': [n for n in names if not ia[n]['placed']],
                   'unplaced_after': [n for n in names if not ib[n]['placed']],
                   'changes': changes},
        'reference': None,
    }
    if reference is not None:
        verified = provenance['mode'] == 'run'
        if not verified:
            warnings.append('reference: content identity unverified; assumes the reference uses the raw pixel '
                            'frame of the report map (EXIF orientation ignored)')
        result['reference'] = evaluate_reference(reference, a, b, verified, frame_reason)
    return result


def show(value):
    return 'N/A' if value is None else '%g' % value if isinstance(value, float) else str(value)


def summary(result):
    images, verdict = result['images'], result['verdict']
    lines = ['pcb regression comparison (delta = candidate - baseline)',
             'verdict: placement %s, gate %s' % (verdict['placement'], verdict['gate']),
             'LOST placement (%d): %s' % (len(images['lost']), ', '.join(images['lost']) or 'none'),
             'newly placed (%d): %s' % (len(images['newly_placed']), ', '.join(images['newly_placed']) or 'none'),
             'unplaced after (%d): %s' % (len(images['unplaced_after']), ', '.join(images['unplaced_after']) or 'none')]
    for change in images['changes']:
        if 'map_localized_directly' in change:
            flag = change['map_localized_directly']
            lines.append('direct map localization %s: %s -> %s' % (change['name'], flag['before'], flag['after']))
    model = result['alignment_model']
    lines.append('alignment model: %s -> %s' % (model['before'], model['after']))
    for key, value in result['output'].items():
        if value['changed']:
            lines.append('output %s: %s -> %s' % (key, value['before'], value['after']))
    for key, item in result['metrics'].items():
        line = '  %-26s %s -> %s  delta %s [%s]' % (key, show(item['before']), show(item['after']),
                                                    show(item['delta']), item['unit'])
        if item['comparable'] != 'yes':
            line += '  (%s)' % ('caution' if item['comparable'] == 'caution' else 'not comparable')
        if 'unavailable' in item:
            line += '  N/A: ' + '; '.join('%s: %s' % (k, v) for k, v in item['unavailable'].items() if v)
        lines.append(line)
    ref = result['reference']
    if ref:
        lines.append('human reference case %s (%s; approximate centers, not pixel truth)'
                     % (ref['case_id'], ref['content_identity']))
        for side in ('baseline', 'candidate'):
            centers = ref[side]['centers']
            lines.append('  %s: expected but unplaced %d: %s' % (side, len(ref[side]['expected_unplaced']),
                                                                 ', '.join(ref[side]['expected_unplaced']) or 'none'))
            lines.append('    center deviation (map px): count %d, median %s, max %s'
                         % (centers['count'], show(centers['median']), show(centers['max'])))
            if centers['unavailable_reason']:
                lines.append('    N/A: ' + centers['unavailable_reason'])
            if centers['worst']:
                lines.append('    worst: ' + ', '.join('%s %s' % (w['name'], show(w['deviation']))
                                                       for w in centers['worst']))
            for key, order in ref[side]['order'].items():
                lines.append('    order %s: %d violations / %d evaluated, %d ties, %d skipped (of %d)%s'
                             % (key, order['violation_count'], order['evaluated'], order['ties'], order['skipped'],
                                order['total_pairs'],
                                ''.join(' [%s | %s]' % tuple(v) for v in order['violations'][:WORST_COUNT])))
        change = ref['changes']
        lines.append('  recovered: %s; lost: %s' % (', '.join(change['recovered']) or 'none',
                                                    ', '.join(change['lost']) or 'none'))
        lines.append('  common images %d: ' % change['common_images'] + ', '.join(
            '%s deviation %s -> %s (delta %s)' % (k, show(v['before']), show(v['after']), show(v['delta']))
            for k, v in change['center_deviation'].items()))
        for key, value in change['order_on_common_images'].items():
            lines.append('    common %s: violations %d -> %d over %d pairs'
                         % (key, value['before'], value['after'], value['evaluated']))
    lines += ['warning: ' + w for w in result['warnings']]
    lines.append('These are proxies. They do not measure text continuity or absolute accuracy; review visually.')
    return '\n'.join(lines) + '\n'


def to_json(data):
    return json.dumps(data, indent=2, sort_keys=True, allow_nan=False, ensure_ascii=True) + '\n'


def write_new(path, content):
    try:
        with open(path, 'x', encoding='utf-8') as stream:
            stream.write(content)
    except OSError as error:
        raise Failure('cannot create %s (%s)' % (path, error.strerror or error)) from None


def inside(path, parent):
    return path == parent or parent in path.parents


def check_destination(path, label):
    need(not os.path.lexists(path), label + ' already exists; refusing to overwrite: %s' % path)
    need(not ((REPO / '.git').exists() and inside(path.resolve(), REPO)),
         label + ' must be outside the repository')


# ---------------------------------------------------------------- runner
def file_sha256(path):
    digest = hashlib.sha256()
    try:
        with open(path, 'rb') as stream:
            for block in iter(lambda: stream.read(1 << 20), b''):
                digest.update(block)
    except OSError as error:
        raise Failure('cannot read %s (%s)' % (path, error.strerror or error)) from None
    return digest.hexdigest()


def exif_orientation(path):
    """EXIF orientation 1..8 of JPEG, PNG or TIFF (1 if absent); None if it cannot be established."""
    def tiff(data):
        order = {b'II': 'little', b'MM': 'big'}.get(data[:2])
        if order is None:
            return None

        def read(at, size):
            chunk = data[at:at + size]
            if len(chunk) != size:
                raise ValueError('truncated')
            return int.from_bytes(chunk, order)
        start = read(4, 4)
        for i in range(read(start, 2)):
            entry = start + 2 + 12 * i
            if read(entry, 2) == 0x0112:
                value = read(entry + 8, 2)
                return value if 1 <= value <= 8 else None
        return 1

    try:
        with open(path, 'rb') as stream:
            head = stream.read(8)
            if head[:2] == b'\xff\xd8':
                stream.seek(2)
                while True:
                    marker = stream.read(4)
                    if len(marker) < 4 or marker[0] != 0xff or marker[1] in (0xda, 0xd9):
                        return 1
                    body = stream.read(int.from_bytes(marker[2:], 'big') - 2)
                    if marker[1] == 0xe1 and body[:6] == b'Exif\0\0':
                        return tiff(body[6:])
            if head == b'\x89PNG\r\n\x1a\n':
                while True:
                    chunk = stream.read(8)
                    if len(chunk) < 8 or chunk[4:] == b'IEND':
                        return 1
                    length = int.from_bytes(chunk[:4], 'big')
                    if chunk[4:] == b'eXIf':
                        return tiff(stream.read(length))
                    stream.seek(length + 4, 1)
            if head[:2] in (b'II', b'MM'):
                return tiff(head + stream.read())
            return 1 if head[:2] == b'BM' else None
    except (OSError, ValueError):
        return None


def frame_problem(map_path, size):
    """Why the reference coordinate frame cannot be tied to the raw map pixels, or None."""
    orientation = exif_orientation(map_path)
    if orientation == 1 or (orientation in (5, 6, 7, 8) and size[0] != size[1]):
        return None    # for 90-degree rotations a matching non-square map_size identifies the raw frame
    if orientation is None:
        return 'map EXIF orientation cannot be established'
    return 'map EXIF orientation %d makes the reference frame ambiguous' % orientation


def positive(kind):
    def check(value, what):
        value = integer(value, what, 1) if kind is int else number(value, what, 0)
        need(value > 0, what + ' must be positive')
        return value
    return check


def non_negative(kind):
    return lambda value, what: integer(value, what) if kind is int else number(value, what, 0)


def choice(*options):
    def check(value, what):
        need(value in options, '%s must be one of %s' % (what, ', '.join(options)))
        return value
    return check


def roi_value(value, what):
    need(isinstance(value, list) and len(value) == 4, what + ' must be [x, y, width, height]')
    values = [number(v, what) for v in value]
    need(values[2] > 0 and values[3] > 0, what + ' needs a positive size')
    return values


SETTINGS = {
    'output_mode': choice('auto', 'single', 'tiles'), 'model': choice('auto', 'similarity', 'affine'),
    'scale': positive(float), 'max_memory_mb': positive(float), 'tile_size': positive(int),
    'tile_margin': non_negative(int), 'work_size': positive(int), 'max_features': positive(int),
    'blend_width': non_negative(float), 'hard_seam_px': non_negative(float), 'roi': roi_value,
    'experimental_group_bridging': lambda value, what: typed(value, bool, what),
}


def load_case(path):
    data = load_json(path, 'case')
    unknown = sorted(set(data) - {'version', 'case_id', 'map', 'macros', 'settings'})
    need(not unknown, 'case: unknown keys %s' % unknown)
    need(type(data.get('version')) is int and data['version'] == 1, 'case: version must be 1')
    case_id = text(data.get('case_id'), 'case: case_id')
    settings = typed(data.get('settings', {}), dict, 'case: settings')
    unknown = sorted(set(settings) - set(SETTINGS))
    need(not unknown, 'case: unsupported settings %s (allowed: %s)' % (unknown, sorted(SETTINGS)))
    settings = {k: SETTINGS[k](settings[k], 'case: settings.' + k) for k in sorted(settings)}
    base = Path(path).resolve().parent
    map_path = (base / text(data.get('map'), 'case: map')).resolve()
    macros = (base / text(data.get('macros'), 'case: macros')).resolve()
    need(map_path.is_file(), 'case: map is not a file: %s' % map_path)
    need(macros.is_dir(), 'case: macros is not a directory: %s' % macros)
    return {'case_id': case_id, 'map': map_path, 'macros': macros, 'settings': settings}


def settings_args(settings):
    args = []
    for key, value in settings.items():
        flag = '--' + key.replace('_', '-')
        if key == 'experimental_group_bridging':
            args += [flag] if value else []
        elif key == 'roi':
            args += [flag, ','.join(repr(v) for v in value)]
        else:
            args += [flag, str(value)]
    return args


def fingerprint(case):
    try:
        macros = sorted(p for p in case['macros'].iterdir() if p.is_file() and p.suffix.lower() in IMAGE_EXTENSIONS)
    except OSError as error:
        raise Failure('cannot list macros (%s)' % error) from None
    need(macros, 'no images in the macro directory')
    files = {p.name: file_sha256(p) for p in macros}
    map_sha = file_sha256(case['map'])
    combined = json.dumps([['map', map_sha]] + [['macro', n, files[n]] for n in sorted(files)])
    return {'sha256': hashlib.sha256(combined.encode('ascii')).hexdigest(), 'map_sha256': map_sha, 'macros': files}


def run_command(args):
    out = Path(os.path.abspath(args.out))
    case = load_case(args.case)
    check_destination(out, '--out')
    need(not inside(out.resolve(), case['macros']), '--out must not be inside the macro directory')
    binaries = {}
    for label, value in (('baseline', args.baseline_bin), ('candidate', args.candidate_bin)):
        path = Path(value).resolve()
        need(path.is_file() and os.access(path, os.X_OK), '%s binary is not an executable file: %s' % (label, path))
        binaries[label] = {'path': path, 'sha256': file_sha256(path)}
    reference = parse_reference(args.reference, args.reference_case) if args.reference else None
    inputs = fingerprint(case)
    if reference:
        need(inputs['map_sha256'] == reference['map_sha256'], 'map SHA-256 does not match the reference')
        need(set(inputs['macros']) == set(reference['images']), 'macro names do not match the reference case')
        wrong = sorted(n for n, d in inputs['macros'].items() if d != reference['images'][n]['sha256'])
        need(not wrong, 'macro SHA-256 does not match the reference: %s' % wrong[:5])

    record = {'schema_version': SCHEMA_VERSION, 'case_id': case['case_id'], 'status': 'running',
              'settings': case['settings'], 'input_fingerprint': inputs['sha256'],
              'map': str(case['map']), 'macros': str(case['macros']),
              'binaries': {k: {'path': str(v['path']), 'sha256': v['sha256']} for k, v in binaries.items()},
              'commands': {}, 'exit_codes': {}}
    try:
        out.mkdir(parents=True)
    except OSError as error:
        raise Failure('cannot create --out (%s)' % error) from None

    def save():
        (out / 'run.json').write_text(to_json(record), encoding='utf-8')

    stage = 'setup'
    try:
        reports = {}
        for stage in ('baseline', 'candidate'):
            need(fingerprint(case) == inputs, 'inputs changed before this stage')
            folder = out / stage
            folder.mkdir()
            output = folder / 'output'          # created by the binary, so a report in it cannot be stale
            command = [str(binaries[stage]['path']), '--map', str(case['map']), '--macros', str(case['macros']),
                       '--output', str(output)] + settings_args(case['settings'])
            record['commands'][stage] = command
            save()
            with open(folder / 'stdout.log', 'wb') as stdout, open(folder / 'stderr.log', 'wb') as stderr:
                code = subprocess.run(command, cwd=folder, stdin=subprocess.DEVNULL, stdout=stdout,
                                      stderr=stderr, check=False).returncode
            record['exit_codes'][stage] = code
            need(code == 0, 'binary exited with status %d; see %s' % (code, folder / 'stderr.log'))
            need(fingerprint(case) == inputs, 'inputs changed during this stage')
            need(file_sha256(binaries[stage]['path']) == binaries[stage]['sha256'], 'binary changed during the run')
            need((output / 'report.json').is_file(), 'the binary wrote no report.json')
            reports[stage] = parse_report(output / 'report.json', stage + ' report')
            need(set(reports[stage]['images']) == set(inputs['macros']),
                 'report image names differ from the macro directory')
        stage = 'comparison'
        provenance = {'mode': 'run', 'case_id': case['case_id'], 'input_fingerprint': inputs['sha256'],
                      'settings': case['settings'],
                      'binary_sha256': {k: v['sha256'] for k, v in binaries.items()}}
        frame = frame_problem(case['map'], reports['baseline']['map_size']) if reference else None
        result = compare_reports(reports['baseline'], reports['candidate'], args.fail_on_lost_placement,
                                 provenance, reference, frame)
        human = summary(result)
        write_new(out / 'comparison.json', to_json(result))
        write_new(out / 'comparison.txt', human)
    except (Failure, OSError, KeyboardInterrupt) as error:
        record.update(status='failed', failed_stage=stage, error=str(error) or type(error).__name__)
        save()
        raise Failure('%s stage failed: %s (diagnostics kept in %s)' % (stage, record['error'], out)) from None
    record['status'] = 'completed'
    save()
    sys.stdout.write(human)
    return 1 if result['verdict']['gate'] == 'failed' else 0


def compare_command(args):
    target = Path(os.path.abspath(args.json_out)) if args.json_out else None
    if target:
        check_destination(target, '--json-out')
    reference = parse_reference(args.reference, args.reference_case) if args.reference else None
    result = compare_reports(parse_report(args.baseline, 'baseline report'),
                             parse_report(args.candidate, 'candidate report'),
                             args.fail_on_lost_placement, reference=reference)
    if target:
        write_new(target, to_json(result))
    sys.stdout.write(summary(result))
    return 1 if result['verdict']['gate'] == 'failed' else 0


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest='command', required=True)
    compare = commands.add_parser('compare', help='compare two native report.json files', allow_abbrev=False)
    compare.add_argument('--baseline', required=True, metavar='OLD.json')
    compare.add_argument('--candidate', required=True, metavar='NEW.json')
    compare.add_argument('--json-out', metavar='RESULT.json', help='new file for the JSON result')
    run = commands.add_parser('run', help='run two local builds on one case', allow_abbrev=False)
    run.add_argument('--case', required=True, metavar='CASE.json')
    run.add_argument('--baseline-bin', required=True, metavar='OLD')
    run.add_argument('--candidate-bin', required=True, metavar='NEW')
    run.add_argument('--out', required=True, metavar='NEW_DIR')
    for sub in (compare, run):
        sub.add_argument('--fail-on-lost-placement', action='store_true',
                         help='exit 1 if any previously placed image is now unplaced')
        sub.add_argument('--reference', metavar='PATH', help='human layout reference (needs --reference-case)')
        sub.add_argument('--reference-case', metavar='ID')
    args = parser.parse_args(argv)
    if (args.reference is None) != (args.reference_case is None):
        parser.error('--reference and --reference-case must be given together')
    if hasattr(sys.stdout, 'reconfigure'):
        sys.stdout.reconfigure(errors='backslashreplace')
    try:
        return compare_command(args) if args.command == 'compare' else run_command(args)
    except (Failure, OSError, UnicodeError) as error:
        print('error: %s' % error, file=sys.stderr)
        return 2


if __name__ == '__main__':
    sys.exit(main())
