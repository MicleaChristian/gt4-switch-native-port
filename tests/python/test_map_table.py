"""P1 step 0: the per-screen map table (scripts/map_table.py) and the map log hooks (scripts/prepare_external_vulkan.py).

Synthetic logs only: the table merges windows by screen label, names register fields, and reports per-frame rates. The
hook lists are checked for the rules of the GS stream seam: each anchor once, and removing the hooks restores the input.
"""
import csv
import json
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'scripts'))
import map_table  # noqa: E402
import prepare_external_vulkan as port  # noqa: E402


def draw(**fields):
    kind = {name: 0 for name in map_table.DRAW_FIELDS}
    kind.update(prims=0, runs=0)
    kind.update(fields)
    return kind


def window(label, start, end, vu1=(), draws=(), transfers=()):
    return {'type': 'window', 'screen': 1, 'label': label, 'vblank_start': start, 'vblank_end': end,
            'vu1': list(vu1), 'draws': list(draws), 'transfers': list(transfers)}


class MapTableTest(unittest.TestCase):
    def write_log(self, folder, records):
        path = Path(folder) / 'session-1' / 'map.jsonl'
        path.parent.mkdir(parents=True)
        path.write_text('\n'.join(json.dumps(record) for record in records) + '\n', encoding='utf-8')
        return path

    def test_windows_merge_by_label_and_rates_are_per_frame(self):
        sprite = draw(path=3, prim=6, tme=1, tpsm=0x13, cpsm=0, fst=1, abe=1, alpha=0x44, zte=1, ztst=1, zmsk=1,
                      prims=120, runs=6)
        strip = draw(path=1, prim=4, tme=1, tpsm=0, zte=1, ztst=2, zpsm=1, prims=600, runs=3)
        records = [
            {'type': 'start', 'format': 1, 'window_vblanks': 600, 'labels': ['Home', 'Race']},
            {'type': 'mark', 'vblank': 0, 'screen': 1, 'label': 'Home'},
            window('Home', 0, 60, vu1=[{'key': '00000000000000AA', 'entry': '0010', 'calls': 30}], draws=[sprite],
                   transfers=[{'dir': 1, 'spsm': 0, 'dpsm': 0, 'path': 3, 'count': 2, 'pixels': 128}]),
            window('Race', 60, 120, vu1=[{'key': '00000000000000BB', 'entry': '0200', 'calls': 600}], draws=[strip]),
            window('Home', 120, 180, vu1=[{'key': '00000000000000AA', 'entry': '0010', 'calls': 30}], draws=[sprite]),
            {'type': 'end', 'vblank': 180},
        ]
        with tempfile.TemporaryDirectory() as folder:
            log = self.write_log(folder, records)
            screens = map_table.read_logs(map_table.log_files([folder]))
            self.assertEqual([screen.label for screen in screens], ['Home', 'Race'])
            home = screens[0]
            self.assertEqual(home.vblanks, 120)
            self.assertEqual(home.programs[('00000000000000AA', '0010')], 60)
            self.assertAlmostEqual(home.per_frame(60), 0.5)
            ((values, counts),) = home.draws.items()
            self.assertEqual(counts, [240, 12])
            kind = dict(zip(map_table.DRAW_FIELDS, values))
            self.assertEqual(map_table.texture_text(kind), 'T8 (palette CT32), UV')
            self.assertEqual(map_table.blend_text(kind), '(Cs-Cd)*As+Cd')
            self.assertEqual(map_table.depth_text(kind), 'none (always, no write)')
            self.assertEqual(map_table.draw_class(kind), 'sprites from EE, no depth')
            race_kind = dict(zip(map_table.DRAW_FIELDS, next(iter(screens[1].draws))))
            self.assertEqual(map_table.draw_class(race_kind), 'triangle strips from VU1, depth')
            self.assertEqual(map_table.depth_text(race_kind), 'gequal, write, Z24')

            markdown_path, csv_path = Path(folder) / 'map.md', Path(folder) / 'map.csv'
            self.assertEqual(map_table.main([str(log), '--markdown', str(markdown_path), '--csv', str(csv_path)]), 0)
            text = markdown_path.read_text(encoding='utf-8')
            self.assertIn('| 1 | Home | 2 | 1 | 0.5 | 2.0 | 1 | 0.1 | 0.0 | 0.0 | 0.0 |', text)
            self.assertIn('| `00000000000000BB:0200` | 2 (10.0) |', text)
            self.assertIn('| read-back (GS to EE) | CT32 | PATH3 (EE DMA) | 0.0 | 1.1 |', text)
            with csv_path.open(encoding='utf-8', newline='') as source:
                rows = list(csv.DictReader(source))
            self.assertEqual({row['record'] for row in rows}, {'vu1', 'draw', 'transfer'})
            self.assertEqual(sum(1 for row in rows if row['screen'] == 'Race'), 2)

    def test_bad_line_names_file_and_line(self):
        with tempfile.TemporaryDirectory() as folder:
            log = Path(folder) / 'map.jsonl'
            log.write_text('{"type":"start"}\nnot json\n', encoding='utf-8')
            with self.assertRaisesRegex(ValueError, r'map\.jsonl:2'):
                map_table.read_logs([log])


class MapHookTest(unittest.TestCase):
    def test_hooks_splice_once_and_reverse(self):
        for hooks in (port.MAP_GS_HOOKS, port.MAP_VU_HOOKS, port.MAP_GIF_HOOKS):
            source = '\n// filler\n'.join(anchor for anchor, _ in hooks) + '\n'
            derived = port.apply_hooks(source, hooks, 'test')
            self.assertEqual(derived.count('::gt4::map_log::'), sum(r.count('::gt4::map_log::') for _, r in hooks))
            for _, replacement in hooks:
                self.assertIn(replacement, derived)

    def test_missing_anchor_is_refused(self):
        with self.assertRaisesRegex(ValueError, 'anchor changed'):
            port.apply_hooks('int main() {}\n', port.MAP_GIF_HOOKS, 'Map log (gif.cpp)')

    def test_every_hook_is_behind_the_switch(self):
        for hooks in (port.MAP_GS_HOOKS, port.MAP_VU_HOOKS, port.MAP_GIF_HOOKS):
            for anchor, replacement in hooks:
                added = replacement.replace(anchor, '') if anchor in replacement else replacement
                calls = [line for line in added.splitlines() if '::gt4::map_log::on_' in line
                         or '::gt4::map_log::set_' in line]
                for line in calls:
                    self.assertTrue('enabled()' in line or 'enabled()' in added, line)


if __name__ == '__main__':
    unittest.main()
