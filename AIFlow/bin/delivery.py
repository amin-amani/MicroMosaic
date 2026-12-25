"""MicroMosaic delivery preflight, based on AIFlow-Starter 86eb41f.
Check the proposed tree against HEAD using a disposable index, never the checkout.
"""
import hashlib
import json
import os
import re
import stat
import subprocess as sp
import tempfile
import zipfile
import zlib
from pathlib import Path, PurePosixPath

LIMIT = 8 * 1024 * 1024
FILES = {'changes.patch', 'REPORT.md', 'COMMIT_MESSAGE.txt', 'manifest.json'}
TASK = r'MM-[0-9]{3,}'
FORBIDDEN = set('jpg jpeg png gif bmp tif tiff webp heic avif zip tar gz 7z bundle exe dll lib so a o obj pyc pem key p12 pfx bin'.split())


def require(ok, message):
    if not ok:
        raise ValueError(message)


def unique_keys(pairs):
    require(len(dict(pairs)) == len(pairs), 'Duplicate manifest key')
    return dict(pairs)


def check_branches(meta, task):
    if 'base_branch' in meta:
        base = meta['base_branch']
        require(isinstance(base, str) and base and len(base) <= 255 and base.isprintable()
                and base != 'HEAD' and not base.startswith(('-', 'refs/'))
                and sp.run(['git', 'check-ref-format', 'refs/heads/' + base]).returncode == 0,
                'Invalid base_branch')
    if 'recommended_branch' in meta:
        name = meta['recommended_branch']
        pattern = rf'(?:feature|docs)/{task.lower()}-[a-z0-9]+(?:-[a-z0-9]+)*'
        require(isinstance(name, str) and len(name) <= 255 and re.fullmatch(pattern, name),
                'Invalid recommended_branch for ' + task)
        require(name != meta.get('base_branch'), 'Recommended branch equals base branch')


def package(path, head, strict=False):
    with zipfile.ZipFile(path) as archive:
        entries = archive.infolist()
        require(len(entries) == len(FILES) and set(archive.namelist()) == FILES,
                'Expected exactly: ' + ', '.join(sorted(FILES)))
        require(sum(e.file_size for e in entries) <= LIMIT, 'Expanded ZIP too large')
        for e in entries:
            require(e.orig_filename == e.filename and not e.flag_bits & 1 and
                    e.compress_type in (0, 8) and
                    stat.S_IFMT(e.external_attr >> 16) in (0, stat.S_IFREG),
                    'Unsupported ZIP entry')
        data = {name: archive.read(name) for name in FILES}
    for name in ('REPORT.md', 'COMMIT_MESSAGE.txt'):
        text = data[name].decode('utf-8-sig')
        require(text.strip() and '\0' not in text, 'Invalid ' + name)
    meta = json.loads(data['manifest.json'].decode('utf-8-sig'), object_pairs_hook=unique_keys)
    require(isinstance(meta, dict), 'Expected a manifest object')
    task = meta.get('task')
    require(isinstance(task, str) and re.fullmatch(TASK, task), 'Invalid MM task')
    if strict:
        require(meta.get('base_branch') == 'main', 'Expected base_branch main')
        require('recommended_branch' in meta, 'Missing recommended_branch')
    check_branches(meta, task)
    patch = data['changes.patch']
    require(meta.get('base_commit') == head, 'Missing or mismatched base_commit')
    require(meta.get('sha256') == hashlib.sha256(patch).hexdigest(), 'Patch hash mismatch')
    return patch, task


def check_path(path):
    name = PurePosixPath(path.lower())
    require(not any(p.startswith(('.env', 'build-', 'cmake-build-')) or p in
                    ('input', 'output', 'build', 'out', '.ssh', '__pycache__') for p in name.parts)
            and name.suffix[1:] not in FORBIDDEN and not name.name.startswith('id_')
            and name.name not in ('report.json', 'manifest.json', 'pair_diagnostics.json',
                                  'cmakecache.txt', 'build.ninja', 'credentials', '.gitmodules'),
            'Forbidden path: ' + ascii(path))
    if path.startswith(('AIFlow/bin/', '.github/')) or path == 'AGENTS.md':
        print('REVIEW protected path:', ascii(path))


def inspect(root, head, patch, task):
    with tempfile.TemporaryDirectory() as tmp:
        env = dict(os.environ, GIT_INDEX_FILE=str(Path(tmp) / 'index'),
                   GIT_OBJECT_DIRECTORY=tmp,
                   GIT_ALTERNATE_OBJECT_DIRECTORIES=str(Path(sp.check_output(
                       ['git', 'rev-parse', '--path-format=absolute', '--git-path', 'objects'],
                       cwd=root, text=True).strip())))

        def git(*args, data=None):
            return sp.check_output(['git', *args], cwd=root, input=data, env=env,
                                   stderr=sp.PIPE, timeout=30)

        def additions(path):
            diff = git('diff', '--cached', '--no-ext-diff', '--no-textconv', '--no-color',
                       '--no-renames', '-U0', head, '--', path).decode()
            return [s[1:] for s in diff.split('\n') if s.startswith('+') and not s.startswith('+++ ')]

        git('read-tree', head)
        git('apply', '--cached', '--whitespace=error-all', '-', data=patch)
        stats = git('diff', '--cached', '--no-renames', '--no-textconv', '--no-ext-diff',
                    '--numstat', '-z', head).split(b'\0')[:-1]
        for row in stats:
            added, _, raw = row.split(b'\t', 2)
            require(added.isdigit(), 'Binary change')
            check_path(raw.decode())
        modes = git('diff', '--cached', '--raw', '--no-renames', '-z', head).split(b'\0')[:-1:2]
        require(all(row.split()[1] in (b'100644', b'100755', b'000000') for row in modes),
                'Links and submodules are not allowed')
        ledger = 'AIFlow/TASKS.md'
        def sections(text):
            result = {}
            for section in re.split(r'(?m)^## ', text)[1:]:
                match = re.match(r'(' + TASK + r')\b', section)
                if match:
                    require(match[1] not in result, 'Duplicate task heading')
                    result[match[1]] = section.strip()
            return result

        old = sections(git('show', head + ':' + ledger).decode())
        new = sections(git('show', ':' + ledger).decode())
        handoff = '\n'.join(additions('AIFlow/HANDOFF.md'))
        matched = []
        for key, section in new.items():
            if old.get(key) == section:
                continue
            states = re.findall(r'(?m)^(?:- )?Status: (.*)$', section)
            if states in (['Review'], ['Blocked']) and re.search(r'\b' + key + r'\b', handoff):
                matched.append(key)
        require(task in matched if task else bool(matched),
                'Update the same MM task in TASKS.md (Review/Blocked) and HANDOFF.md')


def validate(root, path, zipped, strict=False, base_ref='HEAD'):
    try:
        require(path.is_file() and 0 < path.stat().st_size <= LIMIT, 'Expected file up to 8 MiB')
        if strict:
            require(not sp.check_output(['git', 'status', '--porcelain', '--untracked-files=all'], cwd=root),
                    'Working tree not clean')
        head = sp.check_output(['git', 'rev-parse', '--verify', base_ref + '^{commit}'], cwd=root).decode().strip()
        patch, task = package(path, head, strict) if zipped else (path.read_bytes(), None)
        inspect(root, head, patch, task)
    except sp.CalledProcessError as exc:
        raise SystemExit('FAIL: Git rejected delivery: ' + ascii((exc.stderr or b'')[:500])) from None
    except (OSError, ValueError, RuntimeError, EOFError, zipfile.BadZipFile, zlib.error, sp.TimeoutExpired) as exc:
        raise SystemExit('FAIL: ' + ascii(str(exc))) from None
    print('PASS: preflight against ' + head + ' only; review the diff and run tests separately')
