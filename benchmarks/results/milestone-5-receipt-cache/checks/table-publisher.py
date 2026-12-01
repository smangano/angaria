#!/usr/bin/env python3
"""Publish complete-cohort receipt-cache tables after all timings and reconstruction.

Preparation does not run this helper. The original CI jobs and successful local
render commands supply raw-reconstruction proof. This helper checks all frozen
populations, proof identities, transferred archive SHA256 values, report counts,
source hashes and published summaries. It does not decompress paired/ordinary
archives again. No run, input, host, layout or workload population is pooled.
"""
import argparse
import csv
import hashlib
import io
import json
import math
import os
from pathlib import Path, PurePosixPath
import re
import shutil
import statistics
import sys

sys.dont_write_bytecode = True
import importlib.util
_common_path = Path(__file__).with_name('angaria-receipt-cache-common.py')
_common_spec = importlib.util.spec_from_file_location('receipt_cache_common', _common_path)
common = importlib.util.module_from_spec(_common_spec)
_common_spec.loader.exec_module(common)

COMMIT = None
PLAN = None
paired_module = None
BEFORE = '1126c47c6b4182c29691ab61b6f4916e37efe9e8'
MILESTONE4 = '9dd8aadf6100fe395fd13bcaaa34b0c50949e348'
BASELINES = {'before': (BEFORE, '0.5.2'), 'milestone4': (MILESTONE4, '0.4.43')}
EXPECTED = {}
BLOCK = 4 * 1024 * 1024


def require(condition, message):
    if not condition:
        raise ValueError(message)


def read_json(text):
    def pairs(items):
        result = {}
        for key, value in items:
            require(key not in result, 'Duplicate JSON key: ' + key)
            result[key] = value
        return result
    def reject(value):
        raise ValueError('Nonfinite JSON value: ' + value)
    def finite(value):
        number = float(value)
        require(math.isfinite(number), 'Nonfinite JSON float')
        return number
    return json.loads(text, object_pairs_hook=pairs, parse_constant=reject, parse_float=finite)


def load(path):
    require(path.is_file() and not path.is_symlink(), 'Missing/nonregular evidence: ' + str(path))
    return read_json(path.read_text())


def digest(path):
    require(path.is_file() and not path.is_symlink(), 'Missing/nonregular payload: ' + str(path))
    result = hashlib.sha256()
    with path.open('rb') as stream:
        for block in iter(lambda: stream.read(BLOCK), b''):
            result.update(block)
    return result.hexdigest()


def relative(value):
    require(type(value) is str and value and '\\' not in value, 'Invalid evidence path')
    path = PurePosixPath(value)
    require(not path.is_absolute() and all(part not in ('', '.', '..') for part in path.parts) and
            path.as_posix() == value, 'Unsafe/noncanonical evidence path: ' + value)
    return Path(*path.parts)


def distribution(values):
    require(values and all(type(value) in (int, float) and math.isfinite(value) for value in values),
            'Invalid finite per-run population')
    return dict(median=statistics.median(values), minimum=min(values), maximum=max(values),
                attempts=list(values), runs=len(values))


def cell(values, scale=1, digits=2):
    row = distribution(values)
    return (f"{row['median'] / scale:,.{digits}f} "
            f"[{row['minimum'] / scale:,.{digits}f}, {row['maximum'] / scale:,.{digits}f}]")


def add_metric(records, cohort, category, case, profile, metric, values, *, revision='', input_index=None):
    records.append(dict(cohort=cohort, category=category, case=case, profile=profile, metric=metric,
                        revision=revision, input=input_index, **distribution(values)))


def proof_checks(stage, cohorts):
    checks = []
    by_name = {row['name']: row for row in cohorts}
    for spec in PLAN['document']['ci_proofs']:
        path = stage / relative(spec['file'])
        run = load(path)
        url = 'https://github.com/smangano/angaria/actions/runs/' + str(spec['run_id'])
        is_failed_probe = spec['role'] == 'probe' and all(row['kind'] == 'failed-probe' for row in cohorts
            if row['name'] in PLAN['probes'] and PLAN['probes'][row['name']]['proof'] == spec['file'])
        require(run.get('headSha') == spec['source_commit'] and run.get('url', '').rstrip('/') == url and run.get('jobs'),
                'Runner proof identity mismatch: ' + spec['file'])
        jobs = {row['name']: row['conclusion'] for row in run['jobs']}
        require(len(jobs) == len(run['jobs']) and set(spec['required_jobs']) <= set(jobs), 'Required runner jobs missing')
        if not is_failed_probe:
            require(run.get('conclusion') == 'success' and all(jobs[name] == 'success' for name in spec['required_jobs']) and
                    all(value in ('success', 'skipped') for value in jobs.values()), 'Required original runner did not succeed')
        checks.append(dict(file=spec['file'], sha256=digest(path), run_id=spec['run_id'], role=spec['role'],
                           url=url, commit=spec['source_commit'], conclusion=run.get('conclusion'), required_jobs=spec['required_jobs']))
    for name, spec in PLAN['probes'].items():
        declaration = load(stage / relative(spec['declaration']))
        cases, attempts = paired_module.plan('ownership')
        require(declaration.get('cases') == cases and declaration.get('attempts') == attempts and
                declaration.get('source_commit', spec['source_commit']) == spec['source_commit'] and
                declaration.get('baseline_commit', BEFORE) == BEFORE and declaration.get('preset', 'ownership') == 'ownership',
                'Probe pre-timing declaration changed: ' + name)
    local_path = stage / relative(PLAN['document']['local_reconstruction'])
    local = load(local_path)
    require(local.get('source_commit', local.get('headSha')) == COMMIT and local.get('conclusion') == 'success', 'Wrong local reconstruction proof')
    rows = local.get('cohorts')
    if type(rows) is dict:
        rows = [dict(value, path=name) for name, value in rows.items()]
    require(type(rows) is list and len(rows) == 1 and rows[0].get('path') == 'macos-m4/before', 'Mac proof must cover its one108 cohort')
    row = rows[0]
    require(row.get('attempts') == 108 and row.get('conclusion') == 'success' and row.get('exit_code', row.get('returncode')) == 0 and
            row.get('command') and digest(stage / relative(row['log'])) == row.get('sha256'), 'Failed/unbound local reconstruction')
    text = (stage / relative(row['log'])).read_text()
    common.verify_local_completion(row['command'], text)
    return checks, dict(file=PLAN['document']['local_reconstruction'], sha256=digest(local_path), source_commit=COMMIT,
                        conclusion='success', cohorts=rows)


def authenticate_sources(root, cohorts):
    checked, historical = {}, []
    for cohort in cohorts:
        if cohort['kind'] == 'failed-probe':
            continue
        historic = cohort['context']['commit'] != COMMIT
        for name, wanted in cohort['context']['sha256'].items():
            # Older probe runtime bytes are archived from their exact source SHA.
            # Shared table/collector Python must still match; no older runtime is
            # silently authenticated using the final candidate's C++ sources.
            if historic and not name.endswith('.py'):
                continue
            path = root / relative(name)
            if path not in checked:
                checked[path] = digest(path)
            require(checked[path] == wanted, 'Frozen source/collector differs: ' + name)
        if historic:
            historical.append(dict(cohort=cohort['name'], source_commit=cohort['context']['commit'],
                                   scope='Shared Python checked; exact older C++ source retained in SHA-specific source snapshot'))
    return dict(source_root=str(root), checked_files=len(checked), historical_probes=historical,
                files={str(path.relative_to(root)): value for path, value in sorted(checked.items())})


def check_distribution(values, count, modern=False):
    require(type(values) is dict and values.get('count') == count, 'Changed quantile population')
    low, high = ('minimum_ns', 'maximum_ns') if modern else ('min_ns', 'max_ns')
    sequence = [values[low], values['p50_ns']]
    if 'p95_ns' in values:
        sequence.append(values['p95_ns'])
    if values.get('p99_ns') is not None:
        sequence.append(values['p99_ns'])
    if values.get('p999_ns') is not None:
        sequence.append(values['p999_ns'])
    sequence.append(values[high])
    require(all(type(number) is int and number >= 0 for number in sequence) and sequence == sorted(sequence),
            'Invalid per-run quantile order/value')
    require((values.get('p99_ns') is not None) == (modern or count >= 10000), 'Unsupported tail claim')
    require((values.get('p999_ns') is not None) == (count >= 100000), 'Unsupported p99.9 claim')


def preflight(stage, name, paired, source, ordinary):
    path = stage / relative(name)
    manifest = load(path / 'manifest.json')
    probe = PLAN['probes'].get(name)
    expected_head = common.head_for(PLAN, name)
    complete = manifest.get('complete') is True and manifest.get('failures') == []
    require(complete or probe is not None, 'Incomplete/failed final population: ' + name)
    suffix = name.split('/')[-1]
    if probe and not complete:
        cases, attempts = paired.plan('ownership')
        require(manifest.get('cases') == cases and manifest.get('attempts') == attempts, 'Changed failed-probe plan')
        return dict(name=name, kind='failed-probe', path=path, manifest=manifest, reports=[], context=manifest.get('runner_source'))
    if suffix in BASELINES:
        kind = 'paired'
        cases, attempts = paired.plan('ownership' if probe else 'closeout')
        baseline, base_version = BASELINES[suffix]
        require(manifest.get('format') == 1 and manifest.get('suite') == ('paired-public-ownership' if probe else 'paired-public-closeout') and
                manifest['runner_source']['commit'] == expected_head and
                manifest['revisions']['base']['source']['commit'] == baseline and
                manifest['revisions']['base']['source']['version'] == base_version and
                manifest['revisions']['head']['source']['commit'] == expected_head and
                manifest['revisions']['head']['source']['version'] == '0.5.2', 'Wrong paired baseline/HEAD context: ' + name)
        context = manifest['runner_source']
    elif suffix == 'ordinary':
        kind = 'ordinary'
        cases, attempts = ordinary.plan(False, 'public-send')
        require(manifest.get('format') == 1 and manifest.get('runtime') == 'public-send' and manifest.get('smoke') is False,
                'Wrong ordinary-send workload')
        context = manifest['source']
    else:
        require(suffix == 'multi', 'Unknown frozen cohort')
        kind = 'smoke' if name.split('/')[0].endswith('-smoke') else 'multi'
        options = dict(inputs=[1, 2] if kind == 'smoke' else [1, 2, 4, 8], layouts=['distinct', 'shared'],
                       rotations=1 if kind == 'smoke' else 3, messages=32 if kind == 'smoke' else 16384,
                       warmup=8 if kind == 'smoke' else 4096, payload_bytes=64, ring_slots=8, budget_ms=60000)
        require(manifest.get('format') == 'angaria-source-selection-v1' and manifest.get('smoke') == (kind == 'smoke') and
                manifest.get('plan_options') == options, 'Wrong Source population: ' + name)
        cases, attempts = source.plan(**options)
        context = manifest['source']
    require(context.get('commit') == expected_head and context.get('version') == '0.5.2', 'Wrong frozen HEAD: ' + name)
    require(manifest['cases'] == cases and manifest['attempts'] == attempts and len(attempts) == EXPECTED[name],
            'Frozen case/order/attempt population changed: ' + name)
    if probe and not complete:
        return dict(name=name, kind='failed-probe', path=path, manifest=manifest, reports=[], context=context)
    reports = [read_json(line) for line in (path / 'reports.jsonl').read_text().splitlines()]
    require(len(reports) == len(attempts), 'Missing/extra report: ' + name)
    for request, row in zip(attempts, reports):
        require(row.get('status') == 'complete' and all(row.get(key) == value for key, value in request.items()),
                'Missing/changed/failed/reordered planned attempt: ' + name)
        case = cases[request['case']]
        if kind in ('multi', 'smoke'):
            count, measured = case['inputs'], case['messages']
            require((row['accepted'], row['delivered'], row['pending'], row['acknowledgments'], row['warmup_delivered']) ==
                    (count * measured, count * measured, 0, count * measured if request['profile'].endswith('required') else 0,
                     count * case['warmup']), 'Changed Source coverage/ACK counts')
            require(row['case_values'] == case and len(row['per_input']) == count, 'Changed Source input dimensions')
            for index, entry in enumerate(row['per_input']):
                require(entry['input'] == index and entry['delivered'] == measured, 'Changed input identity/count')
                check_distribution(entry['delivery'], measured, modern=True)
                if request['profile'].endswith('required'):
                    check_distribution(entry['acknowledgment'], measured, modern=True)
                else:
                    require('acknowledgment' not in entry, 'ACK data in acknowledgment-free profile')
        else:
            measured = case['messages'] - case['warmup_messages']
            require((row['accepted'], row['delivered'], row['pending'], row['acknowledged'], row['measured_count'], row['warmup_messages']) ==
                    (case['messages'], case['messages'], 0, case['messages'] if request['profile'] in ordinary.ipc.ACKNOWLEDGED_PROFILES else 0,
                     measured, case['warmup_messages']), 'Changed one-input coverage/ACK counts')
            require(row['rates']['measured_completed_per_second'] == measured * 1e9 / row['windows']['measured_elapsed_ns'],
                    'Changed one-input completion-rate arithmetic')
            for values in row['metrics'].values():
                check_distribution(values, measured)
    expected_raw = {'raw/attempt-%04d.tar.gz' % row['attempt'] for row in attempts}
    require(set(manifest['raw_sha256']) == expected_raw and
            {str(raw.relative_to(path)) for raw in (path / 'raw').glob('attempt-*.tar.gz')} == expected_raw,
            'Missing/extra transferred raw archive: ' + name)
    require(all((path / raw).is_file() and not (path / raw).is_symlink() for raw in expected_raw), 'Missing raw evidence')
    return dict(name=name, kind=kind, path=path, manifest=manifest, reports=reports, context=context)


def paired_tables(lines, records, label, reports, manifest, owner):
    # The collector verifies summary/CSV if they exist and independently checks
    # six adjacent BASE/HEAD pairs for each case/profile; raw values remain kept.
    owner.verify_summary(Path(manifest['_path']), reports, {k: v for k, v in manifest.items() if k != '_path'}, required=True)
    baseline = manifest['revisions']['base']['source']
    head = manifest['revisions']['head']['source']
    lines += ['Historical one-input ID/send/status workload. Six runs per revision/profile/case; '
              '16,384 measured + 4,096 warmup, H=8,192, K=8. '
              f"BASE={baseline['version']} (`{baseline['commit']}`), HEAD={head['version']} (`{head['commit']}`). "
              'Each percentage is the median/full range of the six same-round HEAD/BASE changes; '
              'it is not the ratio of unpaired medians.', '']
    metrics = [('completed_per_second', 'Completed throughput (K messages/s)', 1000,
                lambda row: row['rates']['measured_completed_per_second']),
               ('delivery_p50_ns', 'Delivery p50 (microseconds)', 1000,
                lambda row: row['metrics']['logical_start_to_delivery_ns']['p50_ns']),
               ('delivery_p99_ns', 'Delivery p99 (microseconds)', 1000,
                lambda row: row['metrics']['logical_start_to_delivery_ns']['p99_ns']),
               ('acknowledgment_p50_ns', 'Processing acknowledgment p50 (microseconds)', 1000,
                lambda row: row['metrics']['logical_start_to_acknowledgment_ns']['p50_ns']),
               ('acknowledgment_p99_ns', 'Processing acknowledgment p99 (microseconds)', 1000,
                lambda row: row['metrics']['logical_start_to_acknowledgment_ns']['p99_ns'])]
    for metric, title, scale, value in metrics:
        lines += [title, '', '| Case | Profile | BASE median [min, max] | HEAD median [min, max] | Paired HEAD change % [min, max] | Worse pairs / 6 |',
                  '| --- | --- | ---: | ---: | ---: | ---: |']
        for case in manifest['cases']:
            for profile in owner.PROFILES:
                if metric.startswith('acknowledgment_') and profile not in owner.ipc.ACKNOWLEDGED_PROFILES:
                    continue
                selected = [row for row in reports if row['case'] == case and row['profile'] == profile]
                require(len(selected) == 12, 'Expected six complete BASE/HEAD pairs')
                base = [value(row) for row in selected if row['revision'] == 'base']
                head = [value(row) for row in selected if row['revision'] == 'head']
                changes = []
                for round_number in range(1, 7):
                    pair = {row['revision']: value(row) for row in selected if row['round'] == round_number}
                    require(set(pair) == {'base', 'head'} and pair['base'] > 0, 'Invalid matched metric denominator')
                    changes.append((pair['head'] / pair['base'] - 1) * 100)
                worse = sum(change < 0 if metric == 'completed_per_second' else change > 0 for change in changes)
                lines.append(f'| {case} | {profile} | {cell(base, scale)} | {cell(head, scale)} | {cell(changes)} | {worse} |')
                for revision, values in (('base', base), ('head', head)):
                    add_metric(records, label, 'paired-control', case, profile, metric, values, revision=revision)
                add_metric(records, label, 'paired-control-change', case, profile, metric + '_percent', changes)
        lines += ['']
    lines += ['A throughput decrease or latency increase is a regression direction. Mixed-sign paired ranges show variation; '
              'these six pairs are not a confidence interval or an endurance test.', '']


def multi_tables(lines, records, label, reports, manifest, source):
    source.publish_summary(Path(manifest['_path']), {k: v for k, v in manifest.items() if k != '_path'}, reports, compare=True)
    lines += ['Multi-input workload: 64-byte messages, 16,384 measured + 4,096 live warmup per input; '
              'K=8, equal priorities, three cyclic profile rotations. This is separate from the historical '
              'ID/send/status control and the earlier ordinary-send full matrix. Aggregate completion uses common T0. '
              'Per-input quantiles remain separate and are never pooled.', '']
    for layout in ('distinct', 'shared'):
        lines += [f'Layout: **{layout}** producers', '', 'Completed throughput (K messages/s)', '',
                  '| Inputs | Profile | Median [min, max] | Runs |', '| ---: | --- | ---: | ---: |']
        for count in (1, 2, 4, 8):
            case = next(name for name, dims in manifest['cases'].items() if dims['layout'] == layout and dims['inputs'] == count)
            for profile in source.PROFILES:
                selected = [row for row in reports if row['case'] == case and row['profile'] == profile]
                require(len(selected) == 3, 'Expected three complete multi-input attempts')
                values = [row['completed_per_second'] for row in selected]
                lines.append(f'| {count} | {profile} | {cell(values, 1000)} | 3 |')
                add_metric(records, label, 'multi-input-' + layout, case, profile, 'aggregate_completed_per_second', values)
        lines += ['', 'Per-input delivery latency (microseconds). Each cell contains the median [minimum, maximum] '
                  'of three run-specific quantiles; input numbers are zero based.', '',
                  '| Inputs / input | Profile | p50 | p99 | ACK p50 | ACK p99 |',
                  '| --- | --- | ---: | ---: | ---: | ---: |']
        for count in (1, 2, 4, 8):
            case = next(name for name, dims in manifest['cases'].items() if dims['layout'] == layout and dims['inputs'] == count)
            for profile in source.PROFILES:
                selected = [row for row in reports if row['case'] == case and row['profile'] == profile]
                for index in range(count):
                    inputs = [row['per_input'][index] for row in selected]
                    require(all(row['input'] == index and row['delivered'] == 16384 and row['delivery']['count'] == 16384
                                for row in inputs), 'Per-input population changed')
                    p50, p99 = ([row['delivery'][key] for row in inputs] for key in ('p50_ns', 'p99_ns'))
                    ack50 = [row['acknowledgment']['p50_ns'] for row in inputs] if profile.endswith('required') else None
                    ack99 = [row['acknowledgment']['p99_ns'] for row in inputs] if ack50 is not None else None
                    lines.append(f'| {count} / {index} | {profile} | {cell(p50, 1000)} | {cell(p99, 1000)} | '
                                 f'{cell(ack50, 1000) if ack50 is not None else "—"} | '
                                 f'{cell(ack99, 1000) if ack99 is not None else "—"} |')
                    for name, values in (('delivery_p50_ns', p50), ('delivery_p99_ns', p99),
                                         ('acknowledgment_p50_ns', ack50), ('acknowledgment_p99_ns', ack99)):
                        if values is not None:
                            add_metric(records, label, 'multi-input-' + layout, case, profile, name, values, input_index=index)
        lines += ['']


def ordinary_tables(lines, records, label, reports, manifest, qualification):
    lines += ['Ordinary public-send full matrix; status lookup occurs only for uncertain sends. '
              'Each named workload stays separate. Six runs per core case/profile, three for long-64. '
              'Cells show median [minimum, maximum] of per-run metrics.', '',
              '| Case | Profile | Measured/run | Runs | Completed K/s | Delivery p50 µs | Delivery p99 µs |',
              '| --- | --- | ---: | ---: | ---: | ---: | ---: |']
    for case, dims in manifest['cases'].items():
        count = dims['messages'] - dims['warmup_messages']
        for profile in qualification.PUBLIC_SEND_PROFILES:
            selected = [row for row in reports if row['case'] == case and row['profile'] == profile]
            require(len(selected) == (3 if case == 'long-64' else 6) and
                    all(row['measured_count'] == count for row in selected), 'Ordinary-send population changed')
            rate = [row['rates']['measured_completed_per_second'] for row in selected]
            p50 = [row['metrics']['logical_start_to_delivery_ns']['p50_ns'] for row in selected]
            p99 = [row['metrics']['logical_start_to_delivery_ns']['p99_ns'] for row in selected]
            lines.append(f'| {case} | {profile} | {count:,} | {len(selected)} | {cell(rate, 1000)} | '
                         f'{cell(p50, 1000)} | {cell(p99, 1000)} |')
            for name, values in (('completed_per_second', rate), ('delivery_p50_ns', p50), ('delivery_p99_ns', p99)):
                add_metric(records, label, 'ordinary-send', case, profile, name, values)
    lines += ['']


def extra_cohorts(stage):
    result = []
    for path in sorted(stage.rglob('manifest.json')):
        manifest = load(path)
        if type(manifest) is not dict or 'attempts' not in manifest or 'raw_sha256' not in manifest:
            continue
        name = path.parent.relative_to(stage).as_posix()
        if name in EXPECTED or name in PLAN['retained']:
            continue
        require(manifest.get('complete') is not True or manifest.get('failures'),
                'Unplanned completed population needs a separate declared plan: ' + name)
        hashes = []
        for raw, wanted in manifest['raw_sha256'].items():
            actual = digest(path.parent / relative(raw))
            require(actual == wanted, 'Failed-extra raw archive hash mismatch')
            hashes.append(dict(path=raw, sha256=actual))
        indexed={row['path'] for row in hashes}
        unindexed=[]
        for raw_path in sorted((path.parent/'raw').glob('attempt-*.tar.gz')):
            raw_name=raw_path.relative_to(path.parent).as_posix()
            if raw_name not in indexed:
                unindexed.append(dict(path=raw_name,sha256=digest(raw_path),bytes=raw_path.stat().st_size))
        in_flight=[]
        attempt_root=path.parent/'attempt'
        if attempt_root.is_dir():
            for item in sorted(attempt_root.rglob('*')):
                if item.is_file():
                    require(not item.is_symlink(),'Nonregular interrupted-attempt evidence')
                    in_flight.append(dict(path=item.relative_to(path.parent).as_posix(),bytes=item.stat().st_size,sha256=digest(item)))
        ids=[]
        for item in [*hashes,*unindexed]:
            match=re.fullmatch(r'raw/attempt-([0-9]+)\.tar\.gz',item['path'])
            if match:ids.append(int(match[1]))
        prefix=bool(ids) and sorted(ids)==list(range(1,max(ids)+1))
        next_ordinal=(max(ids)+1) if prefix and in_flight and max(ids)<len(manifest['attempts']) else None
        context=(manifest.get('revisions',{}).get('head',{}).get('source') or manifest.get('source') or {})
        result.append(dict(path=name, complete=manifest.get('complete') is True,
                           failures=manifest.get('failures', []), manifest_sha256=digest(path), raw=hashes, unindexed_raw=unindexed,
                           planned_attempts=len(manifest['attempts']), source_commit=context.get('commit'),
                           archived_attempts=len(hashes)+len(unindexed), in_flight_attempt_count=1 if in_flight else 0,
                           in_flight_ordinal=next_ordinal, in_flight_files=in_flight,
                           treatment='Preserved separately; failed/incomplete population is not headline evidence'))
    return result


def publish_outputs(stage, outputs):
    # Every population/hash/summary check has finished before this first write.
    staging = stage / 'checks' / '.table-publication.partial'
    require(not staging.exists(), 'Inspect an existing partial publication before retrying')
    for name, text in outputs.items():
        target = stage / relative(name)
        if target.exists() or target.is_symlink():
            require(not target.is_symlink() and target.is_file() and target.read_text() == text,
                    'Refusing to replace a different table/audit: ' + name)
    staging.mkdir()
    created = []
    try:
        for name, text in outputs.items():
            path = staging / relative(name)
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(text)
        for name in sorted(outputs, key=lambda name: (name == 'checks/transferred-evidence-audit.json', name)):
            source, target = staging / relative(name), stage / relative(name)
            target.parent.mkdir(parents=True, exist_ok=True)
            if not target.exists():
                os.link(source, target)
                created.append(target)
    except BaseException:
        for path in reversed(created):
            path.unlink()
        raise
    else:
        shutil.rmtree(staging)


def main():
    global COMMIT, PLAN, EXPECTED, paired_module
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--stage', type=Path, default=Path('/tmp/angaria-receipt-cache-stage'))
    parser.add_argument('--plan', type=Path)
    parser.add_argument('--source-commit')
    parser.add_argument('--source-root', type=Path, help='Operational checkout override; exact frozen hashes still required')
    options = parser.parse_args()
    stage = options.stage.resolve()
    PLAN = common.load_plan(options.plan or stage / 'checks/study-plan.json', options.source_commit)
    COMMIT, EXPECTED = PLAN['head'], PLAN['expected']
    root = (options.source_root or Path(PLAN['document']['source_root'])).resolve()
    require(stage.is_dir() and root.is_dir(), 'Missing frozen stage/source checkout')
    require(sum(EXPECTED.values()) == PLAN['planned_attempts'], 'Internal frozen population mismatch')
    sys.path.insert(0, str(root / 'benchmarks'))
    import ownership_performance as paired
    paired_module = paired
    import source_selection_study as source
    import run_end_to_end as ordinary
    # Preflight all populations first, then source/proofs and all transferred
    # hashes. A partial data set never produces even one host's table output.
    cohorts = [preflight(stage, name, paired, source, ordinary) for name in EXPECTED]
    runner_checks, local_check = proof_checks(stage, cohorts)
    frozen = authenticate_sources(root, cohorts)
    retained_rows = common.validate_retained(stage, PLAN, paired, source)
    historical_equivalences=common.validate_historical_equivalences(stage, PLAN)
    extras = extra_cohorts(stage)
    audit_rows = []
    for cohort in cohorts:
        path, manifest = cohort['path'], cohort['manifest']
        for raw, wanted in manifest['raw_sha256'].items():
            require(re.fullmatch(r'[0-9a-f]{64}', wanted) is not None and digest(path / relative(raw)) == wanted,
                    'Transferred archive SHA256 mismatch: ' + cohort['name'] + '/' + raw)
        # Compare regenerated compact summaries with their originals. Metrics
        # use reports already reconstructed by the original successful runner.
        if cohort['kind'] == 'paired':
            paired.verify_summary(path, cohort['reports'], manifest, required=True)
        elif cohort['kind'] in ('multi', 'smoke'):
            source.publish_summary(path, manifest, cohort['reports'], compare=True)
        elif cohort['kind'] == 'ordinary':
            import end_to_end_report as ordinary_report
            require((path / 'qualification-summary.json').is_file() and (path / 'comparison.csv').is_file(),
                    'Missing originally rendered ordinary-send summary/table')
            ordinary_report.verify_summaries(path, cohort['reports'], manifest)
        audit_rows.append(dict(path=cohort['name'], kind=cohort['kind'], attempts=len(manifest['attempts']),
                               manifest_sha256=digest(path / 'manifest.json'), reports_sha256=digest(path / 'reports.jsonl') if (path / 'reports.jsonl').is_file() else None,
                               all_raw_sha256_verified=True, complete=cohort['kind'] != 'failed-probe', failures=manifest.get('failures', []),
                               source_commit=common.head_for(PLAN, cohort['name']), raw_archives=len(manifest['raw_sha256'])))
    require(sum(row['attempts'] for row in audit_rows) == PLAN['planned_attempts'], 'Not every declared attempt plan was retained')
    audit = dict(format='angaria-receipt-cache-transferred-evidence-v1', measurement_commit=COMMIT,
                 baseline_commits={key: dict(commit=value[0], version=value[1]) for key, value in BASELINES.items()},
                 planned_attempts=PLAN['planned_attempts'], final_planned_attempts=484,
                 retained_planned_attempts=PLAN['retained_planned_attempts'], archival_planned_attempts=PLAN['archival_planned_attempts'],
                 historical_equivalences=historical_equivalences, retained_cohorts=retained_rows, retained_attempts=sum(row['raw_archives'] for row in retained_rows),
                 authenticated_complete_attempts=sum(row['attempts'] for row in audit_rows if row['complete']),
                 study_plan_sha256=PLAN['sha256'], study_plan=PLAN['document'], frozen_source=frozen,
                 raw_reconstruction_checks=runner_checks, local_reconstruction=local_check,
                 publisher_sha256=digest(Path(__file__)), cohorts=audit_rows, additional_failed_cohorts=extras,
                 declared_cohort_count=len(audit_rows)+len(retained_rows), observed_cohort_count=len(audit_rows)+len(retained_rows)+len(extras),
                 observed_attempt_archives=sum(row['raw_archives'] for row in [*audit_rows,*retained_rows])+sum(row['archived_attempts'] for row in extras),
                 in_flight_attempts=sum(row['in_flight_attempt_count'] for row in extras),
                 in_flight_files=sum(len(row['in_flight_files']) for row in extras),
                 interpretation='Original runner reconstructed raw evidence; this publication pass verified every transferred archive SHA and regenerated tables without repeating decompression.')
    outputs = {}
    for host in dict.fromkeys(name.split('/')[0] for name in EXPECTED):
        host_heads = {common.head_for(PLAN, name) for name in EXPECTED if name.split('/')[0] == host}
        require(len(host_heads) == 1, 'One host table cannot mix measured candidates')
        host_head = next(iter(host_heads))
        lines = ['# Step 5.2 Receipt-cache complete-cohort tables: ' + host, '',
                 'This host cohort measured implementation `' + host_head + '`; final selected candidate is `' + COMMIT + '`. Each paired control below identifies its own exact baseline and framework version. '
                 'Original collection/render commands independently reconstructed raw evidence. Every transferred archive then passed SHA256 verification '
                 'against its original manifest before these tables were generated. No attempt or outlier is removed. Brackets are full observed ranges, '
                 'not confidence intervals. Inputs, runs, hosts, layouts and workload families stay separate. Angaria records replay and optionally '
                 'processing acknowledgments; nanomsg provides neither.', '']
        records = []
        for cohort in cohorts:
            name, kind = cohort['name'], cohort['kind']
            if name.split('/')[0] != host:
                continue
            manifest, reports = cohort['manifest'], cohort['reports']
            lines += ['## ' + name, '', manifest.get('host_label', 'Retained development probe'), '', f"Planned attempts: **{len(manifest['attempts'])}**; complete-population metrics: **{kind != 'failed-probe'}**.", '']
            wrapped = dict(manifest, _path=str(cohort['path']))
            if kind == 'paired':
                paired_tables(lines, records, name, reports, wrapped, paired)
            elif kind == 'multi':
                multi_tables(lines, records, name, reports, wrapped, source)
            elif kind == 'ordinary':
                ordinary_tables(lines, records, name, reports, wrapped, ordinary)
            elif kind == 'failed-probe':
                lines += ['Declared development probe failed or remained incomplete. Every available attempt is retained; no performance headline is calculated.', '']
            else:
                lines += ['Correctness smoke only: all 20 retained/reconstructed attempts verified. No latency-tail or throughput headline is reported.', '']
        outputs[host + '/TABLES.md'] = '\n'.join(lines) + '\n'
        outputs[host + '/table-data.json'] = json.dumps(records, indent=2, sort_keys=True, allow_nan=False) + '\n'
        stream = io.StringIO(newline='')
        fields = ('cohort', 'category', 'case', 'profile', 'revision', 'input', 'metric', 'runs', 'median', 'minimum', 'maximum', 'attempts')
        writer = csv.DictWriter(stream, fieldnames=fields, lineterminator='\n')
        writer.writeheader()
        for row in records:
            writer.writerow(dict(row, attempts=json.dumps(row['attempts'], separators=(',', ':'))))
        outputs[host + '/tables.csv'] = stream.getvalue()
        outputs[host + '/table-audit.json'] = json.dumps(dict(audit, cohorts=[row for row in audit_rows if row['path'].split('/')[0] == host]),
                                                        indent=2, sort_keys=True, allow_nan=False) + '\n'
    outputs['checks/table-publisher.py'] = Path(__file__).read_text()
    outputs['checks/angaria-receipt-cache-common.py'] = _common_path.read_text()
    outputs['checks/transferred-evidence-audit.json'] = json.dumps(audit, indent=2, sort_keys=True, allow_nan=False) + '\n'
    publish_outputs(stage, outputs)
    print('Verified transferred hashes and complete final484; retained every declared probe separately:', PLAN['planned_attempts'], 'planned attempts.')


if __name__ == '__main__':
    try:
        main()
    except Exception as error:
        raise SystemExit('No qualified table publication: ' + str(error))
