#!/usr/bin/env python3
"""Staged direct-localization recovery: offline replay and opt-in live measurement (MM-021). Python 3.9+, stdlib.

  replay  audit a private MM-020 results ZIP and replay ordered fallback strategies on its raw observations
  live    run the same strategies with pcb-localize-diag --route and measure them

Diagnostics only. Replay is not execution: it says nothing about latency or about the random-number state
that a real fallback would have. Routes are decided from observations alone; reference centers are loaded
only after every decision is fixed. Exit codes: 0 completed, 2 error. Keep inputs and outputs private.
"""
import argparse
import hashlib
import io
import itertools
import json
import math
import re
import stat
import statistics
import subprocess
import sys
import tempfile
import time
import zipfile
from pathlib import Path, PurePosixPath

sys.path.insert(0, str(Path(__file__).resolve().parent))
import pcb_localization as loc  # noqa: E402  (raw schema and validity rules)
import pcb_regression as reg  # noqa: E402  (strict JSON, reference schema, order checks)
from pcb_regression import Failure, need  # noqa: E402

FALLBACKS = ('ratio_075', 'map_sift_unlimited')
REQUIRED = ('baseline',) + FALLBACKS
STRATEGIES = {
    'baseline': ('baseline',),
    'ratio_075': ('ratio_075',),
    'map_sift_unlimited': ('map_sift_unlimited',),
    'baseline>ratio': ('baseline', 'ratio_075'),
    'baseline>unlimited': ('baseline', 'map_sift_unlimited'),
    'baseline>ratio>unlimited': ('baseline', 'ratio_075', 'map_sift_unlimited'),
    'baseline>unlimited>ratio': ('baseline', 'map_sift_unlimited', 'ratio_075'),
}
BASE_PARAMETERS = {'macro_sift': 2500, 'map_sift': 6000, 'map_long_side_cap': 3000, 'clahe_clip': 2,
                   'ratio': 0.85, 'model': 'similarity', 'ransac_iterations': 4000, 'ransac_confidence': 0.999,
                   'work_size': 1600}
EXPECTED_CHANGES = {
    'baseline': {}, 'ratio_075': {'ratio': 0.75}, 'map_sift_unlimited': {'map_sift': 0},
    'macro_sift_unlimited': {'macro_sift': 0}, 'clahe_off': {'clahe_clip': 0}, 'clahe_clip4': {'clahe_clip': 4},
    'affine_full': {'model': 'affine'}, 'map_full_res': {'map_long_side_cap': 0},
    'ransac_budget': {'ransac_iterations': 40000, 'ransac_confidence': 0.99999},
}
# Analysis bands. Fixed before the real data were analysed; they flag, they never select or accept.
AGREE_PX = 25.0                 # two variants "agree" on an image if their centers are this close (map px)
SCALE_BAND = (0.8, 1.25)        # scale relative to the case's median baseline scale
FAR_PX = (50.0, 100.0)          # reference distance bands (map px)
MAX_MEMBERS, MAX_MEMBER, MAX_TOTAL = 500, 16 << 20, 96 << 20


def sha256(data):
    return hashlib.sha256(data).hexdigest()


# ---------------------------------------------------------------- audit of the private results
def read_results_zip(path, expected_sha):
    need(re.fullmatch(r'[0-9a-f]{64}', expected_sha or ''), '--results-sha256 must be 64 lowercase hex digits')
    blob = Path(path).read_bytes()
    need(sha256(blob) == expected_sha, 'results ZIP SHA-256 does not match --results-sha256')
    members = {}
    try:
        with zipfile.ZipFile(io.BytesIO(blob)) as archive:
            infos = archive.infolist()
            need(0 < len(infos) <= MAX_MEMBERS, 'unreasonable member count')
            need(sum(i.file_size for i in infos) <= MAX_TOTAL, 'archive expands beyond the size limit')
            for info in infos:
                name = info.filename
                parts = PurePosixPath(name).parts
                need(name == info.orig_filename and '\\' not in name and ':' not in name and parts
                     and not name.startswith('/') and '..' not in parts and '/'.join(parts) == name,
                     'unsafe member path: %r' % name)
                kind = stat.S_IFMT(info.external_attr >> 16)
                need(kind in (0, stat.S_IFREG) and not info.is_dir(), 'member is not a regular file: %r' % name)
                need(not info.flag_bits & 1, 'encrypted member')
                need(info.file_size <= MAX_MEMBER, 'member too large: %r' % name)
                need(name not in members, 'duplicate member: %r' % name)
                members[name] = archive.read(info)
    except (zipfile.BadZipFile, RuntimeError, NotImplementedError, EOFError) as error:
        raise Failure('results ZIP cannot be read (%s)' % error) from None
    need('index.json' in members, 'index.json is missing')
    with tempfile.TemporaryDirectory() as temp:
        index_path = Path(temp) / 'index.json'
        index_path.write_bytes(members['index.json'])
        index = reg.load_json(index_path, 'index.json')
    files = reg.typed(index.get('files'), dict, 'index.json: files')
    actual = set(members) - {'index.json'}
    need(set(files) == actual, 'index.json membership differs (missing %s; unlisted %s)'
         % (sorted(set(files) - actual)[:3], sorted(actual - set(files))[:3]))
    for name, digest in files.items():
        need(digest == sha256(members[name]), 'digest mismatch: ' + name)
    return index, members


def reference_identity(path, expected_sha):
    """Digest check, then names, digests, rows and map size only. Centers are deliberately dropped."""
    need(reg.file_sha256(path) == expected_sha, 'reference SHA-256 does not match the registry value')
    data = reg.load_json(path, 'reference')
    cases = {}
    for case_id in reg.typed(data.get('cases'), dict, 'reference: cases'):
        parsed = reg.parse_reference(path, case_id)
        cases[case_id] = {'map_sha256': parsed['map_sha256'], 'map_size': parsed['map_size'], 'rows': parsed['rows'],
                          'images': {n: e['sha256'] for n, e in parsed['images'].items()}}
    return cases


def observation(item):
    """One image in one variant run: invalid is never a miss, so it is never retried by a fallback."""
    out = {'status': 'miss', 'center': None, 'scale': None, 'inliers': item['inliers']}
    if item.get('error') is not None or item.get('note') == 'error':
        out['status'] = 'invalid'
        return out
    transform = item.get('transform_macro_to_map')
    if item['direct']:
        t = transform
        det = t[0] * t[4] - t[1] * t[3]
        if item['inliers'] < 10 or not abs(det) > 1e-12:     # contradicts the gates of a direct fit
            out['status'] = 'invalid'
            return out
        out.update(status='hit', center=loc.center(item), scale=math.sqrt(abs(det)))
    elif transform is not None:
        out['status'] = 'invalid'
    return out


def check_attempts(item, what):
    attempts = reg.typed(item.get('attempts'), list, what + ': attempts')
    for attempt in attempts:
        need(isinstance(attempt, dict) and isinstance(attempt.get('gate'), str)
             and isinstance(attempt.get('fit_ok'), bool), what + ': malformed attempt')
    winner = item.get('winner')
    if item['direct']:
        need(type(winner) is int and 0 <= winner < len(attempts) and attempts[winner]['gate'] == 'passed'
             and attempts[winner].get('inliers') == item['inliers']
             and attempts[winner].get('transform_macro_to_map') == item['transform_macro_to_map']
             and item['inliers'] == max(a['inliers'] for a in attempts if a['gate'] == 'passed'),
             what + ': direct result does not follow from its attempts')
    else:
        need(winner is None and not any(a['gate'] == 'passed' for a in attempts),
             what + ': a passing attempt exists for a non-direct image')


def audit_case(case_id, members, identity, temp):
    def load(name):
        need(name in members, 'missing raw file: ' + name)
        path = temp / sha256(name.encode())
        path.write_bytes(members[name])
        return path

    results = reg.load_json(load(case_id + '/results.json'), case_id + ' results')
    need(results.get('tool') == 'pcb_localization' and results.get('schema_version') == 1, 'unknown results schema')
    need(results.get('case_id') == case_id, case_id + ': case identity mismatch')
    inputs = reg.typed(results.get('inputs'), dict, 'inputs')
    names = sorted(identity['images'])
    need(inputs.get('verified_against_reference') is True, case_id + ': inputs were not verified at run time')
    need(inputs.get('map_sha256') == identity['map_sha256'], case_id + ': map digest differs from the reference')
    need(inputs.get('macro_sha256') == identity['images'], case_id + ': image digests differ from the reference')
    environment = reg.typed(results.get('environment'), dict, 'environment')
    seeds = environment.get('seeds')
    need(isinstance(seeds, list) and seeds and all(type(s) is int and s >= 0 for s in seeds)
         and len(set(seeds)) == len(seeds), case_id + ': seeds are missing or invalid')
    runs = ['main'] + ['seed%d' % s for s in seeds]

    variants = sorted({m.group(1) for n in members for m in [re.fullmatch(
        re.escape(case_id) + r'/raw/([a-z0-9_]+)(?:\.seed\d+)?\.json', n)] if m and m.group(1) != 'native'})
    need(set(REQUIRED) <= set(variants), case_id + ': a required variant is missing')
    need(set(variants) <= set(EXPECTED_CHANGES), case_id + ': unknown variant')
    expected_files = {'native.json'} | {'%s%s.json' % (v, '' if r == 'main' else '.' + r)
                                        for v in variants for r in runs}
    present = {n.split('/raw/', 1)[1] for n in members if n.startswith(case_id + '/raw/')}
    need(present == expected_files, case_id + ': raw files do not match the declared variants and seeds')

    raw, dimensions = {}, None
    for variant in variants:
        for run in runs:
            what = '%s %s %s' % (case_id, variant, run)
            label = variant + ('' if run == 'main' else '.' + run)
            data, macros = loc.load_diag(load('%s/raw/%s.json' % (case_id, label)), variant, names)
            need(data.get('parameters') == dict(BASE_PARAMETERS, **EXPECTED_CHANGES[variant]),
                 what + ': unexpected parameters')
            need(data.get('seed') == (None if run == 'main' else int(run[4:])), what + ': seed mismatch')
            need(data.get('opencv_version') == environment.get('opencv_version')
                 and data.get('threads') == environment.get('threads'), what + ': environment mismatch')
            need([data['map'].get('width'), data['map'].get('height')] == identity['map_size'],
                 what + ': map size differs from the reference')
            size = {n: (m.get('width'), m.get('height')) for n, m in macros.items()}
            dimensions = dimensions or size
            need(size == dimensions, what + ': image dimensions differ between runs')
            for name, item in macros.items():
                check_attempts(item, what + ' ' + name)
            raw[variant, run] = (data, macros)

    _, native = loc.load_diag(load(case_id + '/raw/native.json'), 'native', names)
    baseline = raw['baseline', 'main'][1]
    mismatches = loc.parity(baseline, native, ('direct', 'inliers', 'rms_map_px', 'note'))
    mismatches += [{'name': n, 'field': 'transform_macro_to_map'} for n in names if native[n]['direct']
                   and native[n].get('transform_macro_to_map') != baseline[n].get('transform_macro_to_map')]
    declared = results.get('parity', {}).get('baseline_vs_native')
    eligible = not mismatches and declared == [] and results.get('decision_eligible') is True
    for variant in variants:                                # raw data must reproduce the recorded counts
        recorded = results['variants'][variant]['direct']
        mine = sorted(n for n, m in raw[variant, 'main'][1].items() if m['direct'] and not m.get('error'))
        need(mine == recorded, '%s: %s direct set differs between raw data and results.json' % (case_id, variant))
    return {'names': names, 'runs': runs, 'variants': variants, 'raw': raw, 'eligible': eligible,
            'parity_mismatches': len(mismatches), 'rows': identity['rows'],
            'environment': {k: environment.get(k) for k in ('opencv_version', 'threads', 'diag_sha256', 'seeds')}}


# ---------------------------------------------------------------- decisions (no reference here)
def decide(route, observed):
    """observed: {variant: observation}. First valid success wins; invalid ends the route as excluded."""
    for stage in route:
        item = observed[stage]
        if item['status'] == 'invalid':
            return {'status': 'excluded', 'stage': stage, 'center': None, 'scale': None, 'attempted': []}
        if item['status'] == 'hit':
            return {'status': 'hit', 'stage': stage, 'center': item['center'], 'scale': item['scale'],
                    'attempted': list(route[:route.index(stage) + 1])}
    return {'status': 'miss', 'stage': None, 'center': None, 'scale': None, 'attempted': list(route)}


def replay_decisions(case):
    observed = {(v, r): {n: observation(m) for n, m in case['raw'][v, r][1].items()} for v, r in case['raw']}
    decisions = {s: {r: {n: decide(route, {v: observed[v, r][n] for v in route}) for n in case['names']}
                     for r in case['runs']} for s, route in STRATEGIES.items()}
    return observed, decisions


# ---------------------------------------------------------------- metrics
def stats(values):
    values = sorted(values)
    if not values:
        return {'n': 0, 'median': None, 'p95': None, 'max': None}
    return {'n': len(values), 'median': round(statistics.median(values), 3),
            'p95': round(values[max(0, math.ceil(0.95 * len(values)) - 1)], 3),   # nearest rank
            'max': round(values[-1], 3)}


def gap(a, b):
    return math.hypot(a[0] - b[0], a[1] - b[1])


def strategy_metrics(name, decisions, runs, names, rows, truth, median_scale):
    mine, base = decisions[name], decisions['baseline']
    hits = {r: {n for n in names if mine[r][n]['status'] == 'hit'} for r in runs}
    base_hits = {r: {n for n in names if base[r][n]['status'] == 'hit'} for r in runs}
    excluded = {n for n in names for r in runs
                if 'excluded' in (mine[r][n]['status'], base[r][n]['status'])}
    ok = set(names) - excluded
    main, main_base = hits['main'] & ok, base_hits['main'] & ok
    always = set.intersection(*hits.values()) & ok
    ever = set.union(*hits.values()) & ok
    gains = main - main_base
    stable = always - set.union(*base_hits.values())
    switches = sorted(n for n in ok if len({mine[r][n]['stage'] for r in runs}) > 1)
    drift = [max(gap(a, b) for a, b in itertools.combinations(points, 2))
             for points in ([mine[r][n]['center'] for r in runs if mine[r][n]['status'] == 'hit'] for n in ok)
             if len(points) > 1]
    shared = main & main_base
    centers = {n: mine['main'][n]['center'] for n in main}
    outliers = sorted(n for n in main if median_scale and not
                      SCALE_BAND[0] <= mine['main'][n]['scale'] / median_scale <= SCALE_BAND[1])

    def order(run):
        points = {n: mine[run][n]['center'] for n in hits[run] & ok}
        return {key: {k: v for k, v in reg.order_check(pairs, points, reg.axis_of(key)).items()
                      if k in ('evaluated', 'total_pairs', 'violation_count', 'ties')}
                for key, pairs in reg.order_pairs(rows).items()}

    out = {
        'route': list(STRATEGIES[name]), 'images': len(names),
        'hits_by_run': {r: len(hits[r] & ok) for r in runs},
        'hits': sorted(main), 'hit_in_all_runs': len(always), 'hit_in_any_run': len(ever),
        'unstable': sorted(ever - always),
        'gains': sorted(gains), 'losses': sorted(main_base - main), 'stable_gains': sorted(stable),
        'retained_baseline': len(shared), 'baseline_hits': len(main_base),
        'losses_by_run': {r: len((base_hits[r] - hits[r]) & ok) for r in runs},
        'remaining_misses': sorted(ok - main), 'excluded': sorted(excluded),
        'route_switches': switches,
        'attempts_by_stage_main': {s: sum(s in mine['main'][n]['attempted'] for n in names)
                                   for s in STRATEGIES[name]},
        'displacement_from_baseline': stats(gap(centers[n], base['main'][n]['center']) for n in shared),
        'cross_run_drift': dict(stats(drift), over_agree_px=sum(d > AGREE_PX for d in drift)),
        'scale_outliers': outliers, 'scale_outlier_gains': sorted(set(outliers) & gains),
        'order': {r: order(r) for r in runs},
        'reference': None,
    }
    if truth is not None:
        distances = {n: gap(centers[n], truth[n]) for n in main}
        out['reference'] = {
            'all': stats(distances.values()), 'gains': stats(distances[n] for n in gains),
            'over_px': {'%g' % limit: sorted(n for n in distances if distances[n] > limit) for limit in FAR_PX},
            'by_run': {r: stats(gap(mine[r][n]['center'], truth[n]) for n in hits[r] & ok) for r in runs},
            'distance': {n: round(d, 3) for n, d in sorted(distances.items())}}
    return out


def overlaps(decisions, runs, names, truth):
    """What the two fallbacks add to the baseline, image by image (main run; stable = every run)."""
    def status(strategy, run, name):
        return decisions[strategy][run][name]['status']
    valid = [n for n in names if not any(status(s, r, n) == 'excluded' for s in REQUIRED for r in runs)]
    missed = [n for n in valid if status('baseline', 'main', n) != 'hit']
    sets = {f: {n for n in missed if status(f, 'main', n) == 'hit'} for f in FALLBACKS}
    a, b = (sets[f] for f in FALLBACKS)
    never = [n for n in valid if all(status('baseline', r, n) != 'hit' for r in runs)]
    sa, sb = ({n for n in never if all(status(f, r, n) == 'hit' for r in runs)} for f in FALLBACKS)

    agreement = {}
    for name in sorted(a & b):
        first, second = (decisions[f]['main'][name]['center'] for f in FALLBACKS)
        entry = {'gap_px': round(gap(first, second), 3), 'agree': gap(first, second) <= AGREE_PX}
        if truth is not None:
            entry['reference_px'] = {f: round(gap(c, truth[name]), 3) for f, c in zip(FALLBACKS, (first, second))}
        agreement[name] = entry
    return {'baseline_misses': len(missed),
            'main': {'both': sorted(a & b), 'ratio_only': sorted(a - b), 'unlimited_only': sorted(b - a),
                     'neither': sorted(set(missed) - a - b)},
            'stable': {'both': sorted(sa & sb), 'ratio_only': sorted(sa - sb), 'unlimited_only': sorted(sb - sa)},
            'agreement_of_shared_gains': agreement}


def why_missed(case, decisions, names_missed, truth):
    """Evidence from every raw attempt of the three route variants, plus other variants as a clue only."""
    out = {}
    for name in names_missed:
        attempts = [a for v in REQUIRED for r in case['runs'] for a in case['raw'][v, r][1][name]['attempts']]
        plausible = [a for a in attempts if a.get('fit_ok') and 0.003 <= (a.get('scale_map_px_per_macro_px') or 0) <= 3]
        gates = {}
        for a in attempts:
            gates[a['gate']] = gates.get(a['gate'], 0) + 1
        entry = {'attempts': len(attempts), 'first_failed_gate_counts': dict(sorted(gates.items())),
                 'collapsed_fits': sum(1 for a in attempts if a.get('fit_ok') and
                                       (a.get('scale_map_px_per_macro_px') or 0) < 0.003),
                 'max_ratio_survivors': max((a.get('ratio_survivors') or 0 for a in attempts), default=0),
                 'max_inliers_plausible_scale': max((a['inliers'] for a in plausible), default=0),
                 'other_variants_hitting': sorted({v for v in case['variants'] if v not in REQUIRED
                                                   for r in case['runs']
                                                   if case['raw'][v, r][1][name]['direct']}),
                 'route_variant_hit_in_some_seed': sorted(
                     v for v in REQUIRED if any(decisions[v][r][name]['status'] == 'hit' for r in case['runs']))}
        if truth is not None:
            near = [(gap(a['center_map_px'], truth[name]), a) for a in plausible
                    if a['gate'] != 'passed' and a.get('center_map_px', [None])[0] is not None]
            best = min(near, key=lambda pair: pair[0], default=None)
            entry['closest_rejected_fit'] = best and {
                'px': round(best[0], 3), 'gate': best[1]['gate'], 'also_failed': best[1].get('also_failed'),
                'inliers': best[1]['inliers'], 'inlier_ratio': best[1].get('inlier_ratio'),
                'spread': best[1].get('spread')}
            gates = {}
            for d, a in near:
                if d <= FAR_PX[0]:
                    gates[a['gate']] = gates.get(a['gate'], 0) + 1
            entry['rejected_within_%g_px_by_gate' % FAR_PX[0]] = dict(sorted(gates.items()))
        out[name] = entry
    return out


def batch_cost(case, decisions):
    """Times recorded by the standalone batch runs, and an additive projection for routes. NOT staged timing."""
    times = {v: {r: (case['raw'][v, r][0]['map'].get('time_ms'),
                     {n: m.get('time_ms') for n, m in case['raw'][v, r][1].items()}) for r in case['runs']}
             for v in REQUIRED}
    if any(t is None or None in per.values() for v in times.values() for t, per in v.values()):
        return None

    def total(strategy, run):
        route = STRATEGIES[strategy]
        maps = {'unlimited' if s == 'map_sift_unlimited' else 'capped': times[s][run][0] for s in route
                if any(s in decisions[strategy][run][n]['attempted'] for n in case['names'])}
        return sum(maps.values()) + sum(times[s][run][1][n] for n in case['names']
                                        for s in decisions[strategy][run][n]['attempted'])

    return {s: {'seconds_median_of_runs': round(statistics.median(total(s, r) for r in case['runs']) / 1000, 2),
                'kind': 'measured standalone batch times' if len(STRATEGIES[s]) == 1
                else 'additive projection, not measured'} for s in STRATEGIES}


def pooled(cases):
    out = {}
    for strategy in STRATEGIES:
        parts = [c['strategies'][strategy] for c in cases.values()]
        entry = {k: sum(len(p[k]) if isinstance(p[k], list) else p[k] for p in parts)
                 for k in ('images', 'hits', 'hit_in_all_runs', 'gains', 'stable_gains', 'losses', 'retained_baseline',
                           'remaining_misses', 'excluded', 'route_switches', 'unstable', 'scale_outliers',
                           'scale_outlier_gains')}
        entry['order_violations_main'] = {
            key: [sum(p['order']['main'][key]['violation_count'] for p in parts),
                  sum(p['order']['main'][key]['evaluated'] for p in parts)] for key in parts[0]['order']['main']}
        entry['attempts_main'] = sum(sum(p['attempts_by_stage_main'].values()) for p in parts)
        if all(p['reference'] for p in parts):
            entry['reference'] = stats(d for p in parts for d in p['reference']['distance'].values())
            entry['reference_gains'] = stats(p['reference']['distance'][n] for p in parts for n in p['gains'])
            entry['reference_over_px'] = {limit: sum(len(p['reference']['over_px'][limit]) for p in parts)
                                          for limit in parts[0]['reference']['over_px']}
        out[strategy] = entry
    return out


# ---------------------------------------------------------------- report
def markdown(result):
    live = result['mode'] == 'live'
    lines = ['# Staged recovery: %s' % ('live diagnostic run' if live else 'offline replay'), '',
             'PRIVATE. Direct localization only: not placement, coverage or seam quality.',
             ('Routes were executed by the diagnostic tool.' if live else
              'Routes are replayed from standalone runs: not executed, no staged latency or RNG behaviour.'),
             'Reference centers are approximate and derived earlier; distances are aids, not ground truth.']
    blocks = list(result['cases'].items()) + ([('pooled', None)] if len(result['cases']) > 1 else [])
    for case_id, case in blocks:
        source = result['pooled'] if case is None else case['strategies']
        lines += ['', '## ' + case_id, '',
                  '| strategy | hits/images | all runs | gains | stable | losses | switches | scale outliers | '
                  'ref median / p95 / max (n) | >50 px | order violations/checks |', '|---' * 11 + '|']
        for strategy, m in source.items():
            count = lambda k: m[k] if isinstance(m[k], int) else len(m[k])
            ref = m.get('reference')
            if case is not None and ref:
                over, ref = len(ref['over_px']['50']), ref['all']
                violations = sum(v['violation_count'] for v in m['order']['main'].values())
                checked = sum(v['evaluated'] for v in m['order']['main'].values())
            elif case is None:
                over = m.get('reference_over_px', {}).get('50', 'N/A')
                violations = sum(v[0] for v in m['order_violations_main'].values())
                checked = sum(v[1] for v in m['order_violations_main'].values())
            else:
                over = 'N/A'
                violations = sum(v['violation_count'] for v in m['order']['main'].values())
                checked = sum(v['evaluated'] for v in m['order']['main'].values())
            lines.append('| %s | %d/%d | %d | %d | %d | %d | %d | %d | %s | %s | %d/%d |' % (
                strategy, count('hits'), count('images'), count('hit_in_all_runs'), count('gains'),
                count('stable_gains'), count('losses'), count('route_switches'), count('scale_outliers'),
                'N/A' if not ref or not ref['n'] else '%s / %s / %s (%d)' % (
                    ref['median'], ref['p95'], ref['max'], ref['n']), over, violations, checked))
        if case is None:
            continue
        lines += ['', '| strategy | retained/baseline hits | losses per run | unstable | misses | excluded | '
                  'attempts | shift vs baseline px median / max (n) | cross-run drift px max (n, >25) |',
                  '|---' * 9 + '|']
        for strategy, m in source.items():
            shift, drift = m['displacement_from_baseline'], m['cross_run_drift']
            lines.append('| %s | %d/%d | %s | %d | %d | %d | %d | %s / %s (%d) | %s (%d, %d) |' % (
                strategy, m['retained_baseline'], m['baseline_hits'],
                ','.join(str(v) for v in m['losses_by_run'].values()), len(m['unstable']),
                len(m['remaining_misses']), len(m['excluded']), sum(m['attempts_by_stage_main'].values()),
                shift['median'], shift['max'], shift['n'], drift['max'], drift['n'], drift['over_agree_px']))
        if case.get('overlap'):
            o = case['overlap']
            lines += ['', 'Baseline misses %d. Fallbacks, main run: both %d, ratio only %d, unlimited only %d, '
                      'neither %d. Stable: both %d, ratio only %d, unlimited only %d. Shared gains agreeing within '
                      '%g px: %d of %d.' % ((o['baseline_misses'],) + tuple(len(v) for v in o['main'].values())
                                            + tuple(len(v) for v in o['stable'].values())
                                            + (AGREE_PX, sum(e['agree'] for e in o['agreement_of_shared_gains'].values()),
                                               len(o['agreement_of_shared_gains'])))]
        if case.get('cost'):
            lines += ['', '| strategy | seconds | how obtained |', '|---|---|---|']
            lines += ['| %s | %s | %s |' % (s, c['seconds_median_of_runs'], c['kind']) for s, c in case['cost'].items()]
        if case.get('missed'):
            lines += ['', 'Missed by every strategy (main run):', '',
                      '| image | max ratio survivors | max inliers (plausible scale) | collapsed fits | '
                      'closest rejected fit: px, inliers, gate | hit in a seed | other variants |', '|---' * 7 + '|']
            lines += ['| %s | %d | %d | %d/%d | %s | %s | %s |' % (
                n, e['max_ratio_survivors'], e['max_inliers_plausible_scale'], e['collapsed_fits'], e['attempts'],
                '%s, %d, %s' % tuple(e['closest_rejected_fit'][k] for k in ('px', 'inliers', 'gate'))
                if e.get('closest_rejected_fit') else 'N/A', ', '.join(e['route_variant_hit_in_some_seed']) or 'none',
                ', '.join(e['other_variants_hitting']) or 'none') for n, e in case['missed'].items()]
    return '\n'.join(lines) + '\n'


def write_outputs(out, result, stem):
    reg.write_new(out / (stem + '.json'), reg.to_json(result))
    reg.write_new(out / (stem + '.md'), markdown(result))


def median_scale(observed, names):
    scales = [observed['baseline', 'main'][n]['scale'] for n in names
              if observed['baseline', 'main'][n]['status'] == 'hit']
    return statistics.median(scales) if scales else None


def registry_reference_sha():
    registry = reg.load_json(reg.REPO / 'docs' / 'fixtures' / 'sources.json', 'fixture registry')
    return registry['sources']['pcb-layout-reference-v1']['sha256']


def replay(args):
    out = Path(args.out).resolve()
    reg.check_destination(Path(args.out), '--out')
    expected = args.reference_sha256 or registry_reference_sha()
    index, members = read_results_zip(args.results, args.results_sha256)
    identity = reference_identity(args.reference, expected)
    need(index.get('reference_sha256') == expected, 'results were produced with another reference')
    case_ids = sorted({n.split('/', 1)[0] for n in members if n.endswith('/results.json')})
    need(case_ids and set(case_ids) <= set(identity), 'unknown or missing case directories')

    cases, frozen = {}, {}
    with tempfile.TemporaryDirectory() as temp:
        for case_id in case_ids:
            case = audit_case(case_id, members, identity[case_id], Path(temp))
            cases[case_id] = case
            if case['eligible']:
                frozen[case_id] = replay_decisions(case)
    need(frozen, 'no case is eligible (native parity failed)')
    decisions_sha = sha256(json.dumps({c: d for c, (_, d) in frozen.items()}, sort_keys=True).encode())

    report = {}
    for case_id, (observed, decisions) in frozen.items():     # reference centers are read only from here on
        case = cases[case_id]
        parsed = reg.parse_reference(args.reference, case_id)
        truth = {n: e['center'] for n, e in parsed['images'].items()}
        scale = median_scale(observed, case['names'])
        strategies = {s: strategy_metrics(s, decisions, case['runs'], case['names'], case['rows'], truth, scale)
                      for s in STRATEGIES}
        missed = sorted(set.intersection(*[set(strategies[s]['remaining_misses']) for s in STRATEGIES]))
        report[case_id] = {'environment': case['environment'], 'runs': case['runs'], 'strategies': strategies,
                           'overlap': overlaps(decisions, case['runs'], case['names'], truth),
                           'missed': why_missed(case, decisions, missed, truth),
                           'cost': batch_cost(case, decisions)}
    result = {'schema_version': 1, 'tool': 'pcb_staged_recovery', 'mode': 'replay',
              'bands': {'agree_px': AGREE_PX, 'scale_band': SCALE_BAND, 'reference_px': FAR_PX},
              'audit': {'members': len(members), 'digests_verified': len(index['files']),
                        'reference_cases_without_results': sorted(set(identity) - set(case_ids)),
                        'ineligible_cases': {c: cases[c]['parity_mismatches'] for c in cases if c not in frozen},
                        'image_bytes_rechecked': False},
              'decisions_sha256': decisions_sha, 'cases': report, 'pooled': pooled(report)}
    out.mkdir(parents=True)
    write_outputs(out, result, 'replay')
    print('replayed %d case(s); private results: %s' % (len(report), out / 'replay.md'))
    return 0


# ---------------------------------------------------------------- live
def load_staged(path, route, names, seed):
    data = reg.load_json(path, 'staged output')
    need(data.get('tool') == 'pcb-localize-diag' and data.get('mode') == 'staged'
         and data.get('schema_version') == 1, 'unknown staged output')
    need(data.get('route') == list(route) and data.get('seed') == seed, 'staged output is for another run')
    macros = {m['name']: m for m in reg.typed(data.get('macros'), list, 'staged macros')}
    need(set(macros) == set(names) and len(macros) == len(data['macros']), 'staged image set differs')
    return data, macros


def live_decision(item, route):
    tried = [s['variant'] for s in item['stages']]
    need(tried == list(route[:len(tried)]) and all(not s['direct'] for s in item['stages'][:-1]),
         'staged run violated the stage order')
    if item.get('error') is not None:
        return {'status': 'excluded', 'stage': None, 'center': None, 'scale': None, 'attempted': tried}
    found = observation(item)
    need(found['status'] != 'invalid', 'staged result is inconsistent')
    hit = found['status'] == 'hit'
    need(hit or tried == list(route), 'staged run stopped before the route ended')
    return {'status': 'hit' if hit else 'miss', 'stage': item['winner_variant'] if hit else None,
            'center': found['center'], 'scale': found['scale'], 'attempted': tried}


def live(args):
    out = Path(args.out).resolve()
    reg.check_destination(Path(args.out), '--out')
    diag = Path(args.diag).resolve()
    need(diag.is_file(), 'diagnostic executable not found')
    paths = {'map': Path(args.map).resolve(), 'macros': Path(args.macros).resolve()}
    need(paths['map'].is_file() and paths['macros'].is_dir(), '--map must be a file and --macros a directory')
    need(not reg.inside(out, paths['macros']), '--out must not be inside the macro directory')
    try:
        seeds = [int(s) for s in args.seeds.split(',') if s != '']
    except ValueError:
        raise Failure('--seeds must be integers') from None
    need(len(set(seeds)) == len(seeds) and all(s >= 0 for s in seeds), '--seeds must be distinct and >= 0')
    inputs = reg.fingerprint(paths)
    names = sorted(inputs['macros'])
    identity = None
    if args.reference:
        expected = args.reference_sha256 or registry_reference_sha()
        cases = reference_identity(args.reference, expected)
        need(args.reference_case in cases, 'unknown reference case')
        identity = cases[args.reference_case]
        need(identity['map_sha256'] == inputs['map_sha256'] and identity['images'] == inputs['macros'],
             'map or image digests differ from the reference; not running')
    binary = reg.file_sha256(diag)
    out.mkdir(parents=True)
    (out / 'raw').mkdir()

    runs = ['main'] + ['seed%d' % s for s in seeds]
    data, decisions = {}, {s: {} for s in STRATEGIES}
    for run, seed in zip(runs, [None] + seeds):               # interleaved so that drift hits all strategies
        for strategy, route in STRATEGIES.items():
            label = '%s.%s' % (strategy.replace('>', '-'), run)
            target = out / 'raw' / (label + '.json')
            command = [str(diag), '--map', str(paths['map']), '--macros', str(paths['macros']),
                       '--route', ','.join(route), '--threads', '1', '--out', str(target)]
            command += ['--seed', str(seed)] if seed is not None else []
            start = time.monotonic()
            with open(out / 'raw' / (label + '.log'), 'wb') as log:
                try:
                    code = subprocess.run(command, stdin=subprocess.DEVNULL, stdout=log, stderr=log, check=False,
                                          timeout=args.timeout).returncode
                except subprocess.TimeoutExpired:
                    raise Failure(label + ' timed out') from None
            seconds = time.monotonic() - start
            need(code == 0, '%s exited with status %d' % (label, code))
            output, macros = load_staged(target, route, names, seed)
            data[strategy, run] = (output, seconds)
            decisions[strategy][run] = {n: live_decision(macros[n], route) for n in names}
            print('%s %.1f s' % (label, seconds), flush=True)
    need(reg.fingerprint(paths) == inputs and reg.file_sha256(diag) == binary, 'inputs or binary changed')

    truth = None
    if identity:                                              # decisions are complete at this point
        first = data['baseline', 'main'][0]['map']
        need([first['width'], first['height']] == identity['map_size'], 'reference map size differs')
        if not reg.frame_problem(paths['map'], identity['map_size']):
            truth = {n: e['center'] for n, e in
                     reg.parse_reference(args.reference, args.reference_case)['images'].items()}
    rows = identity['rows'] if identity else [names]
    scales = [d['scale'] for d in decisions['baseline']['main'].values() if d['status'] == 'hit']
    scale = statistics.median(scales) if scales else None
    strategies = {s: strategy_metrics(s, decisions, runs, names, rows, truth, scale) for s in STRATEGIES}
    if not identity:
        for metrics in strategies.values():
            metrics['order'] = {r: {} for r in runs}

    timing, reconcile = {}, {}
    for strategy, route in STRATEGIES.items():
        walls = [data[strategy, r][1] for r in runs]
        rss = [data[strategy, r][0].get('peak_rss_kb') for r in runs]
        timing[strategy] = {
            'seconds_median_of_runs': round(statistics.median(walls), 2), 'seconds_by_run': [round(w, 2) for w in walls],
            'peak_rss_mb_max': round(max(rss) / 1024, 1) if None not in rss else None,
            'kind': 'measured end to end, one process, one thread, including map preparation'}
        mismatch = []
        for run in runs:
            for n in names:
                predicted = decide(route, {v: dict(decisions[v][run][n],
                                                   status={'excluded': 'invalid'}.get(decisions[v][run][n]['status'],
                                                                                      decisions[v][run][n]['status']))
                                           for v in route})
                actual = decisions[strategy][run][n]
                moved = (actual['center'] is not None and predicted['center'] is not None
                         and gap(actual['center'], predicted['center']) > 1e-6)
                if (predicted['status'], predicted['stage']) != (actual['status'], actual['stage']) or moved:
                    mismatch.append({'run': run, 'name': n, 'replay': [predicted['status'], predicted['stage']],
                                     'live': [actual['status'], actual['stage']], 'center_moved': moved})
        reconcile[strategy] = mismatch
    case = {'runs': runs, 'strategies': strategies, 'cost': timing,
            'overlap': overlaps(decisions, runs, names, truth)}
    result = {'schema_version': 1, 'tool': 'pcb_staged_recovery', 'mode': 'live',
              'inputs': {'fingerprint': inputs['sha256'], 'diag_sha256': binary,
                         'verified_against_reference': identity is not None},
              'live_vs_replay_of_live_controls': reconcile, 'cases': {args.case_id: case}}
    result['pooled'] = {}
    write_outputs(out, result, 'live')
    print('private results: %s' % (out / 'live.md'))
    return 0


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest='command', required=True)
    one = commands.add_parser('replay', allow_abbrev=False, help='audit private results and replay strategies')
    one.add_argument('--results', required=True, help='private MM-020 results ZIP')
    one.add_argument('--results-sha256', required=True)
    one.add_argument('--reference', required=True)
    two = commands.add_parser('live', allow_abbrev=False, help='execute and time the strategies')
    two.add_argument('--diag', required=True)
    two.add_argument('--map', required=True)
    two.add_argument('--macros', required=True)
    two.add_argument('--case-id', default='case')
    two.add_argument('--seeds', default='1,2')
    two.add_argument('--timeout', type=float, default=900.0)
    two.add_argument('--reference')
    two.add_argument('--reference-case')
    for sub in (one, two):
        sub.add_argument('--reference-sha256', help='default: the value in docs/fixtures/sources.json')
        sub.add_argument('--out', required=True, help='new private directory outside the repository')
    args = parser.parse_args(argv)
    if args.command == 'live' and (args.reference is None) != (args.reference_case is None):
        parser.error('--reference and --reference-case must be given together')
    try:
        return replay(args) if args.command == 'replay' else live(args)
    except (Failure, OSError, UnicodeError, KeyError, TypeError, ValueError, IndexError) as error:
        print('error: %s: %s' % (type(error).__name__, error), file=sys.stderr)
        return 2


if __name__ == '__main__':
    sys.exit(main())
