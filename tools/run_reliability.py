"""Шесть серий реальных SHOOT. UDP-посредник имитирует потери на обоих направлениях."""
import argparse
from collections import Counter, defaultdict, deque
import csv
import datetime
import heapq
import os
from pathlib import Path
import random
import re
import select
import socket
import struct
import subprocess
import sys
import time

ROOT = Path(__file__).resolve().parents[1]
HOST = "127.0.0.1"
SHOOT, PING, PONG, ACK = 3, 4, 5, 6
# Процент сорванных обменов, минимальная и максимальная задержка ACK/PONG, seed.
PROFILES = {
    "baseline": (0, 0, 0, 3030),
    "loss_5": (5, 0, 0, 3031),
    "loss_10": (10, 0, 0, 3032),
    "loss_20": (20, 0, 0, 3033),
    "delay_100_loss_5": (5, 100, 100, 3031),
    "jitter_loss_10": (10, 50, 150, 3032),
}


class Impairment:
    """Отдельная перестановка на каждые 100 попыток. Таймер не влияет на выбор пропусков."""
    def __init__(self, profile):
        self.loss, self.low, self.high, seed = PROFILES[profile]
        self.losses = random.Random(seed)
        self.delays = random.Random(seed + 1000)
        self.block = []

    def next_action(self):
        if not self.block:
            self.block = list(range(100))
            self.losses.shuffle(self.block)
        rank = self.block.pop()
        if rank >= self.loss:
            return "pass"
        return "drop_shoot" if rank % 2 == 0 else "drop_ack"

    def delay(self):
        return self.delays.randint(self.low, self.high)


def relay(sock, server, client, policy, limit):
    """Один сокет, одна пара клиент/сервер. Ожидание задержанных ответов без sleep."""
    peer = None
    queue = []
    waiting = defaultdict(deque)
    attempts = Counter()
    trace = []
    while client.poll() is None:
        now = time.monotonic()
        if now >= limit:
            raise TimeoutError("Клиент не завершил серию")
        while queue and queue[0][0] <= now:
            _, packet = heapq.heappop(queue)
            sock.sendto(packet, peer)
        wait = min(0.02, max(0, queue[0][0] - now)) if queue else 0.02
        if not select.select([sock], [], [], wait)[0]:
            continue
        data, address = sock.recvfrom(65535)
        kind, seq = struct.unpack_from("!BH", data)
        if address == server:
            if kind == ACK:
                record = waiting[seq].popleft()
                if record["action"] == "drop_ack":
                    continue
                ms = policy.delay()
                record["delay_ms"] = ms
            elif kind == PONG:
                ms = policy.delay()
            else:
                ms = 0  # STATE и ERROR передаём независимо от ACK.
            if ms:
                heapq.heappush(queue, (time.monotonic() + ms / 1000, data))
            else:
                sock.sendto(data, peer)
        else:
            if peer is None:
                peer = address
            if peer != address:
                continue
            if kind == SHOOT:
                attempts[seq] += 1
                item = dict(sequence=seq, attempt=attempts[seq], action=policy.next_action(),
                            delay_ms="")
                trace.append(item)
                if item["action"] == "drop_shoot":
                    continue
                waiting[seq].append(item)
            sock.sendto(data, server)
    return trace


def wait_server(process, log):
    limit = time.monotonic() + 5
    while time.monotonic() < limit and process.poll() is None:
        lines = log.read_text(encoding="utf-8").splitlines() if log.exists() else []
        if lines and lines[0].startswith("LISTEN " + HOST + ":"):
            return HOST, int(lines[0].rsplit(":", 1)[1])
        time.sleep(0.01)
    raise RuntimeError(f"Сервер не запустился, см. {log}")


def run_series(server, client, work, profile, count, policy=None, max_attempts=5):
    log = work / (profile + ".log")
    dest = work / (profile + ".csv")
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
        sock.bind((HOST, 0))
        with subprocess.Popen([server, "--port", "0", "--log", log.name], cwd=work,
                              stdout=subprocess.DEVNULL) as proc:
            try:
                address = wait_server(proc, log)
                cmd = [client, "--port", str(sock.getsockname()[1]), "--reliable", profile,
                       "--count", str(count), "--csv", dest.name, "--max-attempts", str(max_attempts)]
                out = work / (profile + ".txt")
                with out.open("wb") as stream, subprocess.Popen(
                        cmd, cwd=work, stdout=stream, stderr=subprocess.STDOUT) as app:
                    try:
                        events = relay(sock, address, app, policy or Impairment(profile),
                                       time.monotonic() + 10 + count * 2)
                    finally:
                        if app.poll() is None:
                            app.terminate()
                    if app.returncode not in (0, 2):
                        raise RuntimeError(f"Сбой клиента, см. {out}")
            finally:
                if proc.poll() is None:
                    proc.terminate()
    with dest.open(encoding="utf-8", newline="") as stream:
        rows = list(csv.DictReader(stream, delimiter=";"))
    if len(rows) != count:
        raise ValueError(f"{profile}: получено {len(rows)} строк вместо {count}")
    # Сверка с реальным логом GameWorld, включая повторы с потерянным ACK.
    lines = [s for s in log.read_text(encoding="utf-8").splitlines() if " SHOOT " in s]
    delivered = [e for e in events if e["action"] != "drop_shoot"]
    if len(lines) != len(delivered):
        raise ValueError(f"{profile}: расходятся журналы сервера и посредника")
    seen = set()
    for evt, line in zip(delivered, lines):
        seq = evt["sequence"]
        duplicate = seq in seen
        seen.add(seq)
        if (f"#{seq} SHOOT " not in line or (" DUPLICATE " in line) != duplicate
                or not re.search(rf"shots={len(seen)} score={2*len(seen)} team={2*len(seen)}$", line)):
            raise ValueError(f"Повторный эффект или неверный счёт: {line}")
    return rows, [dict(experiment_id=profile, **e) for e in events]


def save(path, rows):
    with path.open("w", newline="", encoding="utf-8") as stream:
        writer = csv.DictWriter(stream, fieldnames=rows[0].keys(), delimiter=";", lineterminator="\n")
        writer.writeheader()
        writer.writerows(rows)


def save_server_log(target, work, profiles):
    with (target / "reliability_server.txt").open("w", encoding="utf-8", newline="\n") as out:
        for name in profiles:
            out.write(f"[{name}]\n")
            out.write((work / (name + ".log")).read_text(encoding="utf-8"))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bin", type=Path, default=ROOT / "build")
    parser.add_argument("--output", type=Path, default=ROOT / "build/reliability")
    parser.add_argument("--profile", choices=PROFILES, help="Одна серия вместо шести")
    parser.add_argument("--count", type=int, default=100)
    args = parser.parse_args()
    if not 1 <= args.count <= 65533:
        parser.error("Число команд должно быть от 1 до 65533")
    suffix = ".exe" if os.name == "nt" else ""
    server, client = [(args.bin / (name + suffix)).resolve() for name in ("server", "client")]
    if not all(p.is_file() for p in (server, client)):
        sys.exit("Сначала соберите клиент и сервер")
    target = args.output.resolve()
    work = target / datetime.datetime.now().strftime("logs-%Y%m%d-%H%M%S-%f")
    work.mkdir(parents=True)
    samples, trace = [], []
    profiles = [args.profile] if args.profile else PROFILES
    for profile in profiles:
        print(f"{profile} — {args.count} SHOOT", flush=True)
        rows, events = run_series(server, client, work, profile, args.count)
        samples.extend(rows)
        trace.extend(events)
        failed = sum(r["status"] == "failed" for r in rows)
        print(f"  attempts={len(events)} failed={failed} final_rto_ms={rows[-1]['rto_ms']}", flush=True)
    save(target / "reliability_samples.csv", samples)
    save(target / "reliability_trace.csv", trace)
    save_server_log(target, work, profiles)
    print(f"CSV и логи сохранены в {target}")


if __name__ == "__main__":
    main()
