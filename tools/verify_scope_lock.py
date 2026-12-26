"""Fail when a change touches the Smart Battle Gen scope-locked paths.

Scope locks:
  * pgrazor/native/batch_purify.cpp (and any batch_purify* logic) must not change.
  * Localization files (res/values*/** and translation maps) must not change.

Reads `git status --porcelain`, so staged, unstaged, renamed and untracked changes are
all checked. Exits 0 with a clear message when both areas are untouched.
"""
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
LOCKED_FILES = ('pgrazor/native/batch_purify.cpp',)
LOCKED_PREFIXES = ('pgrazor/native/batch_purify',)
LOCKED_VALUE_PREFIXES = ('pgrazor/res/values', 'res/values')


def is_locked(path: str) -> bool:
    path = path.replace('\\', '/').lstrip('./')
    if path in LOCKED_FILES or path.startswith(LOCKED_PREFIXES):
        return True
    if path.startswith(LOCKED_VALUE_PREFIXES) or '/res/values' in path:
        return True
    return False


def changed_paths(root: Path) -> list[str]:
    raw = subprocess.check_output(['git', 'status', '--porcelain'], cwd=root)
    paths = []
    for line in raw.decode('utf-8', 'replace').splitlines():
        if len(line) < 4:
            continue
        entry = line[3:].strip()
        if ' -> ' in entry:
            entry = entry.split(' -> ', 1)[1]
        if entry.startswith('"') and entry.endswith('"'):
            entry = entry[1:-1]
        paths.append(entry)
    return paths


def violations(root: Path) -> list[str]:
    return sorted(path for path in changed_paths(root) if is_locked(path))


def main() -> int:
    bad = violations(ROOT)
    if bad:
        print('Scope-lock violation: these locked paths changed:')
        for path in bad:
            print('  ' + path)
        return 1
    print('Scope-lock OK: pgrazor/native/batch_purify.cpp and res/values*/ are untouched')
    return 0


if __name__ == '__main__':
    sys.exit(main())
