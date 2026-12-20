"""Шесть независимых серий на loopback. Нужен собранный C++ клиент и сервер."""
import argparse
import csv
import datetime
import os
from pathlib import Path
import subprocess
import sys
import time

ROOT = Path(__file__).resolve().parents[1]
PROFILES = ("baseline", "delay_50", "delay_100", "jitter", "loss_5", "combined")


def run_series(server, client, work, profile, seed, args):
    log = work / (profile + ".log")
    address = "127.0.0.1:" + str(args.port)
    with subprocess.Popen([server, "--profile", profile, "--port", str(args.port),
                           "--seed", str(seed), "--log", log.name], cwd=work,
                          stdout=subprocess.DEVNULL) as process:
        try:
            limit = time.monotonic() + 5
            while not (log.exists() and log.stat().st_size):
                if process.poll() is not None or time.monotonic() > limit:
                    raise RuntimeError(f"Не удалось запустить сервер {address}")
                time.sleep(0.02)
            if log.read_text().splitlines()[0] != "LISTEN " + address:
                raise RuntimeError("Неверный адрес сервера")
            output = work / (profile + ".csv")
            cmd = [client, "--measure", profile, "--port", str(args.port),
                   "--count", str(args.count), "--interval", str(args.interval),
                   "--csv", output.name]
            print(f"{profile}: {args.count} PING, seed={seed}", flush=True)
            result = subprocess.run(cmd, cwd=work, check=True, stdout=subprocess.PIPE,
                                    encoding="utf-8", timeout=10 + args.count * args.interval / 1000)
            (work / (profile + ".txt")).write_text(result.stdout, encoding="utf-8")
            print(result.stdout.splitlines()[-1], flush=True)
        finally:
            if process.poll() is None:
                process.terminate()
    with output.open(encoding="utf-8", newline="") as f:
        rows = list(csv.DictReader(f, delimiter=";"))
    # Для управляемого опыта сверяем исчезнувшие пакеты с журналом самого эмулятора.
    lines = log.read_text().splitlines()[1:]
    dropped = {int(x.split("#")[1].split()[0]) for x in lines if "SIMULATED_LOSS" in x}
    expired = {int(r["sequence"]) for r in rows if r["status"] == "timeout"}
    if (len(rows) != args.count or len(lines) != args.count or dropped != expired
            or any(r["status"] not in ("received", "timeout") for r in rows)
            or any("PING -> " not in x for x in lines)):
        raise RuntimeError(f"{profile}: расхождение журналов, проверьте {work}")
    return rows


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bin", type=Path, default=ROOT / "build")
    parser.add_argument("--output", type=Path, default=ROOT / "build/latency_samples.csv")
    parser.add_argument("--count", type=int, default=100)
    parser.add_argument("--interval", type=int, default=200)
    parser.add_argument("--port", type=int, default=41002)
    parser.add_argument("--seed", type=int, default=2026)
    args = parser.parse_args()
    if not (50 <= args.count <= 65535 and 200 <= args.interval <= 1000
            and 1 <= args.port <= 65535 and 0 <= args.seed <= 2147483642):
        parser.error("Нужны 50..65535 проб, интервал 200..1000 мс, корректный порт и seed")
    suffix = ".exe" if os.name == "nt" else ""
    client = (args.bin / ("client" + suffix)).resolve()
    server = (args.bin / ("server" + suffix)).resolve()
    if not all(x.is_file() for x in (client, server)):
        sys.exit("Сначала соберите сервер и клиент")
    start = datetime.datetime.now().astimezone()
    work = ROOT / "build" / ("experiment-" + start.strftime("%Y%m%d-%H%M%S-%f"))
    work.mkdir(parents=True)
    print(start.isoformat(), work, flush=True)
    rows = []
    for i, profile in enumerate(PROFILES):
        rows.extend(run_series(server, client, work, profile, args.seed + i, args))
    # Сохраняем единый файл только по окончании всех проверок.
    args.output.parent.mkdir(exist_ok=True, parents=True)
    with args.output.open("w", newline="", encoding="utf-8") as f:
        writer = csv.DictWriter(f, fieldnames=rows[0].keys(), delimiter=";", lineterminator="\n")
        writer.writeheader()
        writer.writerows(rows)
    print(f"Готово: {len(rows)} строк, {args.output}")


if __name__ == "__main__":
    main()
