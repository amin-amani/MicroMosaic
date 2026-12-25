"""Offline CLI tests; all Git operations target a throwaway fixture."""
import hashlib
import json
from pathlib import Path
import shutil
import subprocess as sp
import sys
import tempfile
import unittest
import zipfile


class Delivery(unittest.TestCase):
    def git(self, *args):
        return sp.check_output(['git', *args], cwd=self.root)

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.git('init', '-q')
        self.git('config', 'core.autocrlf', 'false')
        tools = self.root / 'AIFlow/bin'
        tools.mkdir(parents=True)
        for name in ('aiflow', 'delivery.py'):
            shutil.copyfile(Path(__file__).resolve().parents[1] / 'AIFlow/bin' / name, tools / name)
        tasks = self.root / 'AIFlow/TASKS.md'
        handoff = self.root / 'AIFlow/HANDOFF.md'
        tasks.write_bytes(b'# Tasks\n')
        handoff.write_bytes(b'# Checkpoint\n')
        self.git('add', 'AIFlow')
        self.git('-c', 'user.name=Fixture', '-c', 'user.email=test@example.invalid',
                 '-c', 'commit.gpgsign=false', 'commit', '-qm', 'fixture')
        self.head = self.git('rev-parse', 'HEAD').decode().strip()
        tasks.write_bytes(b'# Tasks\n\n## MM-123 - Test\nStatus: Review\n')
        handoff.write_bytes(b'# Checkpoint\nMM-123 pending\n')
        self.patch = self.git('diff', '--binary')
        self.git('restore', 'AIFlow')
        self.path = self.root / 'delivery'

    def check(self, ok, raw=False, patch=None, extra=None, report='report', strict=False, **meta):
        patch = self.patch if patch is None else patch
        if raw:
            self.path.write_bytes(patch)
        else:
            manifest = dict(task='MM-123', base_commit=self.head, sha256=hashlib.sha256(patch).hexdigest())
            manifest.update(meta)
            with zipfile.ZipFile(self.path, 'w', zipfile.ZIP_DEFLATED) as z:
                z.writestr('manifest.json', json.dumps(manifest))
                z.writestr('REPORT.md', report)
                z.writestr('COMMIT_MESSAGE.txt', 'test: fixture')
                z.writestr('changes.patch', patch)
                if extra:
                    z.writestr(extra, 'extra')
        before = self.git('status', '--porcelain')
        cmd = [sys.executable, 'AIFlow/bin/aiflow', 'preflight' if strict else 'check-patch' if raw else 'validate', str(self.path)]
        result = sp.run(cmd, cwd=self.root, capture_output=True)
        self.assertEqual(result.returncode, 0 if ok else 1, result)
        self.assertIn(b'PASS:' if ok else b'FAIL:', result.stdout + result.stderr, result)
        self.assertEqual(before, self.git('status', '--porcelain'))
        self.assertEqual(self.git('diff', 'HEAD'), b'')

    def test_valid(self):
        self.check(True)
        self.check(True, raw=True)
        self.check(True, patch=self.patch.replace(b'Status: Review', b'- Status: Blocked'))

    def test_manifest(self):
        self.check(False, base_commit='0' * 40)
        self.check(False, sha256='bad')
        self.check(False, task='MM-124')
        self.check(False, task='T-123')

    def test_branches(self):
        before = self.git('symbolic-ref', 'HEAD')
        name = 'feature/mm-123-check-2'
        self.check(True, base_branch='main', recommended_branch=name)
        self.check(True, base_branch='release/V1.0')
        self.check(True, recommended_branch='docs/mm-123-guide')
        for base in [None, 'HEAD', 'bad..name', '-option', 'refs/heads/main', 'a\0b', name]:
            self.check(False, base_branch=base, recommended_branch=name)
        for bad in [False, 'docs/mm-124-guide', 'docs/MM-123-guide', 'docs/mm-123-',
                    'fix/mm-123-guide', 'docs/mm-123-bad--slug', 'docs/mm-123-a/b',
                    'docs/mm-123-' + 'x' * 256]:
            self.check(False, recommended_branch=bad)
        self.assertEqual(before, self.git('symbolic-ref', 'HEAD'))

    def test_preflight(self):
        dirty = self.path
        self.path = self.root.parent / (self.root.name + '.zip')
        self.addCleanup(self.path.unlink, missing_ok=True)
        branch = dict(base_branch='main', recommended_branch='feature/mm-123-check')
        self.check(True, strict=True, **branch)
        self.check(False, strict=True, base_branch='main')
        self.check(False, strict=True, **dict(branch, base_branch='release'))
        dirty.touch()
        self.check(False, strict=True, **branch)

    def test_archive(self):
        self.check(False, extra='../unexpected')
        self.check(False, report=' ')
        self.check(False, report='x' * (8 * 1024 * 1024))

    def test_policy(self):
        self.check(False, raw=True, patch=b'invalid')
        self.check(False, patch=self.patch.replace(b'Review', b'Done'))
        self.check(False, patch=self.patch.replace(b'MM-123 pending', b'MM-124 pending'))
        self.check(False, patch=self.patch.replace(b'pending', b'pending '))
        for path in ('.env', 'board.png', 'build/cache', 'report.json'):
            addition = f'diff --git a/{path} b/{path}\nnew file mode 100644\n--- /dev/null\n+++ b/{path}\n@@ -0,0 +1 @@\n+example\n'
            self.check(False, patch=self.patch + addition.encode())


if __name__ == '__main__':
    unittest.main(verbosity=2)
