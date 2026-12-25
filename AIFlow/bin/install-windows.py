"""Install the bundled AIFlow executable into an existing MicroMosaic checkout."""
import argparse
from pathlib import Path
import shutil
import sys


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('checkout', type=Path)
    root = parser.parse_args().checkout.resolve()
    target = root / 'AIFlow' / 'bin'
    if (target.resolve() != target or not (root / '.git').exists()
            or not (target / 'aiflow').is_file() or not (target / 'VERSION').is_file()):
        parser.error('Choose the root of an existing MicroMosaic checkout')
    if not getattr(sys, 'frozen', False):
        parser.error('Run the packaged aiflow-install.exe')
    destination = target / 'aiflow.exe'
    try:
        with (Path(sys._MEIPASS) / 'aiflow.exe').open('rb') as source, destination.open('xb') as output:
            shutil.copyfileobj(source, output)
    except FileExistsError:
        parser.error('aiflow.exe already exists; review and replace it manually')
    except OSError as exc:
        parser.error(str(exc))
    print('Installed:', destination)


if __name__ == '__main__':
    main()
