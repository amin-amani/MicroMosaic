#!/usr/bin/env python3
"""Private offline batch driver for the real-photo benchmark (MM-020-B); see START-HERE.md.

Verifies the fixture identity (map, every macro image, name sets) against the private
reference BEFORE anything runs, then drives scripts/pcb_localization.py run for both
cases (main run + seed replicates), checks raw completeness, and packs only
summary.md / results.json / raw/*.json / matrix.csv / index.json into one ZIP.
Logs, images and absolute paths never enter the archive. Diagnostics only.
"""
import argparse
import csv
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import zipfile

import pcb_localization as loc
import pcb_regression as reg

CASES = {'macro-sample2': 16, 'macro-sample1': 39}
ALLOWED_SUFFIXES = {'.md', '.json', '.csv'}


def sources():
    return reg.load_json(reg.REPO / 'docs/fixtures/sources.json', 'sources')['sources']


def verify(root, overview, reference):
    src = sources()
    digest = reg.file_sha256(reference)
    reg.need(digest == src['pcb-layout-reference-v1']['sha256'], 'unexpected reference digest')
    fingerprints = {}
    for name, count in CASES.items():
        expected = reg.parse_reference(reference, name)
        inputs = reg.fingerprint({'map': overview, 'macros': root / name})
        reg.need(inputs['map_sha256'] == expected['map_sha256'], 'wrong map')
        hashes = {n: v['sha256'] for n, v in expected['images'].items()}
        reg.need(len(hashes) == count and inputs['macros'] == hashes, name + ': image set or SHA-256 mismatch')
        fingerprints[name] = inputs['sha256']
    return digest, fingerprints


def verify_archive(archive):
    """Optional provenance check of the fixture archive itself (sources.json)."""
    entry = sources()['pcb-fixtures-v1']
    reg.need(archive.is_file(), 'archive not found: %s' % archive)
    reg.need(archive.stat().st_size == entry['bytes'], 'archive size differs from sources.json')
    if entry.get('full_sha256'):
        reg.need(reg.file_sha256(archive) == entry['full_sha256'], 'archive SHA-256 mismatch')
    else:
        with open(archive, 'rb') as stream:
            prefix = stream.read(4096)
        reg.need(hashlib.sha256(prefix).hexdigest() == entry['prefix_4096_sha256'],
                 'archive prefix SHA-256 mismatch')


def build(folder, opencv):
    command = ['cmake', '-S', str(reg.REPO / 'tools/localization_diag'), '-B', str(folder),
               '-DCMAKE_BUILD_TYPE=Release']
    if opencv:
        command.append('-DOpenCV_DIR=' + str(opencv.resolve()))
    subprocess.run(command, check=True)
    subprocess.run(['cmake', '--build', str(folder), '--config', 'Release'], check=True)
    for parent in (folder / 'Release', folder):
        for suffix in ('.exe', ''):
            exe = parent / ('pcb-localize-diag' + suffix)
            if exe.is_file():
                return exe
    raise reg.Failure('diagnostic binary not found')


def rows(name, result):
    variants = result['variants']
    reg.need(set(variants) == set(loc.VARIANTS), 'incomplete variants')
    for key, v in variants.items():
        invalid = set(v['invalid_observations']) | set(variants['baseline']['invalid_observations'])
        yield [name, key, result['decision_eligible'], len(invalid), len(v['direct']),
               len(v['gains']), len(v['losses']), len(v['stable_gains']),
               len(v['suspicious']), len(v['errors']), len(v['still_failed'])]


def run(args):
    root, overview, ref = (p.resolve() for p in (args.root, args.map, args.reference))
    out = args.out.resolve()
    archive = Path(str(out) + '.zip')
    for path in (out, archive):
        reg.check_destination(path, 'output')
        reg.need(not reg.inside(path, root), 'output must be outside fixture root')
    if args.archive:
        verify_archive(args.archive.resolve())
    digest, fingerprints = verify(root, overview, ref)
    seeds = [s for s in args.seeds.split(',') if s != '']
    expected_raw = 1 + len(loc.VARIANTS) * (1 + len(seeds))
    out.mkdir(parents=True)
    diag = args.diag.resolve() if args.diag else build(out / 'build', args.opencv_dir)
    binary_hash = reg.file_sha256(diag)
    matrix, files = [], []
    for name, fingerprint in fingerprints.items():
        case = out / name
        subprocess.run([sys.executable, str(reg.REPO / 'scripts/pcb_localization.py'), 'run',
                        '--diag', str(diag), '--case-id', name, '--map', str(overview),
                        '--macros', str(root / name), '--reference', str(ref), '--reference-case', name,
                        '--threads', '1', '--seeds', args.seeds, '--timeout', str(args.timeout),
                        '--out', str(case)], check=True)
        result = reg.load_json(case / 'results.json', name)
        reg.need(result['inputs']['fingerprint'] == fingerprint and result['environment']['diag_sha256'] == binary_hash,
                 'input or diagnostic changed')
        matrix.extend(rows(name, result))
        raw = sorted((case / 'raw').glob('*.json'))
        reg.need(len(raw) == expected_raw,
                 '%s: expected %d raw files, found %d' % (name, expected_raw, len(raw)))
        files.extend([case / 'summary.md', case / 'results.json'])
        files.extend(raw)
    reg.need(verify(root, overview, ref) == (digest, fingerprints) and reg.file_sha256(diag) == binary_hash,
             'inputs changed during benchmark')
    with (out / 'matrix.csv').open('x', encoding='utf-8', newline='') as stream:
        writer = csv.writer(stream)
        writer.writerow(['case', 'variant', 'native_parity', 'excluded', 'direct', 'gains', 'losses',
                         'stable_gains', 'suspicious', 'errors', 'still_failed'])
        writer.writerows(matrix)
    files.append(out / 'matrix.csv')
    reg.write_new(out / 'index.json', json.dumps({'reference_sha256': digest, 'files': {
        p.relative_to(out).as_posix(): reg.file_sha256(p) for p in files}}, indent=2))
    members = [p.relative_to(out).as_posix() for p in files + [out / 'index.json']]
    for member in members:
        safe = '/' not in member or Path(member).suffix.lower() in ALLOWED_SUFFIXES
        reg.need(safe and not member.startswith('/') and ':' not in member.split('/')[0]
                 and Path(member).suffix.lower() in ALLOWED_SUFFIXES,
                 'unsafe archive member name: ' + member)
    with zipfile.ZipFile(archive, 'x', zipfile.ZIP_DEFLATED) as z:
        for path, member in zip(files + [out / 'index.json'], members):
            z.write(path, member)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for flag in ('root', 'map', 'reference', 'out'):
        parser.add_argument('--' + flag, type=Path, required=True)
    parser.add_argument('--archive', type=Path, help='fixture archive to verify against sources.json')
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--opencv-dir', type=Path)
    mode.add_argument('--diag', type=Path)
    parser.add_argument('--seeds', default='1,2', help='replicate seeds passed through (default: 1,2)')
    parser.add_argument('--timeout', type=float, default=1800.0)
    try:
        run(parser.parse_args())
    except (reg.Failure, OSError, subprocess.CalledProcessError) as exc:
        parser.error(str(exc))
