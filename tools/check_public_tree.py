#!/usr/bin/env python3
"""Conservative public-source packaging guard; not a licensing or security certification."""
import argparse
import hashlib
import re
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
ALLOWED_TOP = {'.github', 'configs', 'docs', 'examples', 'include', 'profiles', 'src', 'tests', 'tools'}
ALLOWED_ROOT = {'.gitignore', 'CMakeLists.txt', 'LICENSE', 'README.md', 'CHANGELOG.md', 'CONTRIBUTING.md', 'SECURITY.md', 'CODE_OF_CONDUCT.md'}
ALLOWED_SUFFIXES = {'.h', '.hpp', '.c', '.cpp', '.py', '.java', '.csv', '.md', '.sh', '.yml', '.yaml'}
# Build patterns in fragments so the guard does not match its own definitions.
PRIVATE = re.compile(r'drive\.' + r'google\.com|/mnt/' + r'data/|/home/' + r'oai/|\b(?:ULUS|UCUS|ULES|UCES)\d{5}\b|\bTM' + r'HO\b|\bTwisted\s*Metal\b|\bNM\d{3}_(?:STATUS|CONTINUATION|FULL_SOURCE|RECOVERY)\b', re.I)

TITLE_PRIVATE = re.compile(r'grip' + r'\s*shift|GS_' + r'CP\d{3}|Extracted_' + r'ISO', re.I)

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--tracked', action='store_true', help='Inspect Git tracked files only (release CI)')
    args = parser.parse_args()
    if args.tracked:
        paths = [ROOT / p.decode() for p in subprocess.check_output(['git','-C',str(ROOT),'ls-files','-z']).split(b'\0') if p]
    else:
        paths = sorted(p for p in ROOT.rglob('*') if p.is_file() or p.is_symlink())
    issues=[]
    for path in paths:
        rel=path.relative_to(ROOT)
        # Only the owner-supplied, reviewed project logo is an allowed binary asset.
        if rel.as_posix() == 'assets/logo/psp_nativemaker_logo.webp' and not path.is_symlink():
            data = path.read_bytes()
            if (len(data) > 1_000_000 or data[:4] != b'RIFF' or data[8:12] != b'WEBP'
                    or hashlib.sha256(data).hexdigest() != 'de9c4e2683b1e7decd6826616fdf71903d94621fa63cde7ac996fc028c8bfafe'):
                issues.append(f'{rel}: logo identity mismatch')
            continue
        if path.is_symlink() or (len(rel.parts)==1 and rel.name not in ALLOWED_ROOT) or (len(rel.parts)>1 and (rel.parts[0] not in ALLOWED_TOP or path.suffix not in ALLOWED_SUFFIXES)):
            issues.append(f'{rel}: unexpected path or file type'); continue
        try: data=path.read_text(encoding='utf-8')
        except (UnicodeError,OSError): issues.append(f'{rel}: not readable UTF-8 source'); continue
        if '\0' in data: issues.append(f'{rel}: binary data')
        for n,line in enumerate(data.splitlines(),1):
            if PRIVATE.search(line) or TITLE_PRIVATE.search(line): issues.append(f'{rel}:{n}: private marker')
    if issues:
        print('\n'.join(issues)); return 1
    print(f'Public source guard passed: {len(paths)} curated files (not a rights/security certification).')
    return 0

if __name__ == '__main__':
    raise SystemExit(main())
