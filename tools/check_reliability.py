"""Проверка двух журналов и пересчёт всех метрик ПР № 3 без сторонних библиотек."""
import argparse
from collections import Counter, defaultdict
import csv
import math
from pathlib import Path
from statistics import mean

from run_reliability import PROFILES, ROOT, save


def read(path):
    with path.open(encoding="utf-8-sig", newline="") as file:
        return list(csv.DictReader(file, delimiter=";"))


def require(ok, text):
    if not ok:
        raise ValueError(text)


def ms(x):
    return f"{x:.6f}"


def check(profile, rows, trace, count):
    require(len(rows) == count, f"{profile}: неверное число строк")
    by_seq = defaultdict(list)
    loss, low, high, _ = PROFILES[profile]
    for i, t in enumerate(trace):
        seq = int(t["sequence"])
        require(3 <= seq <= count + 2 and int(t["attempt"]) == len(by_seq[seq])+1, str(t))
        by_seq[seq].append(t)
        if t["action"] == "pass":
            require(low <= int(t["delay_ms"]) <= high, str(t))
        else:
            require(t["action"] in ("drop_shoot", "drop_ack") and not t["delay_ms"], str(t))
        if (i+1) % 100 == 0:
            dropped = sum(e["action"] != "pass" for e in trace[i-99:i+1])
            require(dropped == loss, f"{profile}: другая доля потерь в полном блоке")

    srtt = var = None
    def update(x):
        nonlocal srtt, var
        require(math.isfinite(x) and x >= 0, "Некорректное время")
        if srtt is None:
            srtt, var = x, x/2
        else:
            var = (3*var + abs(srtt-x))/4
            srtt = (7*srtt + x)/8

    def rto():
        return 1000 if srtt is None else min(3000, max(100, srtt + 4*var))

    first = failed = shots = 0
    prev_end = 0
    times, rtos = [], []
    for i, r in enumerate(rows, 1):
        seq, n = int(r["sequence"]), int(r["attempts"])
        pos = f"{profile} #{seq}"
        require(seq == i+2 and int(r["sample"]) == i and r["command"] == "SHOOT", pos)
        sent, end = float(r["sent_at_ms"]), float(r["end_at_ms"])
        require(prev_end <= sent <= end and math.isfinite(end), f"{pos}: время")
        prev_end = end
        events = by_seq[seq]
        require(len(events) == n and 1 <= n <= 5, f"{pos}: число попыток")
        if r["ping_rtt_ms"]:
            require(i % 10 == 1 and float(r["ping_rtt_ms"]) <= 1000, f"{pos}: PING")
            update(float(r["ping_rtt_ms"]))
        require(abs(rto() - float(r["rto_start_ms"])) < 0.000001, f"{pos}: RTO в начале")
        require(end-sent + 0.001 >= (n-1)*rto(), f"{pos}: ранняя отправка")
        applied = any(t["action"] != "drop_shoot" for t in events)
        shots += int(applied)
        if r["reply"] == "STATE":
            require(applied and int(r["shots"]) == shots and int(r["score"]) == 2*shots,
                    f"{pos}: неверный счёт")
        else:
            require(r["reply"] == "none" and not r["shots"] and not r["score"], pos)
        if r["status"] == "acked":
            require(any(t["action"] == "pass" for t in events), f"{pos}: нет ACK в трассе")
            ack = float(r["time_to_ack_ms"])
            require(abs(end-sent-ack) < 0.000001, f"{pos}: время до ACK")
            times.append(ack)
            if n == 1:
                first += 1
                update(ack)
        else:
            require(r["status"] == "failed" and n == 5 and not r["time_to_ack_ms"]
                    and end-sent + 0.001 >= n*rto(), f"{pos}: неверный отказ")
            failed += 1
        for field, value in (("srtt_ms", srtt or 0), ("rttvar_ms", var or 0), ("rto_ms", rto())):
            require(abs(float(r[field])-value) < 0.000001, f"{pos}: {field}")
        rtos.append(rto())
    drops = Counter(t["action"] for t in trace)
    return dict(experiment_id=profile, sent=count, acked=count-failed, first_try=first,
                first_pct=ms(100*first/count), retransmit_total=len(trace)-count,
                failed=failed, failed_pct=ms(100*failed/count), avg_attempts=ms(len(trace)/count),
                avg_rto_ms=ms(mean(rtos)), time_to_ack_ms=ms(mean(times)) if times else "",
                final_rto_ms=ms(rto()), drop_shoot=drops["drop_shoot"], drop_ack=drops["drop_ack"],
                server_shots=shots, duplicates=len(trace)-drops["drop_shoot"]-shots)


def summarize(folder, count, profiles):
    samples = read(folder / "reliability_samples.csv")
    trace = read(folder / "reliability_trace.csv")
    for data in (samples, trace):
        require({r["experiment_id"] for r in data} == set(profiles), "Проверьте набор серий")
    return [check(name, [r for r in samples if r["experiment_id"] == name],
                  [t for t in trace if t["experiment_id"] == name], count) for name in profiles]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--dir", type=Path, default=ROOT / "docs")
    parser.add_argument("--count", type=int, default=100)
    parser.add_argument("--profile", choices=PROFILES)
    parser.add_argument("--write", action="store_true", help="Сохранить сводку в той же папке")
    args = parser.parse_args()
    profiles = [args.profile] if args.profile else PROFILES
    rows = summarize(args.dir, args.count, profiles)
    dest = args.dir / "reliability_summary.csv"
    if args.write:
        save(dest, rows)
    elif dest.exists():
        require(read(dest) == [{k: str(v) for k, v in r.items()} for r in rows], "Сводка расходится с CSV")
    for row in rows:
        print("{experiment_id}: first={first_try}/{sent}, retries={retransmit_total}, "
              "failed={failed}, mean={avg_attempts}, ack_ms={time_to_ack_ms}, "
              "rto_ms={final_rto_ms}, shots={server_shots}".format(**row))


if __name__ == "__main__":
    main()
