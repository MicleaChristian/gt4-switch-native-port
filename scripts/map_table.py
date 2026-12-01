# Copyright 2026 GT4Recomp contributors. Licensed under the MIT License (see LICENSE).
"""Turn P1 step 0 map logs (GT4_MAP_LOG, native/map_log.hpp) into a per-screen table of VU1 programs and GS draw kinds.

Input: one or more map.jsonl files (or session folders that hold one). Screens with the same label are merged across
files. Output: a Markdown report and a long-format CSV. Both hold only labels, program keys, register field names and
counts; no game data.

usage: map_table.py LOG_OR_FOLDER [...] [--markdown docs/switch/SCREEN-MAP.md] [--csv docs/switch/screen-map.csv]
"""
import argparse
import csv
import json
from collections import defaultdict
from datetime import date
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

PRIMITIVES = {0: 'point', 1: 'line', 2: 'line strip', 3: 'triangle', 4: 'triangle strip', 5: 'triangle fan',
              6: 'sprite', 7: 'invalid'}
PSM = {0x00: 'CT32', 0x01: 'CT24', 0x02: 'CT16', 0x0A: 'CT16S', 0x13: 'T8', 0x14: 'T4', 0x1B: 'T8H', 0x24: 'T4HL',
       0x2C: 'T4HH', 0x30: 'Z32', 0x31: 'Z24', 0x32: 'Z16', 0x3A: 'Z16S'}
ZBUF_PSM = {0x0: 'Z32', 0x1: 'Z24', 0x2: 'Z16', 0xA: 'Z16S'}
CLUT_PSM = {0x0: 'CT32', 0x2: 'CT16', 0xA: 'CT16S'}
TFX = {0: 'modulate', 1: 'decal', 2: 'highlight', 3: 'highlight2'}
ZTST = {0: 'never', 1: 'always', 2: 'gequal', 3: 'greater'}
ATST = {0: 'never', 1: 'always', 2: 'less', 3: 'lequal', 4: 'equal', 5: 'gequal', 6: 'greater', 7: 'notequal'}
AFAIL = {0: 'keep', 1: 'fb only', 2: 'zb only', 3: 'rgb only'}
BLEND_ABD = {0: 'Cs', 1: 'Cd', 2: '0', 3: '?'}
BLEND_C = {0: 'As', 1: 'Ad', 2: 'FIX', 3: '?'}
TRANSFER_DIRECTION = {0: 'upload (EE to GS)', 1: 'read-back (GS to EE)', 2: 'local copy (GS to GS)'}
PATH = {0: 'path ?', 1: 'PATH1 (VU1)', 2: 'PATH2 (VIF1)', 3: 'PATH3 (EE DMA)'}

DRAW_FIELDS = ('path', 'prim', 'tme', 'tpsm', 'cpsm', 'tfx', 'tcc', 'fst', 'abe', 'alpha', 'fge', 'iip', 'aa1', 'ctxt',
               'ate', 'atst', 'afail', 'date', 'zte', 'ztst', 'zmsk', 'fpsm', 'zpsm', 'fbmsk')
TRANSFER_FIELDS = ('dir', 'spsm', 'dpsm', 'path')


def psm_name(value, table=PSM):
    return table.get(value, f'0x{value:02X}')


def texture_text(kind):
    if not kind['tme']:
        return 'none'
    text = psm_name(kind['tpsm'])
    if kind['tpsm'] in (0x13, 0x14, 0x1B, 0x24, 0x2C):
        text += f" (palette {psm_name(kind['cpsm'], CLUT_PSM)})"
    text += ', UV' if kind['fst'] else ', STQ'
    if kind['tfx']:
        text += ', ' + TFX[kind['tfx']]
    return text


def blend_text(kind):
    if not kind['abe']:
        return 'off'
    alpha = kind['alpha']
    a, b, c, d = alpha & 3, (alpha >> 2) & 3, (alpha >> 4) & 3, (alpha >> 6) & 3
    return f'({BLEND_ABD[a]}-{BLEND_ABD[b]})*{BLEND_C[c]}+{BLEND_ABD[d]}'


def depth_text(kind):
    if not kind['zte']:
        return 'off'
    if kind['ztst'] == 1 and kind['zmsk']:
        return 'none (always, no write)'
    write = 'no write' if kind['zmsk'] else 'write'
    return f"{ZTST[kind['ztst']]}, {write}, {psm_name(kind['zpsm'], ZBUF_PSM)}"


def alpha_test_text(kind):
    text = f"{ATST[kind['atst']]} ({AFAIL[kind['afail']]})" if kind['ate'] else 'off'
    if kind['date']:
        text += ', dest alpha test'
    return text


def frame_text(kind):
    text = psm_name(kind['fpsm'])
    if kind['fbmsk']:
        text += ' masked'
    return text


def draw_class(kind):
    """A short reading of the draw kind: where the vertices come from, the shape, and whether depth is used.

    Depth use is the only 3D hint taken from the GS state; texture coordinates (STQ or UV) do not decide it.
    """
    source = 'VU1' if kind['path'] == 1 else 'EE'
    shape = PRIMITIVES.get(kind['prim'], '?')
    depth = kind['zte'] and not (kind['ztst'] == 1 and kind['zmsk'])
    return f"{shape}s from {source}, {'depth' if depth else 'no depth'}"


def transfer_format(item):
    if item['dir'] == 0:
        return psm_name(item['dpsm'])
    if item['dir'] == 1:
        return psm_name(item['spsm'])
    return f"{psm_name(item['spsm'])} to {psm_name(item['dpsm'])}"


class Screen:
    def __init__(self, label, order):
        self.label = label
        self.order = order
        self.vblanks = 0
        self.programs = defaultdict(int)
        self.draws = defaultdict(lambda: [0, 0])
        self.transfers = defaultdict(lambda: [0, 0])

    def per_frame(self, count):
        return count / self.vblanks if self.vblanks else 0.0


def log_files(inputs):
    for item in inputs:
        path = Path(item)
        if path.is_dir():
            found = sorted(path.rglob('map.jsonl'))
            if not found:
                raise ValueError(f'No map.jsonl in {path}')
            yield from found
        else:
            yield path


def read_logs(paths):
    screens = {}
    for path in paths:
        with open(path, encoding='utf-8') as source:
            for line_number, line in enumerate(source, 1):
                line = line.strip()
                if not line:
                    continue
                try:
                    record = json.loads(line)
                except json.JSONDecodeError as error:
                    raise ValueError(f'{path}:{line_number}: not JSON ({error})') from error
                if record.get('type') != 'window':
                    continue
                label = record['label']
                screen = screens.get(label)
                if screen is None:
                    screen = screens[label] = Screen(label, len(screens))
                screen.vblanks += record['vblank_end'] - record['vblank_start']
                for program in record['vu1']:
                    screen.programs[(program['key'], program['entry'])] += program['calls']
                for draw in record['draws']:
                    counts = screen.draws[tuple(draw[name] for name in DRAW_FIELDS)]
                    counts[0] += draw['prims']
                    counts[1] += draw['runs']
                for transfer in record['transfers']:
                    counts = screen.transfers[tuple(transfer[name] for name in TRANSFER_FIELDS)]
                    counts[0] += transfer['count']
                    counts[1] += transfer['pixels']
    return sorted(screens.values(), key=lambda screen: screen.order)


def number(value):
    return f'{value:,.1f}' if value < 100 else f'{value:,.0f}'


def markdown(screens, sources, top_draws):
    lines = [
        '# GT4 screen map: VU1 programs and GS workload per screen',
        '',
        f'Made by `scripts/map_table.py` on {date.today().isoformat()} from the PC map build (P1 step 0, '
        '`docs/switch/PRIORITIES.md`; logger `native/map_log.hpp`). Sessions: ' +
        ', '.join(f'`{name}`' for name in sources) + '.',
        '',
        'Counts are per guest frame (VBlank, 60 per second) on the screen, averaged over the time the screen was '
        'marked. VU1 programs are named `key:entry` as in the VU1 corpus and AOT tables (program key over the '
        'reachable code, entry byte address). A GS draw kind is one combination of GIF path, primitive type, '
        'texture format, blending, depth and alpha test and frame format; a run is a stretch of primitives of one '
        'kind, so runs per frame are an upper bound on the draw batches a native renderer needs. PC speed is not '
        'part of this map.',
        '',
        '## Summary',
        '',
        '| # | Screen | Seconds | VU1 programs | VU1 calls / frame | GS prims / frame | Draw kinds | Runs / frame '
        '| Uploads / frame | Read-backs / frame | Local copies / frame |',
        '|---|---|---|---|---|---|---|---|---|---|---|',
    ]
    for index, screen in enumerate(screens, 1):
        calls = sum(screen.programs.values())
        prims = sum(counts[0] for counts in screen.draws.values())
        runs = sum(counts[1] for counts in screen.draws.values())
        by_dir = defaultdict(int)
        for key, counts in screen.transfers.items():
            by_dir[key[0]] += counts[0]
        lines.append(
            f'| {index} | {screen.label} | {screen.vblanks / 60:.0f} | {len(screen.programs)} | '
            f'{number(screen.per_frame(calls))} | {number(screen.per_frame(prims))} | {len(screen.draws)} | '
            f'{number(screen.per_frame(runs))} | {number(screen.per_frame(by_dir[0]))} | '
            f'{number(screen.per_frame(by_dir[1]))} | {number(screen.per_frame(by_dir[2]))} |')

    lines += ['', '## VU1 programs across screens', '',
              'Each program with the screens it runs on (calls per frame there).', '',
              '| Program (key:entry) | Screens (calls / frame) |', '|---|---|']
    programs = defaultdict(list)
    for index, screen in enumerate(screens, 1):
        for (key, entry), calls in screen.programs.items():
            programs[(key, entry)].append((index, screen.per_frame(calls)))
    for (key, entry), seen in sorted(programs.items(), key=lambda item: (-len(item[1]), item[0])):
        where = ', '.join(f'{index} ({number(rate)})' for index, rate in seen)
        lines.append(f'| `{key}:{entry}` | {where} |')
    if not programs:
        lines.append('| (none recorded) | |')

    for index, screen in enumerate(screens, 1):
        lines += ['', f'## {index}. {screen.label}', '',
                  f'{screen.vblanks} VBlanks ({screen.vblanks / 60:.0f} s).', '']
        if screen.programs:
            lines += ['| VU1 program (key:entry) | Calls | Calls / frame |', '|---|---|---|']
            for (key, entry), calls in sorted(screen.programs.items(), key=lambda item: (-item[1], item[0])):
                lines.append(f'| `{key}:{entry}` | {calls:,} | {number(screen.per_frame(calls))} |')
        else:
            lines.append('No VU1 program ran.')
        lines.append('')
        total = sum(counts[0] for counts in screen.draws.values()) or 1
        draws = sorted(screen.draws.items(), key=lambda item: -item[1][0])
        lines += ['| Class | Path | Primitive | Texture | Blend | Depth | Alpha test | Frame | Prims / frame '
                  '| Runs / frame | Share |', '|---|---|---|---|---|---|---|---|---|---|---|']
        for values, (prims, runs) in draws[:top_draws]:
            kind = dict(zip(DRAW_FIELDS, values))
            lines.append(
                f"| {draw_class(kind)} | {PATH[kind['path']]} | {PRIMITIVES.get(kind['prim'], '?')} | "
                f'{texture_text(kind)} | {blend_text(kind)} | {depth_text(kind)} | {alpha_test_text(kind)} | '
                f'{frame_text(kind)} | {number(screen.per_frame(prims))} | {number(screen.per_frame(runs))} | '
                f'{100 * prims / total:.1f}% |')
        if len(draws) > top_draws:
            rest = sum(counts[0] for _, counts in draws[top_draws:])
            lines.append(f'| {len(draws) - top_draws} more kinds | | | | | | | | {number(screen.per_frame(rest))} '
                         f'| | {100 * rest / total:.1f}% |')
        if not draws:
            lines.append('| (no GS primitives) | | | | | | | | | | |')
        if screen.transfers:
            lines += ['', '| Transfer | Format | Path | Per frame | Pixels / frame |', '|---|---|---|---|---|']
            for values, (count, pixels) in sorted(screen.transfers.items()):
                item = dict(zip(TRANSFER_FIELDS, values))
                lines.append(f"| {TRANSFER_DIRECTION[item['dir']]} | {transfer_format(item)} | {PATH[item['path']]} "
                             f'| {number(screen.per_frame(count))} | {number(screen.per_frame(pixels))} |')
    return '\n'.join(lines) + '\n'


def write_csv(screens, path):
    with open(path, 'w', newline='', encoding='utf-8') as output:
        writer = csv.writer(output)
        writer.writerow(['screen_index', 'screen', 'vblanks', 'record', 'name', 'path', 'primitive', 'texture', 'blend',
                         'depth', 'alpha_test', 'frame', 'count', 'runs_or_pixels', 'per_frame'])
        for index, screen in enumerate(screens, 1):
            base = [index, screen.label, screen.vblanks]
            for (key, entry), calls in sorted(screen.programs.items(), key=lambda item: (-item[1], item[0])):
                writer.writerow(base + ['vu1', f'{key}:{entry}', 'PATH1 (VU1)', '', '', '', '', '', '', calls, '',
                                        f'{screen.per_frame(calls):.3f}'])
            for values, (prims, runs) in sorted(screen.draws.items(), key=lambda item: -item[1][0]):
                kind = dict(zip(DRAW_FIELDS, values))
                writer.writerow(base + ['draw', draw_class(kind), PATH[kind['path']],
                                        PRIMITIVES.get(kind['prim'], '?'), texture_text(kind), blend_text(kind),
                                        depth_text(kind), alpha_test_text(kind), frame_text(kind), prims, runs,
                                        f'{screen.per_frame(prims):.3f}'])
            for values, (count, pixels) in sorted(screen.transfers.items()):
                item = dict(zip(TRANSFER_FIELDS, values))
                writer.writerow(base + ['transfer', TRANSFER_DIRECTION[item['dir']], PATH[item['path']], '',
                                        transfer_format(item), '', '', '', '', count, pixels,
                                        f'{screen.per_frame(count):.3f}'])


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('inputs', nargs='+', help='map.jsonl files or session folders')
    parser.add_argument('--markdown', type=Path, default=ROOT / 'docs/switch/SCREEN-MAP.md')
    parser.add_argument('--csv', type=Path, default=ROOT / 'docs/switch/screen-map.csv')
    parser.add_argument('--top-draws', type=int, default=12, help='draw kinds listed per screen (the rest are summed)')
    options = parser.parse_args(argv)
    paths = list(log_files(options.inputs))
    screens = read_logs(paths)
    sources = [path.parent.name if path.name == 'map.jsonl' else path.name for path in paths]
    options.markdown.parent.mkdir(parents=True, exist_ok=True)
    options.markdown.write_text(markdown(screens, sources, options.top_draws), encoding='utf-8')
    options.csv.parent.mkdir(parents=True, exist_ok=True)
    write_csv(screens, options.csv)
    print(f'{len(screens)} screens from {len(paths)} log(s): {options.markdown}, {options.csv}')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
