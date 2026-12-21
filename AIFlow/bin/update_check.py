"""Read-only check of the latest public Starter release."""
import http.client
import json
import re
import urllib.error
import urllib.request

URL = 'https://api.github.com/repos/amin-amani/AIFlow-Starter/releases/latest'
LIMIT = 1024 * 1024


def version_key(tag, allow_dev=False):
    if not isinstance(tag, str) or len(tag) > 64:
        raise ValueError('Invalid version tag')
    match = re.fullmatch(r'v(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)(-dev)?', tag)
    if not match or (match[4] and not allow_dev):
        raise ValueError('Expected a stable vMAJOR.MINOR.PATCH release tag')
    return int(match[1]), int(match[2]), int(match[3]), not match[4]


def latest_release():
    request = urllib.request.Request(URL, headers={'User-Agent': 'AIFlow-Starter',
                                                   'Accept': 'application/vnd.github+json'})
    try:
        with urllib.request.urlopen(request, timeout=10) as response:
            raw = response.read(LIMIT + 1)
        if len(raw) > LIMIT:
            raise ValueError('Release metadata too large')
    except urllib.error.HTTPError as exc:
        exc.close()
        if exc.code == 404:
            raise ValueError('No public stable release found or repository unavailable (404)') from exc
        if exc.code in (403, 429):
            raise ValueError('GitHub access denied or rate limited; retry later') from exc
        raise ValueError(f'GitHub returned HTTP {exc.code}') from exc
    except (OSError, http.client.HTTPException) as exc:
        raise ValueError('GitHub connection failed or timed out') from exc
    try:
        data = json.loads(raw.decode('utf-8'))
    except (ValueError, RecursionError) as exc:
        raise ValueError('Invalid GitHub JSON') from exc
    if not isinstance(data, dict) or data.get('draft') is not False or data.get('prerelease') is not False:
        raise ValueError('Expected a published stable release')
    return data.get('tag_name')


def check_update(installed):
    if installed.startswith('unknown'):
        raise ValueError('Cannot compare: missing VERSION')
    local = version_key(installed, allow_dev=True)
    tag = latest_release()
    remote = version_key(tag)
    print('Installed version:', installed)
    print('Latest release:', tag)
    if local < remote:
        print('Update available.')
    elif local == remote:
        print('Up to date.')
    else:
        print('Installed version is ahead of the latest release.')
    print('No files modified.')
