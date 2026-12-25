#!/usr/bin/env python3
"""Direct-localization benchmark and failure analysis (MM-020). Diagnostics only; Python 3.9+, stdlib.

  run        run fixed variants of pcb-localize-diag on one case and compare them
  inventory  explain the unplaced images of one native report.json from what it records

The reference is used for input hash checks and for evaluation after all estimation has finished.
It is never passed to the diagnostic executable. Exit codes: 0 completed, 2 error.
"""
import argparse
import collections
import math
import statistics
import subprocess
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import pcb_regression as reg  # noqa: E402  (strict JSON, reference schema, order checks)
from pcb_regression import Failure, need  # noqa: E402

VARIANTS = {  # name: parameters that differ from the baseline (checked against the tool's own output)
    'baseline': set(),
    'macro_sift_unlimited': {'macro_sift'},
    'ratio_075': {'ratio'},
    'clahe_off': {'clahe_clip'},
    'clahe_clip4': {'clahe_clip'},
    'affine_full': {'model'},
    'ransac_budget': {'ransac_iterations', 'ransac_confidence'},
    'map_sift_unlimited': {'map_sift'},
    'map_full_res': {'map_long_side_cap'},
}


# ---------------------------------------------------------------- diagnostic tool output
def load_diag(path, variant, names):
    data = reg.load_json(path, variant)
    need(data.get('schema_version') == 1 and data.get('tool') == 'pcb-localize-diag', variant + ': unknown schema')
    need(data.get('variant') == variant, variant + ': output is for another variant')
    macros = {}
    for item in reg.typed(data.get('macros'), list, variant + ': macros'):
        name = reg.text(reg.typed(item, dict, variant + ': macro').get('name'), variant + ': name')
        need(name not in macros, variant + ': duplicate name')
        reg.typed(item.get('direct'), bool, variant + ': direct')
        reg.integer(item.get('inliers'), variant + ': inliers')
        if item['direct']:
            transform = reg.typed(item.get('transform_macro_to_map'), list, variant + ': transform')
            need(len(transform) == 6, variant + ': transform needs 6 numbers')
            for value in transform:
                reg.number(value, variant + ': transform')
            reg.integer(item.get('width'), variant + ': width', 1)
            reg.integer(item.get('height'), variant + ': height', 1)
        macros[name] = item
    need(set(macros) == set(names), variant + ': image set differs from the macro directory')
    return data, macros


def center(item, transform=None):
    t = transform or item['transform_macro_to_map']
    x, y = (item['width'] - 1) / 2.0, (item['height'] - 1) / 2.0
    return [t[0] * x + t[1] * y + t[2], t[3] * x + t[4] * y + t[5]]


def best_rejected(item):
    """The rejected attempt with most inliers (the last note alone is not a trace)."""
    fits = [a for a in item.get('attempts', []) if a.get('fit_ok') and a.get('gate') != 'passed']
    return max(fits, key=lambda a: a['inliers']) if fits else None


def parity(left, right, keys=('direct', 'inliers', 'note', 'rms_map_px', 'transform_macro_to_map')):
    return [{'name': n, 'field': k, 'left': left[n].get(k), 'right': right[n].get(k)}
            for n in sorted(left) for k in keys if left[n].get(k) != right[n].get(k)]


def native_report_parity(path, baseline):
    data = reg.load_json(path, 'native report')
    images = {}
    for item in reg.typed(data.get('images'), list, 'native report: images'):
        images[reg.text(item.get('name'), 'native report: name')] = item
    need(set(images) == set(baseline), 'native report image names differ from the macro directory')
    mismatches = []
    for name, item in sorted(images.items()):
        mine = baseline[name]
        need(item.get('width') == mine['width'] and item.get('height') == mine['height'],
             'native report dimensions differ for ' + name)
        for theirs, ours in (('map_localized_directly', 'direct'), ('map_inliers', 'inliers'),
                             ('map_rms_map_px', 'rms_map_px'), ('map_note', 'note')):
            if item.get(theirs) != mine[ours]:
                mismatches.append({'name': name, 'field': ours, 'report': item.get(theirs), 'tool': mine[ours]})
    return data, mismatches


# ---------------------------------------------------------------- evaluation (after estimation only)
def distance(a, b):
    return round(math.hypot(a[0] - b[0], a[1] - b[1]), 3)


def spread_of(values):
    values = list(values)
    return {'count': len(values), 'median': round(statistics.median(values), 3) if values else None,
            'max': round(max(values), 3) if values else None}


def evaluate(reference, results, baseline):
    truth = {n: e['center'] for n, e in reference['images'].items()}
    pairs = reg.order_pairs(reference['rows'])
    base_points = {n: center(m) for n, m in baseline.items() if m['direct'] and not m.get('error')}
    out = {}
    for variant, macros in results.items():
        points = {n: center(m) for n, m in macros.items() if m['direct'] and not m.get('error')}
        common = set(points) & set(base_points)
        order = {}
        for key, items in pairs.items():
            shared = {(a, b) for a, b in items if a in common and b in common}
            own = reg.order_check(items, points, reg.axis_of(key))
            order[key] = {
                'violations': own['violation_count'], 'evaluated': own['evaluated'], 'total': own['total_pairs'],
                'common_evaluated': len(shared),
                'common_baseline': reg.order_check(items, base_points, reg.axis_of(key), shared)['violation_count'],
                'common_variant': reg.order_check(items, points, reg.axis_of(key), shared)['violation_count']}
        rejected = {}
        for name, item in macros.items():
            attempt = None if item['direct'] else best_rejected(item)
            if attempt and attempt['center_map_px'][0] is not None:
                rejected[name] = {'gate': attempt['gate'], 'inliers': attempt['inliers'],
                                  'long_side': attempt['long_side'],
                                  'distance': distance(attempt['center_map_px'], truth[name])}
        out[variant] = {
            'direct_distance': {n: distance(p, truth[n]) for n, p in sorted(points.items())},
            'distance': spread_of(distance(p, truth[n]) for n, p in points.items()),
            'common_with_baseline': {
                'count': len(common),
                'baseline': spread_of(distance(base_points[n], truth[n]) for n in common),
                'variant': spread_of(distance(points[n], truth[n]) for n in common)},
            'order': order, 'best_rejected': rejected}
    return out


def group_anchors(report, results):
    """Count rule of registerToMap() per group of the supplied report; consistency is not evaluated."""
    groups = []
    for group in report.get('groups', []):
        row = {'id': group.get('id'), 'placed_in_report': group.get('placed'), 'images': group.get('images', []),
               'variants': {}}
        for variant, macros in results.items():
            direct = [macros[n]['inliers'] for n in row['images'] if n in macros and macros[n]['direct']]
            row['variants'][variant] = {'anchors': len(direct), 'max_inliers': max(direct, default=0),
                                        'meets_count_rule': len(direct) >= 2 or max(direct, default=0) >= 30}
        groups.append(row)
    return groups


# ---------------------------------------------------------------- run
def markdown(result):
    lines = ['# Direct localization benchmark (%s)' % result['case_id'], '',
             'Direct map localization only. It is **not** final placement, and not a production result.',
             'OpenCV %s, threads %s. Input identity verified against reference: %s.'
             % (result['environment']['opencv_version'], result['environment']['threads'],
                'yes' if result['inputs']['verified_against_reference'] else 'no'),
             'Traced baseline equals the product function analyzeMacro(): %s.'
             % ('yes' if not result['parity']['baseline_vs_native'] else 'NO - treat every number as a proxy'),
             'Equality with a product report.json: %s.'
             % ('not checked' if result['parity']['native_report'] is None
                else 'NO' if result['parity']['native_report'] else 'yes'), '',
             '| variant | direct | gains | losses | stable gains | suspicious | errors | seconds | '
             'median/max distance (n) |', '|---|---|---|---|---|---|---|---|---|']
    for name, v in result['variants'].items():
        ref = v['reference']
        far = 'N/A' if not ref or not ref['distance']['count'] else '%s / %s (%d)' % (
            ref['distance']['median'], ref['distance']['max'], ref['distance']['count'])
        lines.append('| %s | %d/%d | %d | %d | %d | %d | %d | %.1f | %s |' % (
            name, len(v['direct']), result['inputs']['macro_count'], len(v['gains']), len(v['losses']),
            len(v['stable_gains']), len(v['suspicious']), len(v['errors']), v['seconds'], far))
    lines += ['', 'Gains and losses are relative to the traced baseline of the same run. A stable gain is direct in '
              'every seed replicate of the variant and in no replicate of the baseline.',
              'Distances are to reference centers in map px: a diagnostic aid, not ground truth.']
    for name, v in result['variants'].items():
        if name != 'baseline' and (v['gains'] or v['losses']):
            lines += ['', '**%s**: gained %s; lost %s' % (name, ', '.join(v['gains']) or 'none',
                                                          ', '.join(v['losses']) or 'none')]
    lines += ['', '## Per image (inliers if direct, otherwise the last product gate)', '',
              '| image | ' + ' | '.join(result['variants']) + ' |', '|---' * (len(result['variants']) + 1) + '|']
    for image, row in result['images'].items():
        cells = [('**%d**' % c['inliers']) if c['direct'] else c['note'] for c in row.values()]
        lines.append('| %s | %s |' % (image.replace('|', '\\|'), ' | '.join(cells)))
    if result['groups'] is not None:
        lines += ['', '## Anchors per group of the supplied report (count rule only, not a placement prediction)', '',
                  '| group | size | ' + ' | '.join(result['variants']) + ' |',
                  '|---' * (len(result['variants']) + 2) + '|']
        for g in result['groups']:
            lines.append('| %s | %d | %s |' % (g['id'], len(g['images']), ' | '.join(
                '%d (max %d)%s' % (c['anchors'], c['max_inliers'], ' ok' if c['meets_count_rule'] else '')
                for c in g['variants'].values())))
    return '\n'.join(lines) + '\n'


def run(args):
    out = Path(args.out).resolve()
    reg.check_destination(Path(args.out), '--out')
    diag = Path(args.diag).resolve()
    need(diag.is_file(), 'diagnostic executable not found: %s' % diag)
    case = {'map': Path(args.map).resolve(), 'macros': Path(args.macros).resolve()}
    need(case['map'].is_file() and case['macros'].is_dir(), '--map must be a file and --macros a directory')
    need(not reg.inside(out, case['macros']), '--out must not be inside the macro directory')
    variants = args.variants.split(',') if args.variants else list(VARIANTS)
    need(len(set(variants)) == len(variants) and set(variants) <= set(VARIANTS),
         'unknown or repeated variant; available: ' + ', '.join(VARIANTS))
    variants = ['baseline'] + [v for v in variants if v != 'baseline']
    try:
        seeds = [int(s) for s in args.seeds.split(',') if s != '']
    except ValueError:
        raise Failure('--seeds must be integers') from None
    need(len(set(seeds)) == len(seeds) and all(s >= 0 for s in seeds), '--seeds must be distinct and >= 0')
    need(math.isfinite(args.timeout) and args.timeout > 0, '--timeout must be a positive number')

    reference = reg.parse_reference(args.reference, args.reference_case) if args.reference else None
    inputs = reg.fingerprint(case)
    names = sorted(inputs['macros'])
    if reference:
        need(inputs['map_sha256'] == reference['map_sha256'], 'map SHA-256 does not match the reference')
        need(set(names) == set(reference['images']), 'macro names do not match the reference case')
        wrong = [n for n in names if inputs['macros'][n] != reference['images'][n]['sha256']]
        need(not wrong, 'macro SHA-256 does not match the reference: %s' % wrong[:5])
    diag_sha = reg.file_sha256(diag)

    out.mkdir(parents=True)
    (out / 'raw').mkdir()

    def launch(variant, seed, label):
        target = out / 'raw' / (label + '.json')
        command = [str(diag), '--map', str(case['map']), '--macros', str(case['macros']), '--variant', variant,
                   '--out', str(target)]
        command += ['--seed', str(seed)] if seed is not None else []
        command += ['--threads', str(args.threads)] if args.threads is not None else []
        start = time.monotonic()
        log_path = out / 'raw' / (label + '.log')
        try:
            with open(log_path, 'wb') as log:
                code = subprocess.run(command, stdin=subprocess.DEVNULL, stdout=log, stderr=log,
                                      check=False, timeout=args.timeout).returncode
        except subprocess.TimeoutExpired:
            raise Failure('%s timed out after %.1f seconds; see %s' % (label, args.timeout, log_path)) from None
        seconds = round(time.monotonic() - start, 2)
        need(code == 0, '%s exited with status %d; see %s' % (label, code, out / 'raw' / (label + '.log')))
        need(reg.fingerprint(case) == inputs, 'inputs changed during ' + label)
        print('%s done in %.1f s' % (label, seconds), flush=True)
        data, macros = load_diag(target, variant, names)
        return data, macros, seconds

    native_data, native, _ = launch('native', None, 'native')
    data, results, seconds, replicates = {}, {}, {}, {}
    for variant in variants:
        data[variant], results[variant], seconds[variant] = launch(variant, None, variant)
        replicates[variant] = [launch(variant, s, '%s.seed%d' % (variant, s))[1] for s in seeds]
    base_parameters = data['baseline']['parameters']
    for variant in variants:
        parameters = data[variant]['parameters']
        changed = {k for k in set(parameters) | set(base_parameters)
                   if parameters.get(k) != base_parameters.get(k)}
        need(changed == VARIANTS[variant], '%s changed %s, expected %s' % (variant, changed, VARIANTS[variant]))

    report, report_mismatches = None, None
    if args.native_report:
        report, report_mismatches = native_report_parity(args.native_report, results['baseline'])
    frame = reg.frame_problem(case['map'], reference['map_size']) if reference else None
    if reference:
        size = data['baseline']['map']
        need([size['width'], size['height']] == reference['map_size'], 'reference map_size differs from the map')
    evaluation = evaluate(reference, results, results['baseline']) if reference and not frame else None

    def direct(macros):
        return {n for n, m in macros.items() if m['direct'] and not m.get('error')}

    def invalid(macros):
        return {n for n, m in macros.items() if m.get('error')}

    base = direct(results['baseline'])
    base_replicate_valid = [direct(r) for r in replicates['baseline']]
    base_any = base.intersection(*base_replicate_valid) if seeds else base
    base_invalid = invalid(results['baseline']).union(
        *[invalid(r) for r in replicates['baseline']])
    summaries = {}
    for variant in variants:
        mine = direct(results[variant])
        replicate_valid = [direct(r) for r in replicates[variant]]
        always = mine.intersection(*replicate_valid) if seeds else set()
        invalid_union = invalid(results[variant]).union(
            *[invalid(r) for r in replicates[variant]])
        excluded = base_invalid.union(invalid_union)
        summaries[variant] = {
            'parameters': data[variant]['parameters'], 'changed_parameters': sorted(VARIANTS[variant]),
            'seconds': seconds[variant], 'direct': sorted(mine), 'gains': sorted(mine - base - excluded),
            'losses': sorted(base - mine - excluded), 'retained': sorted(mine & base),
            'still_failed': sorted(set(names) - mine - base),
            'stable_gains': sorted(always - base_any - excluded),
            'stability_status': 'evaluated' if seeds else 'not_evaluated',
            'unstable_across_seeds': sorted(
                mine.union(*replicate_valid) - always - excluded) if seeds else [],
            'invalid_observations': sorted(invalid_union),
            'suspicious': sorted(n for n, m in results[variant].items() if m.get('suspicious_geometry')),
            'errors': sorted(n for n, m in results[variant].items() if m.get('error')),
            'reference': evaluation[variant] if evaluation else None}
    baseline_native_parity = parity(results['baseline'], native,
                                    ('direct', 'inliers', 'rms_map_px', 'note',
                                     'transform_macro_to_map'))
    result = {
        'schema_version': 1, 'tool': 'pcb_localization', 'case_id': args.case_id,
        'scope': 'direct map localization only; not final placement or a production result',
        'inputs': {'fingerprint': inputs['sha256'], 'map_sha256': inputs['map_sha256'],
                   'macro_sha256': inputs['macros'], 'macro_count': len(names),
                   'verified_against_reference': reference is not None},
        'environment': {'opencv_version': native_data['opencv_version'], 'threads': native_data['threads'],
                        'diag_sha256': diag_sha, 'seeds': seeds},
        'parity': {'baseline_vs_native': baseline_native_parity,
                   'native_report': report_mismatches},
        'decision_eligible': not baseline_native_parity,
        'reference_status': None if not args.reference else frame or 'evaluated after estimation',
        'variants': summaries,
        'images': {n: {v: {k: results[v][n].get(k) for k in ('direct', 'inliers', 'note', 'rms_map_px')}
                       for v in variants} for n in names},
        'groups': group_anchors(report, results) if report else None,
    }
    reg.write_new(out / 'results.json', reg.to_json(result))
    reg.write_new(out / 'summary.md', markdown(result))
    print('results: %s' % (out / 'summary.md'))
    return 0


# ---------------------------------------------------------------- inventory of a native report
def inventory_data(path):
    reg.parse_report(path, 'report')                    # strict validation
    data = reg.load_json(path, 'report')
    group_of = {i['name']: i.get('group') for i in data['images']}
    groups = {g.get('id'): g for g in data.get('groups', [])}
    bridges = (data.get('experimental_group_bridging') or {}).get('bridges', [])
    by_name = {i['name']: i for i in data['images']}
    unplaced = {}
    for name, image in sorted(by_name.items()):
        if image['placed']:
            continue
        group = groups.get(group_of[name], {})
        pairs = [p for p in data.get('pairs', []) if name in (p.get('a'), p.get('b'))]
        other = lambda p, me=name: p['b'] if p['a'] == me else p['a']
        cross = [p for p in pairs if group_of.get(other(p)) != group_of[name]]
        closest = max(cross, key=lambda p: (p.get('inliers') or 0, other(p)), default=None)
        unplaced[name] = {
            'direct': image.get('map_localized_directly'), 'map_inliers': image.get('map_inliers'),
            'last_map_note': image.get('map_note'), 'placement_note': image.get('placement_note'),
            'group': group_of[name], 'group_map_note': group.get('map_note'),
            'group_members': [{'name': n, 'direct': by_name[n].get('map_localized_directly'),
                               'map_inliers': by_name[n].get('map_inliers')}
                              for n in group.get('images', []) if n != name],
            'pairs_tested': len(pairs),
            'pair_outcomes': dict(sorted(collections.Counter(
                p.get('reason') or p.get('status') for p in pairs).items())),
            'accepted_partners': sorted(other(p) for p in pairs if p.get('status') == 'accepted'),
            'strongest_cross_group_pair': None if closest is None else {
                'partner': other(closest), 'partner_group': group_of.get(other(closest)),
                'status': closest.get('status'), 'reason': closest.get('reason'),
                'inliers': closest.get('inliers'), 'matches': closest.get('matches')},
            'bridging': [{k: b.get(k) for k in ('group_a', 'group_b', 'accepted', 'reason')} for b in bridges
                         if group_of[name] in (b.get('group_a'), b.get('group_b'))]}
    return {'schema_version': 1, 'source': 'recorded fields of one native report; not a re-run',
            'macro_count': len(by_name), 'placed': sum(i['placed'] for i in by_name.values()),
            'direct': sum(bool(i.get('map_localized_directly')) for i in by_name.values()),
            'unplaced': unplaced}


def inventory(args):
    reg.check_destination(Path(args.out), '--out')
    reg.write_new(Path(args.out), reg.to_json(inventory_data(args.report)))
    return 0


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest='command', required=True)
    one = commands.add_parser('run', allow_abbrev=False, help='benchmark fixed variants on one case')
    one.add_argument('--diag', required=True, help='built pcb-localize-diag executable')
    one.add_argument('--map', required=True)
    one.add_argument('--macros', required=True)
    one.add_argument('--out', required=True, help='new directory outside the repository')
    one.add_argument('--case-id', default='case')
    one.add_argument('--variants', help='comma separated; default: all')
    one.add_argument('--seeds', default='1,2', help='RNG seed replicates of every variant ("" for none)')
    one.add_argument('--timeout', type=float, default=300.0,
                      help='seconds allowed for each diagnostic process (default: 300)')
    one.add_argument('--threads', type=int)
    one.add_argument('--reference')
    one.add_argument('--reference-case')
    one.add_argument('--native-report', help='report.json of pcb-mosaic for the same inputs and default settings')
    two = commands.add_parser('inventory', allow_abbrev=False, help='explain unplaced images of a report')
    two.add_argument('--report', required=True)
    two.add_argument('--out', required=True, help='new JSON file outside the repository')
    args = parser.parse_args(argv)
    if args.command == 'run' and (args.reference is None) != (args.reference_case is None):
        parser.error('--reference and --reference-case must be given together')
    try:
        return run(args) if args.command == 'run' else inventory(args)
    except (Failure, OSError, UnicodeError, KeyError, TypeError) as error:
        print('error: %s: %s' % (type(error).__name__, error), file=sys.stderr)
        return 2


if __name__ == '__main__':
    sys.exit(main())
