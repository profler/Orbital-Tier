"""Проверка потерь команд и ACK на локальных UDP-сокетах с реальным игровым миром."""
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
from run_reliability import run_series  # noqa: E402


class Scripted:
    def __init__(self, actions, delay=0):
        self.actions = iter(actions)
        self.ms = delay

    def next_action(self):
        return next(self.actions, "pass")

    def delay(self):
        return self.ms


def check(ok, reason):
    if not ok:
        raise AssertionError(reason)


def test(server, client, work):
    def series(name, count, actions, attempts=5, ms=0):
        rows, trace = run_series(server, client, work, name, count, Scripted(actions, ms), attempts)
        log = (work / (name + ".log")).read_text(encoding="utf-8")
        output = (work / (name + ".txt")).read_text(encoding="utf-8")
        check(sum(int(row["attempts"]) for row in rows) == len(trace), trace)
        return rows, log, output

    rows, log, _ = series("retry", 3, ["drop_ack", "pass", "drop_shoot", "pass", "pass"])
    check([r["attempts"] for r in rows] == ["2", "2", "1"], rows)
    check(all(r["status"] == "acked" for r in rows), rows)
    check(all(float(r["time_to_ack_ms"]) >= float(r["rto_start_ms"]) for r in rows[:2]), rows)
    check([r["score"] for r in rows] == ["2", "4", "6"] and log.count("DUPLICATE") == 1, log)
    check(rows[0]["rto_start_ms"] == rows[0]["rto_ms"], "Повтор исказил RTO")
    print("OK retry: lost ACK, lost SHOOT, score counted once, Karn rule")

    for action, score, copies in (("drop_shoot", "2", 0), ("drop_ack", "4", 4)):
        rows, log, output = series(action, 2, [action] * 5)
        first, second = rows
        check(first["attempts"] == "5" and first["status"] == "failed"
              and not first["time_to_ack_ms"], first)
        check(first["reply"] == ("STATE" if copies else "none"), first)
        check("failed #3" in output and "failed=1" in output, output)
        check(log.count("DUPLICATE") == copies and second["status"] == "acked"
              and second["score"] == score, log)
        print(f"OK {action}: five attempts, one failure, next command succeeds, score={score}")

    rows, _, _ = series("slow", 2, [], ms=70)
    check(float(rows[0]["rto_start_ms"]) >= 200 and float(rows[0]["ping_rtt_ms"]) >= 69, rows)
    check(rows[0]["rto_start_ms"] != rows[0]["rto_ms"] and rows[0]["attempts"] == "1", rows)
    print("OK PONG seeds timer, STATE before ACK, ACK updates timer")


if __name__ == "__main__":
    suffix = ".exe" if sys.platform == "win32" else ""
    paths = sys.argv[1:] or [ROOT / "build" / (app + suffix) for app in ("server", "client")]
    if len(paths) != 2:
        sys.exit("python tests/reliability_integration.py [server client]")
    with tempfile.TemporaryDirectory() as work:
        test(Path(paths[0]).resolve(), Path(paths[1]).resolve(), Path(work))
