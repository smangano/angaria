"""Shared private publication plan; loading it performs no I/O or measurement."""
import hashlib
import json
from pathlib import Path, PurePosixPath
import re

STUDY = 'milestone-5-receipt-cache'
BEFORE = '1126c47c6b4182c29691ab61b6f4916e37efe9e8'
MILESTONE4 = '9dd8aadf6100fe395fd13bcaaa34b0c50949e348'
BASELINES = {'before': {'commit': BEFORE, 'version': '0.5.2'},
             'milestone4': {'commit': MILESTONE4, 'version': '0.4.43'}}
FINAL = {'linux-x86_64/before':108, 'linux-x86_64/milestone4':108,
         'linux-x86_64/multi':120,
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
    require(plan.get('format') == 'angaria-receipt-cache-study-v1' and plan.get('study') == STUDY,
            'Wrong receipt-cache study plan')
    head = sha(plan['source_commit'])
    require(head not in (BEFORE, MILESTONE4) and (source_commit is None or source_commit == head),
            'CLI/plan measured source mismatch')
    require(plan.get('baseline_commit') == BEFORE and plan.get('milestone4_commit') == MILESTONE4 and
            plan.get('version') == '0.5.2' and type(plan.get('archive_date')) is str and re.fullmatch(r'[0-9]{4}-[0-9]{2}-[0-9]{2}', plan['archive_date']) is not None, 'Frozen study context changed')
    require(sum(FINAL.values()) == 484, 'Internal final population mismatch')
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
    retained = {}
    for row in plan.get('retained_cohorts',[]):
        name = row['path'];relative(name);sha(row['source_commit']);relative(row['proof'])
        require(name.startswith('retained/') and name not in expected and name not in retained and row.get('reason') and
                row.get('version','0.5.2') == '0.5.2',
                'Invalid/duplicate retained-only cohort')
        require((name.endswith('/before') and row.get('attempts') == 108 and row.get('baseline_commit') == BEFORE) or
                (name.endswith('/multi') and row.get('attempts') == 20), 'Wrong retained-only count/baseline')
        if 'run_id' in row:
            require(type(row['run_id']) is int and row['run_id'] > 0 and row.get('required_jobs') and
                    all(type(job) is str and job for job in row['required_jobs']), 'Invalid retained native job proof')
        if 'log' in row:relative(row['log'])
        retained[name] = row
    equivalence_sources=set()
    for row in plan.get('historical_equivalences',[]):
        relative(row['path']);sha(row['qualification_source']);sha(row['runtime_source'])
        equivalence_sources.update((row['qualification_source'],row['runtime_source']))
    archival_expected = dict(expected, **{name:row['attempts'] for name,row in retained.items()})
    relative(plan['local_reconstruction'])
    require(type(plan['source_root']) is str and type(plan['repo_root']) is str, 'Explicit source/repository roots required')
    return dict(document=plan, path=path, sha256=digest(path), head=head, probes=by_name, expected=expected, retained=retained, archival_expected=archival_expected,
                planned_attempts=sum(expected.values()), final_planned_attempts=484, retained_planned_attempts=sum(row['attempts'] for row in retained.values()),
                archival_planned_attempts=sum(archival_expected.values()),
                snapshots={head, BEFORE, MILESTONE4, *(row['source_commit'] for row in probes), *(row['source_commit'] for row in retained.values()), *equivalence_sources})


def head_for(config, name):
    if name in config['retained']:return config['retained'][name]['source_commit']
    return config['probes'][name]['source_commit'] if name in config['probes'] else config['head']


def contexts(manifest):
    if 'revisions' in manifest:
        return [manifest.get('revisions', {}).get(key, {}).get('source') for key in ('base', 'head')]
    return [manifest.get('source')]


def source_commits(manifests):
    return {sha(context['commit']) for manifest in manifests for context in contexts(manifest)
            if type(context) is dict and context.get('commit')}



def verify_local_completion(command, text):
    """Bind the exact official collect/render success line to its recorded command."""
    require(type(command) is list and all(type(arg) is str and arg for arg in command), 'Invalid local command argv')
    scripts=[i for i,arg in enumerate(command) if Path(arg).name=='ownership_performance.py']
    require(len(scripts)==1 and scripts[0]+2<len(command), 'Local command must invoke the ownership collector')
    mode=command[scripts[0]+1];args=command[scripts[0]+2:]
    if mode=='collect':
        require('--no-plots' not in args and args.count('--preset')==1 and args.count('--output')==1,
                'Collect receipt needs closeout preset, explicit output and enabled plots')
        preset=args.index('--preset');output=args.index('--output')
        require(preset+1<len(args) and args[preset+1]=='closeout' and output+1<len(args) and
                Path(args[output+1]).is_absolute(), 'Invalid closeout collector output/preset')
        marker='Reconstructed all 108 paired attempts: '+args[output+1]
    else:
        require(mode=='render' and len(args)==1 and Path(args[0]).is_absolute(), 'Unknown local reconstruction command')
        marker='Verified 108 paired attempts from raw evidence'
    require(text.splitlines().count(marker)==1, 'Local log has no exact complete reconstruction success line')
    return marker


def validate_retained(stage, config, paired, source):
    """Authenticate declared successful old cohorts without deriving timing metrics."""
    results = []
    for name, spec in config['retained'].items():
        path = stage / relative(name)
        manifest = read(path/'manifest.json')
        require(manifest.get('complete') is True and manifest.get('failures') == [], 'Retained successful cohort was modified/failed: '+name)
        if name.endswith('/before'):
            cases, attempts = paired.plan('closeout')
            require(manifest.get('format') == 1 and manifest.get('suite') == 'paired-public-closeout' and
                    manifest['runner_source']['commit'] == spec['source_commit'] and
                    manifest['revisions']['head']['source']['commit'] == spec['source_commit'] and
                    manifest['revisions']['head']['source']['version'] == '0.5.2' and
                    manifest['revisions']['base']['source']['commit'] == spec['baseline_commit'] and
                    manifest['revisions']['base']['source']['version'] == '0.5.2', 'Wrong retained paired source/baseline')
        else:
            options = dict(inputs=[1,2],layouts=['distinct','shared'],rotations=1,messages=32,warmup=8,
                           payload_bytes=64,ring_slots=8,budget_ms=60000)
            cases, attempts = source.plan(**options)
            require(manifest.get('format') == 'angaria-source-selection-v1' and manifest.get('smoke') is True and
                    manifest.get('plan_options') == options and manifest['source']['commit'] == spec['source_commit'] and
                    manifest['source']['version'] == '0.5.2', 'Wrong retained smoke source/shape')
        require(manifest['cases'] == cases and manifest['attempts'] == attempts and len(attempts) == spec['attempts'],
                'Retained frozen cases/order/count changed')
        reports = [json.loads(line) for line in (path/'reports.jsonl').read_text().splitlines()]
        require(len(reports) == spec['attempts'] and all(row.get('status') == 'complete' and
                all(row.get(key) == value for key,value in request.items()) for row,request in zip(reports,attempts)),
                'Retained report population changed')
        for row,request in zip(reports,attempts):
            case=cases[request['case']]
            if name.endswith('/before'):
                require(spec.get('preset','closeout')=='closeout' and
                        (row['accepted'],row['delivered'],row['pending'],row['acknowledged'],row['measured_count'],row['warmup_messages']) ==
                        (case['messages'],case['messages'],0,case['messages'] if request['profile']=='public-acknowledged' else 0,
                         case['messages']-case['warmup_messages'],case['warmup_messages']), 'Retained paired coverage/ACK count changed')
            else:
                count,measured=case['inputs'],case['messages']
                require(spec.get('preset','smoke')=='smoke' and row['case_values']==case and
                        (row['accepted'],row['delivered'],row['pending'],row['acknowledgments'],row['warmup_delivered']) ==
                        (count*measured,count*measured,0,count*measured if request['profile'].endswith('required') else 0,count*case['warmup']) and
                        len(row['per_input'])==count and all(entry['input']==i and entry['delivered']==measured for i,entry in enumerate(row['per_input'])),
                        'Retained smoke input/coverage/ACK count changed')
        expected_raw = {'raw/attempt-%04d.tar.gz'%row['attempt'] for row in attempts}
        require(set(manifest['raw_sha256']) == expected_raw and
                {p.relative_to(path).as_posix() for p in (path/'raw').glob('attempt-*.tar.gz')} == expected_raw,
                'Retained raw archive population changed')
        for raw,wanted in manifest['raw_sha256'].items():
            require(type(wanted) is str and re.fullmatch('[0-9a-f]{64}',wanted) and digest(path/relative(raw)) == wanted,
                    'Retained raw hash mismatch: '+name+'/'+raw)
        proof_path = stage/relative(spec['proof'])
        proof = read(proof_path)
        if 'run_id' in spec:
            url = 'https://github.com/smangano/angaria/actions/runs/'+str(spec['run_id'])
            jobs = {row['name']:row['conclusion'] for row in proof.get('jobs',[])}
            require(proof.get('headSha') == spec['source_commit'] and proof.get('url','').rstrip('/') == url and
                    set(spec['required_jobs']) <= set(jobs) and all(jobs[job] == 'success' for job in spec['required_jobs']),
                    'Retained native job did not succeed; parent-run success is not required')
            receipt = dict(kind='github-jobs',run_id=spec['run_id'],url=url,parent_conclusion=proof.get('conclusion'),
                           required_jobs=spec['required_jobs'],job_conclusions={job:jobs[job] for job in spec['required_jobs']})
        else:
            require(proof.get('source_commit',proof.get('headSha')) == spec['source_commit'] and proof.get('conclusion') == 'success',
                    'Retained local command source/outcome mismatch')
            row = proof
            if 'cohorts' in proof:
                rows = proof['cohorts']
                if type(rows) is dict:rows = [dict(value,path=key) for key,value in rows.items()]
                original = spec.get('original_path','macos-m4/before')
                selected = [value for value in rows if value.get('path') in (name,original)]
                require(len(selected) == 1, 'Retained local receipt must identify its original cohort')
                row = selected[0]
            require(row.get('exit_code',row.get('returncode')) == 0 and row.get('command') and
                    row.get('attempts',spec['attempts']) == spec['attempts'], 'Retained local command did not complete')
            log_name = spec.get('log',row['log'])
            log_path = stage/relative(log_name)
            require(digest(log_path) == row['sha256'], 'Retained local reconstruction log hash mismatch')
            verify_local_completion(row['command'], log_path.read_text())
            receipt = dict(kind='local-command',exit_code=0,command=row['command'],log=log_name,sha256=row['sha256'])
        results.append(dict(path=name,source_commit=spec['source_commit'],attempts=spec['attempts'],reason=spec['reason'],
                            complete=True,failures=[],retained_only=True,included_in_headline=False,
                            manifest_sha256=digest(path/'manifest.json'),reports_sha256=digest(path/'reports.jsonl'),
                            all_raw_sha256_verified=True,raw_archives=len(manifest['raw_sha256']),proof=spec['proof'],
                            proof_sha256=digest(proof_path),receipt=receipt))
    return results


def validate_historical_equivalences(stage, config):
    """Bind old verification-only proofs to their own sources, never the new runtime."""
    result=[]
    for spec in config['document'].get('historical_equivalences',[]):
        path=stage/relative(spec['path']);proof=read(path)
        require(proof.get('qualification_source')==spec['qualification_source'] and
                proof.get('runtime_source')==spec['runtime_source'] and proof.get('production_diff')==[],
                'Historical production-equivalence identity changed')
        result.append(dict(path=spec['path'],sha256=digest(path),qualification_source=spec['qualification_source'],
                           runtime_source=spec['runtime_source'],scope='historical verification-only relationship; no claim about final runtime'))
    return result
