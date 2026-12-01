#!/usr/bin/env python3
"""Write the body of a GitHub release: the changelog/bild and changelog/gear version files added or changed since a commit.

Usage: python tools/release_notes.py --since <sha> [--until HEAD] [--out file]
CI passes the commit of the previous release, so a nightly lists exactly the versions released since the last one.
The auto-generated "Full Changelog" link is added by GitHub on top (generateReleaseNotes). Prints nothing when no version file changed.
"""
import argparse, re, subprocess, sys

VERSION = re.compile(r'^changelog/(bild|gear)/v(\d+(?:\.\d+)*)\.md$')
TITLES = {'bild': 'SacredBild', 'gear': 'Sacred Gear'}


def git(*args):
    return subprocess.run(['git', *args], check=True, capture_output=True, text=True, encoding='utf-8').stdout


def changed_versions(since, until):
    """[(component, version tuple, path)] of the version files added or modified in since..until."""
    out = git('diff', '--name-only', '--diff-filter=AM', since, until, '--', 'changelog')
    found = []
    for line in out.splitlines():
        m = VERSION.match(line.strip())
        if m:
            found.append((m.group(1), tuple(int(x) for x in m.group(2).split('.')), line.strip()))
    return found


def build(since, until):
    found = changed_versions(since, until)
    sections = []
    for comp in ('bild', 'gear'):
        files = sorted((f for f in found if f[0] == comp), key=lambda f: f[1], reverse=True)
        if not files:
            continue
        texts = [git('show', f'{until}:{f[2]}').replace('\r\n', '\n').strip('\n') for f in files]
        # Every version file starts with "## vX.Y.Z (date)"; prefix the product so the two components are told apart.
        texts = [re.sub(r'^## ', f'## {TITLES[comp]} ', t, count=1) for t in texts]
        sections.append('\n\n'.join(texts))
    return '\n\n'.join(sections) + '\n' if sections else ''


def main():
    a = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    a.add_argument('--since', required=True, help='commit of the previous release')
    a.add_argument('--until', default='HEAD')
    a.add_argument('--out', help='write to this file instead of stdout')
    o = a.parse_args()
    try:
        text = build(o.since, o.until)
    except subprocess.CalledProcessError as e:  # unknown commit (shallow clone, rewritten history): no notes beat a failed release
        print(f'release_notes: {e.stderr.strip()}', file=sys.stderr)
        text = ''
    if o.out:
        with open(o.out, 'w', encoding='utf-8', newline='\n') as fh:
            fh.write(text)
    else:
        sys.stdout.write(text)


if __name__ == '__main__':
    main()
