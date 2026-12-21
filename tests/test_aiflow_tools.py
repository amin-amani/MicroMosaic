"""Exercise the installed CLI without contacting GitHub."""
import contextlib
import io
import json
from pathlib import Path
import runpy
import shutil
import subprocess
import sys
import tempfile
from urllib.error import HTTPError
from unittest.mock import patch

source = Path(__file__).resolve().parents[1]
with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    tools = root / 'AIFlow/bin'
    shutil.copytree(source / 'AIFlow/bin', tools, ignore=shutil.ignore_patterns('__pycache__'))
    cli = str(tools / 'aiflow')
    sys.path.insert(0, str(tools))
    marker = tools / 'VERSION'

    def version(expected, success=True):
        result = subprocess.run([sys.executable, cli, 'version'], cwd=root,
                                capture_output=True, text=True)
        assert (result.returncode == 0) == success and expected in result.stdout + result.stderr

    version('Installed version: ' + marker.read_text().strip() + '\nProject prefix: MM\nMinimum digits: 3')
    marker.write_bytes(b'v1.2.3\r\n')
    version('Installed version: v1.2.3\n')
    marker.unlink()
    version('unknown (missing VERSION)')
    for invalid in (b'v01.0.0', b'v1.2.3\nextra', b'x'*65, b'\xff'):
        marker.write_bytes(invalid)
        version('Invalid VERSION', False)
    print('7 offline version checks passed')

    def snapshot():
        return {p: p.read_bytes() for p in root.rglob('*') if p.is_file()}

    def case(expected, local='v0.2.0-dev', tag='v0.2.0', status=200, raw=None,
             error=None, success=False, **flags):
        if local is None:
            marker.unlink()
        else:
            marker.write_text(local, encoding='ascii')
        before = snapshot()
        release = dict(tag_name=tag, draft=False, prerelease=False)
        release.update(flags)
        output = io.StringIO()
        with patch('urllib.request.urlopen') as fetch, patch.object(sys, 'argv', [cli, 'check-update']), \
                contextlib.redirect_stdout(output):
            fetch.side_effect = error if status == 200 else HTTPError('', status, '', {}, None)
            response = fetch.return_value.__enter__.return_value
            response.read.return_value = raw if raw is not None else json.dumps(release).encode()
            try:
                runpy.run_path(cli, run_name='__main__')
            except SystemExit as exc:
                assert (exc.code == 0) == success, exc.code
                assert expected in (output.getvalue() if success else str(exc.code)), exc.code
            else:
                raise AssertionError('CLI failed to exit')
            if local is None or local == 'bad':
                fetch.assert_not_called()
            else:
                fetch.assert_called_once()
                request = fetch.call_args.args[0]
                assert fetch.call_args.kwargs == {'timeout': 10}
                assert request.get_method() == 'GET' and request.data is None
                assert request.full_url == 'https://api.github.com/repos/amin-amani/AIFlow-Starter/releases/latest'
        assert before == snapshot()

    case('Update available', success=True)
    case('Update available', 'v0.9.0', 'v0.10.0', success=True)
    case('Up to date', 'v0.2.0', success=True)
    case('ahead', tag='v0.1.0', success=True)
    case('404', status=404)
    for status in (403, 429):
        case('rate limited', status=status)
    case('HTTP 500', status=500)
    case('timed out', error=TimeoutError())
    case('connection failed', error=OSError())
    case('Invalid GitHub JSON', raw=b'{')
    case('too large', raw=b'x' * (1024 * 1024 + 1))
    case('stable release', draft=True)
    case('stable release', prerelease=True)
    case('stable vMAJOR', tag='v1.2.3-dev')
    case('Invalid version tag', tag=None)
    case('Invalid VERSION', local='bad')
    case('missing VERSION', local=None)
    print('18 offline update checks passed')
