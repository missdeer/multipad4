"""Summarize independent #220 baseline sessions; no timing pass/fail gate."""
import csv
from collections import defaultdict
from pathlib import Path
import random
import statistics
import sys


def summarize(values):
    median = statistics.median(values)
    mad = statistics.median(abs(x - median) for x in values)
    # Freeze observed variation before collecting any B/C candidates.
    low = min(min(values), median - 3 * 1.4826 * mad)
    high = max(max(values), median + 3 * 1.4826 * mad)
    rng = random.Random(220)
    medians = sorted(statistics.median(rng.choices(values, k=len(values))) for _ in range(2000))
    return [len(values), median, min(values), max(values), mad, medians[49], medians[1949], low, high]


def main(root):
    metrics = defaultdict(list)
    directories = sorted(p for p in root.iterdir() if p.is_dir() and p.name.isdigit())
    assert len(directories) >= 20, 'Need at least 20 independent sessions.'
    for directory in directories:
        lsp = list(csv.reader((directory / 'lsp.csv').open()))
        deliveries = defaultdict(list)
        for row in lsp[1:]:
            if row[0] == 'delivery':
                deliveries[(row[1], row[3])].append(float(row[5]))
            else:
                assert len(row) == 10, row
                phase, servers = row[0:2]
                for field, index in [('wall_ms', 3), ('cpu_tree_ms', 4), ('threads_tree', 5),
                                     ('private_tree_bytes', 6), ('working_set_tree_bytes', 7)]:
                    metrics[f'lsp_{servers}_{phase}_{field}'].append(float(row[index]))
                if phase == 'batch':
                    metrics[f'lsp_{servers}_batch_messages_s'].append(20 * 500 * int(servers) * 1000 / float(row[3]))
        assert set(deliveries) == {(str(n), str(k)) for n in [1, 3, 8] for k in [1, 500]}
        for (servers, batch), values in deliveries.items():
            assert len(values) == 20
            metrics[f'lsp_{servers}_delivery_{batch}_median_ms'].append(statistics.median(values))
        for source in ['files', 'search', 'cancel-files', 'lsp']:
            resources = list(csv.DictReader((directory / (source+'.csv.resources.csv')).open()))
            for row in resources:
                for field in ['cpu_tree_ms', 'context_switches_observed', 'threads_tree', 'private_tree_bytes', 'working_set_tree_bytes', 'observer_cpu_ms']:
                    metrics[f'resources_{row["workload"]}_{field}'].append(float(row[field]))
        files = list(csv.DictReader((directory / 'files.csv').open()))
        assert len(files) == 4
        for row in files:
            for field in ['total_ms', 'open_ms', 'read_ms', 'validate_ms', 'decode_ms', 'consume_ms',
                          'first_consumer_ms', 'faults', 'cpu_ms']:
                metrics[f'file_{row["encoding"]}_{field}'].append(float(row[field]))
        editors = list(csv.DictReader((directory / 'editor.csv').open()))
        assert len(editors) == 4
        for row in editors:
            for field in ['editable_ms', 'first_content_paint_ms', 'cpu_tree_ms', 'threads_tree', 'private_tree_bytes',
                          'working_set_tree_bytes']:
                metrics[f'editor_{row["kind"]}_{field}'].append(float(row[field]))
        search = list(csv.reader((directory / 'search.csv').open()))
        header = next(i for i, row in enumerate(search) if row[:2] == ['search', 'run'])
        for field, index in [('ui_ms', 2), ('operation_ms', 3), ('retirement_ms', 4)]:
            values = [float(row[index]) for row in search[1:header] if row[0] == 'cancel']
            assert len(values) == 3
            metrics[f'controlled_cancel_{field}'].append(statistics.median(values))
        for row in search[header+1:]:
            data = dict(zip(search[header], row))
            assert 0 <= float(data['wait_fraction']) <= 1
            for field in ['total_ms', 'worker_ms', 'wait_fraction', 'enumerate_ms', 'open_ms', 'read_ms', 'validate_ms',
                          'decode_ms', 'consumer_ms', 'peak_workers', 'peak_queue_bytes', 'sampled_peak_private_bytes',
                          'sampled_peak_working_set']:
                metrics[f'search_{field}'].append(float(data[field]))
        cancellation = list(csv.DictReader((directory / 'cancel-files.csv').open()))
        assert len(cancellation) == 1
        for field, value in cancellation[0].items():
            if field != 'run':
                metrics[f'file_cancel_{field}'].append(float(value))
        plugin = defaultdict(list)
        for line in (directory / 'plugin.txt').read_text().splitlines():
            if line.startswith('sample,'):
                _, kind, _, value = line.split(',')
                plugin[kind].append(float(value))
        assert len(plugin['hover']) == 20 and len(plugin['format_save']) == 15
        for kind, values in plugin.items():
            metrics[f'plugin_{kind}_median_ms'].append(statistics.median(values))
    with (root / 'summary.csv').open('w', newline='') as output:
        writer = csv.writer(output)
        writer.writerow(['metric', 'independent_sessions', 'median', 'min', 'max', 'mad', 'median_ci95_low', 'median_ci95_high', 'baseline_lower', 'baseline_upper'])
        for name, values in sorted(metrics.items()):
            assert len(values) == len(directories), (name, len(values))
            writer.writerow([name, *summarize(values)])
    print(f'Summarized {len(directories)} independent sessions and {len(metrics)} metrics.')


if __name__ == '__main__':
    assert summarize([1, 2, 3])[:5] == [3, 2, 1, 3, 1]
    main(Path(sys.argv[1]))
