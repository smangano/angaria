"""Workloads for the matched Milestone 7 native qualification."""

import source_selection_study as source


def first_of_burst_metrics(directory, case):
    """Measure the first offered message of each burst with a pending receive."""
    rows = source.read_samples(directory / "consumer.samples.bin")
    warmup = case["warmup"]
    first = [row for row in rows if row[1] > warmup and (row[1] - warmup - 1) % case["burst_messages"] == 0]
    waiting = [row[3] - row[2] for row in first if row[11] <= row[2]]
    return dict(first_of_burst_samples=len(first), first_of_burst_pending_receives=len(waiting),
                first_of_burst_delivery_p99_ns=source.quantiles(waiting).get("p99_ns") if waiting else None)


def plan(options):
    smoke = options["smoke"]
    direct = dict(inputs=1, layout="distinct", payload_bytes=64, warmup=16 if smoke else 2048, budget_ms=60000)
    finite = dict(direct, receive_slice_us=10000)
    cases = {
        "stalled-b64": ("credit", dict(finite, messages=32 if smoke else 512, ring_slots=1, receive_stall_us=2000)),
        "burst-b256": ("credit", dict(finite, messages=64 if smoke else 1024, ring_slots=4, payload_bytes=256,
                                    burst_gap_us=2000, burst_messages=16)),
        "long-b64": ("credit", dict(finite, messages=64 if smoke else 65536, ring_slots=64)),
        "high-credit-b1024": ("credit", dict(finite, messages=64 if smoke else 16384, ring_slots=512,
                                            payload_bytes=1024)),
        "ordinary-direct": ("direct", dict(direct, messages=64 if smoke else 16384, ring_slots=64)),
        "ordinary-publishing": ("publishing", dict(destinations=2, payload_bytes=64, history=0, warmup=direct["warmup"],
                                                  messages=64 if smoke else 16384, budget_ms=60000,
                                                  credits=64, pause_at=0, pause_ms=0)),
        "full-queue-idle": ("producer-idle", dict(direct, messages=64, ring_slots=1)),
        "empty-source-idle": ("receiver-idle", dict(direct, messages=64, ring_slots=1)),
    }
    backends = ("spin", "eventfd") if options["eventfd"] else ("spin",)
    revisions = ("baseline", "candidate")

    def lanes(kind):
        if kind.endswith("-idle"):
            return [(revision, backend, "focus", "rr-none") for backend in backends for revision in revisions]
        profiles = ("native-none", "native-required") if kind == "publishing" else ("rr-none", "rr-required")
        if kind == "credit":
            return [(revision, backend, "native", profile)
                    for backend in backends for profile in profiles for revision in revisions]
        return [(revision, "spin", "immediate", profile)
                for profile in profiles for revision in revisions] + [("candidate", "socket", "immediate", "nanomsg")]

    trials = []
    for index in range(options["rounds"]):
        schedule = tuple(cases.items())
        if index % 2:
            schedule = schedule[::-1]
        for name, (kind, _) in schedule:
            order = lanes(kind)
            if index % 2:
                order.reverse()
            offset = (index // 2 + tuple(cases).index(name)) % len(order)
            for position, (revision, backend, method, profile) in enumerate(order[offset:] + order[:offset], 1):
                trials.append(dict(attempt=len(trials) + 1, round=index + 1, position=position, case=name,
                                   revision=revision, backend=backend, method=method, profile=profile))
    return {case: {"kind": kind, "values": value} for case, (kind, value) in cases.items()}, trials
