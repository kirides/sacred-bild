#!/usr/bin/env python3
"""Per-mod time of Sacred Gear, from a SacredGear.log written with the environment variable SACREDGEAR_PROF set.

    set SACREDGEAR_PROF=1 && Sacred.exe ...            (any value; "nogc" also stops Lua's garbage collector)
    python tools/gear_prof_report.py <SacredGear.log> [--last N] [--phases] [--csv]

Every 5 s the kernel writes PROFM lines for the window since the last report (see kernel.lua, P.dump):
the time each mod's own code took, by category (frame / draw handlers, 'simulation.tick', timers, tasks,
net channel handlers, pipes, input, UI pages, other events), and the worst frame and worst simulation tick of
the mod. Time a mod's handler spends inside other mods' handlers (an event it emits) is counted for the other mod.
The report adds the windows up (--last N: only the last N windows, e.g. to leave out loading) and prints one line
per mod, the biggest first. Several logs (a host and a client of a LAN game) can be given: each is a table of its own.

Columns: ms/s = milliseconds of the mod per second of play (what it takes off the frame rate), ms/frame = its
frame-driven time per UI frame (without the simulation tick), ms/sim = its time per simulation tick, worst = the
largest sum of the mod's calls in one frame / one simulation tick, then the categories in ms/s.
"""
import argparse
import re
import sys

CATS = ['frame', 'draw', 'sim', 'timer', 'task', 'net', 'pipe', 'input', 'ui', 'other', 'idle']


def parse(path):
    """-> list of windows: {t, role, secs, frames, frame_ms, frame_max, sims, sim_ms, sim_max, mods{id: {...}}, ph{name: (n, ms, max)}}"""
    windows, cur = [], None
    with open(path, encoding='utf-8', errors='replace') as f:
        for line in f:
            i = line.find('PROFM|')
            if i < 0:
                continue
            p = line[i:].rstrip('\r\n').split('|')
            if len(p) < 4:
                continue
            t, kind = p[1], p[2]
            if kind == 'hdr':
                cur = {'t': float(t), 'role': p[3], 'secs': float(p[4]), 'frames': int(p[5]), 'frame_ms': float(p[6]), 'frame_max': float(p[7]),
                       'sims': int(p[8]), 'sim_ms': float(p[9]), 'sim_max': float(p[10]), 'mods': {}, 'ph': {}}
                windows.append(cur)
            elif cur is None:
                continue
            elif kind == 'mod':
                n = len(CATS)
                v = [float(x) for x in p[4:4 + n + 3]]
                cur['mods'][p[3]] = {'cats': dict(zip(CATS, v[:n])), 'total': v[n], 'fmax': v[n + 1], 'smax': v[n + 2],
                                     'calls': int(p[4 + n + 3]), 'top': p[4 + n + 4] if len(p) > 4 + n + 4 else ''}
            elif kind == 'ph':
                cur['ph'][p[3]] = (int(p[4]), float(p[5]), float(p[6]))
    return windows


def report(path, windows, args, out):
    if args.last:
        windows = windows[-args.last:]
    if not windows:
        out.write(f'{path}: no PROFM lines (was the game started with SACREDGEAR_PROF set?)\n')
        return
    secs = sum(w['secs'] for w in windows)
    frames = sum(w['frames'] for w in windows)
    sims = sum(w['sims'] for w in windows)
    fms = sum(w['frame_ms'] for w in windows)
    sms = sum(w['sim_ms'] for w in windows)
    roles = sorted({w['role'] for w in windows})
    out.write(f'{path}: {"/".join(roles)}, {secs:.1f} s in {len(windows)} windows, {frames} frames ({frames / secs:.0f}/s), {sims} simulation ticks, '
              f'kernel tick {fms / max(frames, 1):.3f} ms/frame (worst {max(w["frame_max"] for w in windows):.2f}), '
              f'simulation tick {sms / max(sims, 1):.3f} ms (worst {max(w["sim_max"] for w in windows):.2f})\n')
    mods = {}
    for w in windows:
        for id, m in w['mods'].items():
            a = mods.setdefault(id, {'cats': dict.fromkeys(CATS, 0.0), 'total': 0.0, 'fmax': 0.0, 'smax': 0.0, 'calls': 0, 'top': {}})
            for c in CATS:
                a['cats'][c] += m['cats'][c]
            a['total'] += m['total']
            a['fmax'] = max(a['fmax'], m['fmax'])
            a['smax'] = max(a['smax'], m['smax'])
            a['calls'] += m['calls']
            for part in m['top'].split():
                name, _, v = part.rpartition('=')
                if name:
                    a['top'][name] = a['top'].get(name, 0.0) + float(v)
    rows = []
    for id, a in mods.items():
        sim = a['cats']['sim']
        rows.append((a['total'], id, a, sim))
    rows.sort(key=lambda r: -r[0])
    cols = [c for c in CATS if any(a['cats'][c] > 0 for _, _, a, _ in rows)]
    if args.csv:
        out.write('mod,ms_per_s,ms_per_frame,ms_per_sim,worst_frame_ms,worst_sim_ms,calls,' + ','.join(c + '_ms_per_s' for c in cols) + '\n')
        for total, id, a, sim in rows:
            out.write(f'{id},{total / secs:.3f},{(total - sim) / max(frames, 1):.4f},{sim / max(sims, 1):.4f},{a["fmax"]:.3f},{a["smax"]:.3f},{a["calls"]},'
                      + ','.join(f'{a["cats"][c] / secs:.3f}' for c in cols) + '\n')
        return
    width = max([len(r[1]) for r in rows] + [3])
    out.write(f'{"mod":<{width}} {"ms/s":>7} {"ms/frame":>9} {"ms/sim":>8} {"worst fr":>9} {"worst sim":>9} ' + ' '.join(f'{c:>6}' for c in cols) + '  costliest\n')
    for total, id, a, sim in rows:
        top = sorted(a['top'].items(), key=lambda kv: -kv[1])[:2]
        out.write(f'{id:<{width}} {total / secs:7.2f} {(total - sim) / max(frames, 1):9.4f} {sim / max(sims, 1):8.4f} {a["fmax"]:9.3f} {a["smax"]:9.3f} '
                  + ' '.join(f'{a["cats"][c] / secs:6.2f}' for c in cols) + '  ' + ' '.join(f'{n}={v / secs:.2f}ms/s' for n, v in top) + '\n')
    all_total = sum(r[0] for r in rows)
    out.write(f'{"all mods":<{width}} {all_total / secs:7.2f} ms/s = {100 * all_total / (secs * 1000):.1f}% of one core\n')
    if args.phases:
        ph = {}
        for w in windows:
            for name, (n, ms, mx) in w['ph'].items():
                a = ph.setdefault(name, [0, 0.0, 0.0])
                a[0] += n; a[1] += ms; a[2] = max(a[2], mx)
        out.write('\nkernel tick phases (ms/frame, worst):\n')
        for name, (n, ms, mx) in sorted(ph.items(), key=lambda kv: -kv[1][1])[:args.phases]:
            out.write(f'  {name:<32} {ms / max(frames, 1):8.4f} {mx:8.3f}\n')


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('logs', nargs='+', help='SacredGear.log files (a host and its clients)')
    ap.add_argument('--last', type=int, default=0, help='only the last N windows of 5 s')
    ap.add_argument('--phases', type=int, nargs='?', const=12, default=0, help='also the N biggest kernel tick phases (default 12)')
    ap.add_argument('--csv', action='store_true', help='comma separated values instead of the table')
    args = ap.parse_args()
    for i, path in enumerate(args.logs):
        if i:
            sys.stdout.write('\n')
        report(path, parse(path), args, sys.stdout)


if __name__ == '__main__':
    main()
