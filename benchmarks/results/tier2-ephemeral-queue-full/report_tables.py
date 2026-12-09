"""Write absolute medians and paired percent changes for every replayed cell."""
import argparse
from pathlib import Path

from render import CASES, HOSTS, reading


def change(metric):
    if "paired_change_pct" not in metric:
        return "—"
    return f'{metric["paired_change_pct"]:+.1f}% / {metric["control_abs_change_pct"]:.1f}%'


def pair(metric, scale):
    return " → ".join(f"{metric[revision] / scale:,.2f}" for revision in ("baseline", "candidate"))


def tables(directory):
    lines = ["# Hosted-runner measurements", "",
             "Absolute values are medians of four attempts per revision. Each percentage cell gives the median paired "
             "candidate change followed by the median absolute stock-vs-stock change. "
             "The stock-vs-stock change indicates ordinary runner variability.",
             ""]

    for code, rows in reading(directory).items():
        lines.extend([f"## {HOSTS[code][0]}", "",
                      "| Workload | Acknowledgment | Completed logical publications/s, thousands | Paired change / control | Delivery p99 (µs) | Paired change / control | Producer send p50 (µs) | Producer CPU ns/publication | QueueFull retries/attempt | Scheduled delivery p99 (µs) |",
                      "|---|---|---:|---:|---:|---:|---:|---:|---:|---:|"])
        for row in rows:
            metrics = row["metrics"]
            rate, delivery = metrics["verified_per_second"], metrics["delivery_p99_ns"]
            acknowledgment = "Required" if row["profile"].endswith("required") else "None"
            scheduled = metrics.get("scheduled_delivery_p99_ns")
            lines.append(f"| {CASES[row['case']]} | {acknowledgment} | {pair(rate, 1000)} | {change(rate)} | "
                         f"{pair(delivery, 1000)} | {change(delivery)} | "
                         f"{pair(metrics['producer_send_p50_ns'], 1000)} | "
                         f"{pair(metrics['producer_cpu_ns_per_publication'], 1)} | "
                         f"{pair(metrics['queue_full_retries'], 1)} | "
                         f"{pair(scheduled, 1000) if scheduled else '—'} |")
        lines.append("")
    return "\n".join(lines)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("summary_directory", type=Path)
    parser.add_argument("output", type=Path)
    arguments = parser.parse_args()
    arguments.output.write_text(tables(arguments.summary_directory))
