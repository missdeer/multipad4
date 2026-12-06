"""Summarize independent paired LSP sessions using #220's frozen statistics."""
import csv
from collections import defaultdict
from pathlib import Path
import statistics
import sys
from summarize_async_baseline import summarize


def main(root, coroutine=False):
    metrics = defaultdict(list)
    sessions = sorted(p for p in root.iterdir() if p.is_dir() and p.name.isdigit())
    assert len(sessions) >= 20
    for session in sessions:
        for backend in (('callback', 'coroutine') if coroutine else ('synchronous', 'callback')):
            directory = session / backend
            deliveries = defaultdict(list)
            for row in list(csv.reader((directory / 'lsp.csv').open()))[1:]:
                if row[0] == 'delivery':
                    deliveries[(row[1], row[3])].append(float(row[5]))
                else:
                    assert len(row) == 10
                    phase, servers = row[:2]
                    for field, index in [('wall_ms', 3), ('cpu_tree_ms', 4), ('threads_tree', 5),
                                         ('private_tree_bytes', 6), ('working_set_tree_bytes', 7)]:
                        metrics[backend, f'lsp_{servers}_{phase}_{field}'].append(float(row[index]))
                    if phase == 'batch':
                        metrics[backend, f'lsp_{servers}_batch_messages_s'].append(10000 * int(servers) * 1000 / float(row[3]))
            assert set(deliveries) == {(str(n), str(k)) for n in (1, 3, 8) for k in (1, 500)}
            for (servers, batch), values in deliveries.items():
                assert len(values) == 20
                metrics[backend, f'lsp_{servers}_delivery_{batch}_median_ms'].append(statistics.median(values))
            for row in csv.DictReader((directory / 'lsp.resources.csv').open()):
                for field in ('cpu_tree_ms', 'context_switches_observed', 'threads_tree', 'private_tree_bytes', 'working_set_tree_bytes', 'observer_cpu_ms'):
                    metrics[backend, f'resources_{row["workload"]}_{field}'].append(float(row[field]))
            plugin = defaultdict(list)
            for line in (directory / 'plugin.txt').read_text().splitlines():
                if line.startswith('sample,'):
                    _, kind, _, value = line.split(',')
                    plugin[kind].append(float(value))
            assert len(plugin['hover']) == 20 and len(plugin['format_save']) == 15
            for kind, values in plugin.items():
                metrics[backend, f'plugin_{kind}_median_ms'].append(statistics.median(values))
        if coroutine:
            micro = dict(csv.reader((session / 'micro.csv').open()))
            assert micro.pop('lifetime_interleavings') == 'passed'
            for key, value in micro.items():
                metrics['coroutine', 'micro_' + key].append(float(value))
    with (root / 'summary.csv').open('w', newline='') as output:
        writer = csv.writer(output)
        writer.writerow(['backend', 'metric', 'sessions', 'median', 'min', 'max', 'mad', 'ci95_low', 'ci95_high', 'band_low', 'band_high'])
        for (backend, metric), values in sorted(metrics.items()):
            assert len(values) == len(sessions), (backend, metric, len(values))
            writer.writerow([backend, metric, *summarize(values)])
    print(f'{len(sessions)} pairs; {len(metrics)} backend/metric combinations')


if __name__ == '__main__':
    assert summarize([1, 2, 3])[:5] == [3, 2, 1, 3, 1]
    main(Path(sys.argv[1]), '--coroutine' in sys.argv[2:])
