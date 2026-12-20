"""Независимый пересчёт результатов шести серий без сторонних библиотек."""
import argparse
import csv
import math
import statistics
from collections import Counter
from pathlib import Path

from run_experiment import ROOT, PROFILES


def check(rows, count, profile):
    statuses = Counter(r["status"] for r in rows)
    primary = [r for r in rows if r["status"] in ("received", "timeout")]
    if sorted(int(r["sample"]) for r in primary) != list(range(1, count + 1)):
        raise ValueError(f"{profile}: пропуски или повторные измерения")
    ordered = sorted(primary, key=lambda x: int(x["sample"]))
    times = [float(r["sent_at_ms"]) for r in ordered]
    if (not all(math.isfinite(x) and x >= 0 for x in times)
            or any(t2 <= t1 for t1, t2 in zip(times, times[1:]))
            or any(int(r["sequence"]) != int(r["sample"]) % 65536 for r in primary)):
        raise ValueError(f"{profile}: неверные метки времени или номера")
    srtt = None
    samples = []
    for r in rows:
        if r["status"] not in ("received", "timeout", "duplicate_response",
                               "late_response", "unknown_response"):
            raise ValueError(f"{profile}: неизвестный статус")
        if r["status"] == "received":
            x = float(r["rtt_ms"])
            srtt = x if srtt is None else (7 * srtt + x) / 8
            if (not 0 <= x <= 1000 or
                    not math.isclose(srtt, float(r["srtt_ms"]), rel_tol=0, abs_tol=0.00000051)):
                raise ValueError(f"{profile}: неверное RTT или SRTT для строки {r}")
            samples.append(x)
        elif r["rtt_ms"] or r["srtt_ms"]:
            raise ValueError(f"{profile}: неуспешная проба содержит значение RTT")
    delta = [abs(b - a) for a, b in zip(samples, samples[1:])]
    values = [min(samples), max(samples), statistics.mean(samples), statistics.median(samples),
              srtt, statistics.mean(delta) if delta else 0] if samples else [None] * 6
    return [profile, count, len(samples), statuses["timeout"], statuses["late_response"],
            statuses["duplicate_response"], statuses["unknown_response"],
            *["" if x is None else f"{x:.6f}" for x in values],
            f"{100 * statuses['timeout'] / count:.6f}"]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--input", type=Path, default=ROOT / "docs/latency_samples.csv")
    parser.add_argument("--count", type=int, default=100)
    parser.add_argument("--output", type=Path, help="Сохранить рассчитанную сводку")
    args = parser.parse_args()
    with args.input.open(encoding="utf-8-sig", newline="") as stream:
        samples = list(csv.DictReader(stream, delimiter=";"))
    if args.count < 1 or {r["experiment_id"] for r in samples} != set(PROFILES):
        raise ValueError("Проверьте число измерений и названия серий")
    result = [["experiment_id", "sent", "received", "timeouts", "late", "duplicates",
               "unknown", "min_ms", "max_ms", "mean_ms", "median_ms", "srtt_ms",
               "jitter_ms", "loss_pct"]]
    for key in PROFILES:
        result.append(check([r for r in samples if r["experiment_id"] == key], args.count, key))
    for row in result:
        print(";".join(map(str, row)))
    if args.output:
        if args.output.resolve() == args.input.resolve():
            raise ValueError("Укажите другой путь для сводки")
        with args.output.open("w", encoding="utf-8", newline="") as stream:
            csv.writer(stream, delimiter=";", lineterminator="\n").writerows(result)


if __name__ == "__main__":
    main()
