"""Recheck Mac None p99 with stock/stock controls and probe recovery publication at worker barriers."""

import argparse
import hashlib
import os
from pathlib import Path
from statistics import median
import struct
import sys
import tempfile
import traceback

sys.dont_write_bytecode = True
REFERENCE = Path(os.environ["ANGARIA_STUDY_REFERENCE"]).resolve()
sys.path.insert(0, str(REFERENCE / "benchmarks/results/required-progress-publication"))
import none_control as control
import transport as tr

STAGES = ("READY", "WARM", "DONE")
COHORTS = ("prior-none", "repeat-1", "repeat-2")
PROBE_SETTINGS = dict(warmup=512, messages=4096, cpu_pair=None)


class SnapshotWorkers(tr.loss.source.Workers):
    """Both workers have completed their command when the snapshot is taken."""

    def record(self, event):
        if event["kind"] == "start" and event["worker"] == "setup":
            argv = event["argv"]
            self.session = Path(argv[argv.index("--directory") + 1])
        super().record(event)

    def events(self, expected):
        events = super().events(expected)
        phase = expected["consumer"]
        candidates = sorted(self.session.glob("*.progress.ang"))
        tr.require(len(candidates) <= 1, "Ambiguous Source progress file")
        record = dict(stage=phase, session=str(self.session), files=[])
        for path in candidates:
            with path.open("rb") as file:
                stat = os.fstat(file.fileno())
                data = file.read()
            (self.directory / (phase + ".progress.bin")).write_bytes(data)
            record["files"].append(
                dict(
                    name=path.name,
                    dev=stat.st_dev,
                    inode=stat.st_ino,
                    bytes=stat.st_size,
                    sha256=hashlib.sha256(data).hexdigest(),
                )
            )
        tr.write(self.directory / (phase + ".snapshot.json"), record)
        return events


def probe_trial(index, arm, profile):
    return dict(
        attempt=index,
        round=1,
        cohort="diagnostic",
        arm=arm,
        binary_arm=arm,
        case="fixed-64",
        profile=profile,
        credit=64,
        interval_ns=0,
        payload_work="precomputed",
        start_wait="spin",
    )


def probe_plan():
    cases = [(arm, profile) for arm in tr.ARMS for profile in ("recover-none", "recover-required")]
    return [probe_trial(i, arm, profile) for i, (arm, profile) in enumerate(cases, 1)]


def probes(args):
    root = args.raw / "barriers"
    root.mkdir()
    builds = {
        arm: tr.freeze(getattr(args, arm).resolve(strict=True), root / arm) for arm in tr.ARMS
    }
    m = dict(
        format=tr.FORMAT,
        system="Darwin",
        host_label="Mac Studio",
        settings=PROBE_SETTINGS,
        builds=builds,
    )
    tr.write(root / "manifest.json", m)
    tr.check_builds(root, m)
    for trial in probe_plan():
        directory = tr.overhead.attempt_dir(root, trial)
        directory.mkdir()
        tr.write(directory / "request.json", trial)
        try:
            tr.loss.execute(
                Path(builds[trial["arm"]]["binary"]),
                trial,
                tr.overhead.workload(PROBE_SETTINGS, trial),
                directory,
                95,
                100,
                worker_factory=SnapshotWorkers,
            )
            tr.analyze(root, m, trial)
        except BaseException:
            (directory / "failure.txt").write_text(traceback.format_exc())
            raise


def check_probes(root):
    m = tr.read(root / "manifest.json")
    tr.require(m["settings"] == PROBE_SETTINGS and m["system"] == "Darwin", "Unrecognized probe")
    tr.check_builds(root, m)
    trials = probe_plan()
    tr.require(
        set(root.glob("attempt-*")) == {tr.overhead.attempt_dir(root, t) for t in trials},
        "Probe set differs",
    )
    results = []
    for trial in trials:
        tr.analyze(root, m, trial)
        directory = tr.overhead.attempt_dir(root, trial)
        command = tr.read(directory / "setup.command.json")
        session = command[command.index("--directory") + 1]
        identities, digests, generations = [], [], []
        for stage in STAGES:
            record = tr.read(directory / (stage + ".snapshot.json"))
            tr.require(
                record["stage"] == stage and record["session"] == session, "Unmatched capture stage"
            )
            files = record["files"]
            if not files:
                tr.require(
                    not (directory / (stage + ".progress.bin")).exists(),
                    "Unexpected progress snapshot",
                )
                identities.append(None)
                digests.append(None)
                generations.append(None)
                continue
            tr.require(len(files) == 1, "Expected one progress snapshot")
            asset = files[0]
            data = (directory / (stage + ".progress.bin")).read_bytes()
            tr.require(
                hashlib.sha256(data).hexdigest() == asset["sha256"]
                and len(data) == asset["bytes"]
                and data[:8] == b"ANGAPROG"
                and struct.unpack_from("<HHI", data, 8) == (3, 0, 4096),
                "Invalid bound progress snapshot",
            )
            tr.require(
                struct.unpack_from("<H", data, 38)[0] == int(trial["profile"] == "recover-required")
                and struct.unpack_from("<Q", data, 72)[0] == len(data),
                "Wrong snapshot format or mode",
            )
            selected, applied = (struct.unpack_from("<Q", data, offset)[0] for offset in (256, 512))
            tr.require(selected == applied, "Selected and applied generations differ")
            identities.append((asset["dev"], asset["inode"], asset["name"]))
            digests.append(asset["sha256"])
            generations.append(selected)
        tr.require(len(set(identities)) == 1, "Source progress file changed identity")
        if trial["profile"] == "recover-none":
            tr.require(len(set(digests)) == 1, "None progress file changed across deliveries")
        else:
            tr.require(
                generations[0] is not None
                and generations[1] - generations[0] == 2 * PROBE_SETTINGS["warmup"]
                and generations[2] - generations[1] == 2 * PROBE_SETTINGS["messages"],
                "Required generation increments differ from issue + ACK",
            )
        results.append(
            dict(
                arm=trial["arm"],
                profile=trial["profile"],
                stages=STAGES,
                generation=generations,
                same_file_contents=len(set(digests)) == 1,
            )
        )
    return results


def timing_detail(directory):
    import numpy as np

    def rows(role):
        with (directory / (role + ".bin")).open("rb") as stream:
            header = stream.read(16)
            count = struct.unpack_from("<Q", header, 8)[0]
            data = np.fromfile(stream, dtype="<u8")
        tr.require(header[:8] == b"ANGLOSS1" and len(data) == count * 12, "Invalid sidecar")
        return data.reshape(-1, 12)[control.SETTINGS["warmup"] :].astype(np.int64)

    produced, consumed = rows("producer"), rows("consumer")
    offers, returns, seen = produced[:, 4], produced[:, 5], consumed[:, 5]
    # An observation can precede the matching producer return. Preserve signed
    # intervals and reconstruct queue depth from timestamped observations.
    latency = seen - offers
    service = returns - offers
    max_offers = np.arange(len(seen)) - np.minimum(
        np.arange(len(seen)), np.searchsorted(seen, offers, side="right")
    )

    def q99(samples):
        return float(np.quantile(samples, 0.99, method="inverted_cdf"))

    p99 = q99(latency)
    tail = latency >= p99
    at_p99 = latency == p99
    # These selected-event means add to the mean latency of the same tail.
    return dict(
        delivery_p99_ns=p99,
        send_p99_ns=q99(service),
        after_return_p99_ns=q99(seen - returns),
        tail_offer_to_return_mean_ns=float(np.mean(service[tail])),
        tail_return_to_observation_mean_ns=float(np.mean((seen - returns)[tail])),
        tail_outstanding_median=float(np.median(max_offers[tail])),
        p99_offer_to_return_mean_ns=float(np.mean(service[at_p99])),
        p99_return_to_observation_mean_ns=float(np.mean((seen - returns)[at_p99])),
        p99_outstanding_median=float(np.median(max_offers[at_p99])),
        tail_population=int(np.count_nonzero(tail)),
    )


def render(results, output):
    import matplotlib

    matplotlib.use("Agg")
    import matplotlib.pyplot as plt

    fig, axes = plt.subplots(1, 2, figsize=(11.6, 4.4))
    fig.subplots_adjust(top=0.78, bottom=0.20, left=0.085, right=0.975, wspace=0.25)
    for axis, (title, key, unit) in zip(
        axes,
        (
            ("Delivery p99", "delivery_p99_ns", "Paired latency change (%)"),
            ("Completed throughput", "pair_throughput_per_second", "Paired throughput change (%)"),
        ),
    ):
        for number, name in enumerate(COHORTS):
            for offset, cohort in enumerate(("aa", "ab")):
                values = results["timing"][name]["cohorts"][cohort]["metrics"][key][
                    "paired_percent_by_round"
                ]
                x = number * 2.65 + offset
                color = "#606975" if cohort == "aa" else "#15735E"
                dx = [-0.22, -0.155, -0.095, -0.032, 0.032, 0.095, 0.155, 0.22]
                axis.scatter([x + a for a in dx], values, c=color, s=21, alpha=0.80)
                axis.plot([x - 0.30, x + 0.30], [median(values)] * 2, c=color, lw=2.5)
        axis.axhline(0, color="#555555", lw=0.8)
        axis.set_xticks([0, 1, 2.65, 3.65, 5.3, 6.3], ["A/A", "A/B"] * 3, fontsize=8)
        for x, label in ((0.5, "Earlier run"), (3.15, "Repeat 1"), (5.8, "Repeat 2")):
            axis.text(
                x, -0.15, label, ha="center", transform=axis.get_xaxis_transform(), fontsize=9
            )
        axis.set_title(title, loc="left", fontweight="bold", fontsize=12)
        axis.set_ylabel(unit)
        axis.grid(axis="y", alpha=0.18)
        axis.spines[["top", "right"]].set_visible(False)
    fig.suptitle(
        "Mac Studio · fixed 64-byte None deliveries",
        x=0.02,
        ha="left",
        fontsize=15,
        fontweight="bold",
    )
    fig.text(
        0.02,
        0.89,
        "A/A uses stock twice. A/B uses stock and the encoder patch. Points are pairs of 131,072-message runs. Lines mark medians.",
        fontsize=10,
    )
    fig.savefig(output / "mac-none.png", dpi=160)
    plt.close(fig)


def verify(raw, output):
    output.mkdir(parents=True, exist_ok=True)
    results = dict(timing={}, tail={}, barriers=check_probes(raw / "barriers"))
    prior = tr.read(raw / "prior-none-provenance.json")
    reference = REFERENCE / "benchmarks/results/required-progress-publication"
    catalog = tr.read(reference / "archive-catalog.json")
    (bundle,) = [f for f in catalog["files"] if f["archive_path"] == "mac-host.tar.gz"]
    tr.require(
        (prior["source_archive"], prior["source_bundle"], prior["source_prefix"])
        == (catalog["archive_id"], bundle, "none/"),
        "Wrong prior archive",
    )
    prior_root = raw / "prior-none"
    inventory = {
        f.relative_to(prior_root).as_posix(): dict(bytes=f.stat().st_size, sha256=tr.loss.sha256(f))
        for f in prior_root.rglob("*")
        if f.is_file()
    }
    tr.require(inventory == prior["members"], "Prior cohort differs from verified archived subset")
    fixed_hashes = tr.read(reference / "none-control.json")["binary_sha256"]
    probe_builds = tr.read(raw / "barriers/manifest.json")["builds"]
    tr.require(
        {a: b["binary_sha256"] for a, b in probe_builds.items()} == fixed_hashes,
        "Probe used another executable",
    )
    for name in COHORTS:
        path = raw / name
        with tempfile.TemporaryDirectory() as tmp:
            stored = Path(tmp) / "verified.json"
            control.verify(path, stored)
            verified = tr.read(stored)
        tr.require(
            verified["binary_sha256"] == fixed_hashes, "Timing binary differs from original pair"
        )
        if name == "prior-none":
            tr.require(
                verified == tr.read(reference / "none-control.json"),
                "Prior summary differs from published results",
            )
        results["timing"][name] = verified
        observations = {arm: {} for arm in ("aa", "ab")}
        for trial in control.plan():
            observations[trial["cohort"]].setdefault(trial["arm"], []).append(
                timing_detail(tr.overhead.attempt_dir(path, trial))
            )
        results["tail"][name] = {
            cohort: {
                key: control.metric({arm: [row[key] for row in data[arm]] for arm in tr.ARMS})
                for key in data["baseline"][0]
                if key != "tail_population"
                and all(row[key] > 0 for arm in tr.ARMS for row in data[arm])
            }
            for cohort, data in observations.items()
        }
    tr.write(output / "mac-results.json", results)
    render(results, output)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    subs = parser.add_subparsers(dest="command", required=True)
    p = subs.add_parser("probes")
    for arg in ("baseline", "candidate", "raw"):
        p.add_argument(arg, type=Path)
    p = subs.add_parser("verify")
    p.add_argument("raw", type=Path)
    p.add_argument("output", type=Path)
    args = parser.parse_args()
    if args.command == "probes":
        probes(args)
    else:
        verify(args.raw, args.output)
