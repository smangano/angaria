"""Shared private publication plan; loading it performs no I/O or measurement."""
import hashlib
import json
from pathlib import Path, PurePosixPath
import re

STUDY = 'milestone-5-reader-progress'
BEFORE = '84a0232ee78d0d36eb4b118a5164b16334c7c882'
MILESTONE4 = '9dd8aadf6100fe395fd13bcaaa34b0c50949e348'
BASELINES = {'before': {'commit': BEFORE, 'version': '0.5.2'},
             'milestone4': {'commit': MILESTONE4, 'version': '0.4.43'}}
FINAL = {'linux-x86_64/before':108, 'linux-x86_64/milestone4':108,
         'linux-x86_64/ordinary':207, 'linux-x86_64/multi':120,
         'macos-m4/before':108, 'linux-arm64-smoke/multi':20, 'macos-arm64-smoke/multi':20}
BLOCK = 4 * 1024 * 1024


def require(condition, message):
    if not condition:
        raise ValueError(message)


def relative(value):
    require(type(value) is str and value and '\\' not in value, 'Invalid relative path')
    path = PurePosixPath(value)
    require(not path.is_absolute() and path.as_posix() == value and all(part not in ('', '.', '..') for part in path.parts),
            'Unsafe/noncanonical relative path: ' + value)
    return Path(*path.parts)


def sha(value):
    require(type(value) is str and re.fullmatch('[0-9a-f]{40}', value), 'Use an exact lowercase 40-hex source commit')
    return value


def digest(path):
    require(path.is_file() and not path.is_symlink(), 'Missing/nonregular evidence: ' + str(path))
    result = hashlib.sha256()
    with path.open('rb') as stream:
        for block in iter(lambda: stream.read(BLOCK), b''):
            result.update(block)
    return result.hexdigest()


def read(path):
    def pairs(items):
        result = {}
        for key, value in items:
            require(key not in result, 'Duplicate JSON key: ' + key)
            result[key] = value
        return result
    def reject(value):
        raise ValueError('Nonfinite JSON: ' + value)
    require(path.is_file() and not path.is_symlink(), 'Missing/nonregular metadata: ' + str(path))
    return json.loads(path.read_text(), object_pairs_hook=pairs, parse_constant=reject)


def load_plan(path, source_commit=None):
    plan = read(path)
    require(plan.get('format') == 'angaria-reader-progress-study-v1' and plan.get('study') == STUDY,
            'Wrong reader/progress study plan')
    head = sha(plan['source_commit'])
    require(head not in (BEFORE, MILESTONE4) and (source_commit is None or source_commit == head),
            'CLI/plan measured source mismatch')
    require(plan.get('baseline_commit') == BEFORE and plan.get('milestone4_commit') == MILESTONE4 and
            plan.get('version') == '0.5.2' and plan.get('archive_date') == '2026-11-29', 'Frozen study context changed')
    require(sum(FINAL.values()) == 691, 'Internal final population mismatch')
    probes = plan.get('probes')
    require(type(probes) is list and probes, 'Declare the first 36-attempt probe before collection')
    by_name = {}
    for row in probes:
        name = row['path']
        require(re.fullmatch(r'linux-probe-[1-9][0-9]*/before', name) and name not in by_name and
                row.get('preset') == 'ownership' and row.get('attempts') == 36 and row.get('version') == '0.5.2',
                'Invalid/duplicate probe declaration')
        sha(row['source_commit'])
        require(row['source_commit'] != BEFORE, 'Probe must compare a distinct source against the frozen baseline')
        relative(row['declaration']); relative(row['proof'])
        by_name[name] = row
    require('linux-probe-1/before' in by_name, 'The originally planned probe must remain retained')
    expected = dict(FINAL, **{name:36 for name in by_name})
    proofs = plan.get('ci_proofs')
    require(type(proofs) is list and proofs, 'Missing original runner proof declarations')
    files, roles = set(), set()
    for proof in proofs:
        relative(proof['file']); sha(proof['source_commit'])
        require(proof['file'] not in files and type(proof['run_id']) is int and proof['run_id'] > 0,
                'Duplicate/invalid runner proof')
        require(type(proof.get('required_jobs')) is list and proof['required_jobs'] and
                all(type(name) is str and name for name in proof['required_jobs']), 'List the actual required runner jobs')
        files.add(proof['file'])
        if proof['role'] != 'probe':
            require(proof['role'] in ('linux-ci', 'native-ci', 'qualification') and proof['role'] not in roles and
                    proof['source_commit'] == head, 'Wrong final runner proof')
            roles.add(proof['role'])
        else:
            require(any(row['proof'] == proof['file'] and row['source_commit'] == proof['source_commit'] for row in probes),
                    'Unbound probe runner proof')
    require(roles == {'linux-ci', 'native-ci', 'qualification'} and all(row['proof'] in files for row in probes),
            'Missing final/probe runner proof')
    relative(plan['local_reconstruction'])
    require(type(plan['source_root']) is str and type(plan['repo_root']) is str, 'Explicit source/repository roots required')
    return dict(document=plan, path=path, sha256=digest(path), head=head, probes=by_name, expected=expected,
                planned_attempts=sum(expected.values()), final_planned_attempts=691,
                snapshots={head, BEFORE, MILESTONE4, *(row['source_commit'] for row in probes)})


def head_for(config, name):
    return config['probes'][name]['source_commit'] if name in config['probes'] else config['head']


def contexts(manifest):
    if 'revisions' in manifest:
        return [manifest.get('revisions', {}).get(key, {}).get('source') for key in ('base', 'head')]
    return [manifest.get('source')]


def source_commits(manifests):
    return {sha(context['commit']) for manifest in manifests for context in contexts(manifest)
            if type(context) is dict and context.get('commit')}
