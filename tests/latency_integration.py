"""Проверка PING/PONG через независимые UDP-сокеты. Требуется только Python 3."""

import csv
import socket
import struct
import subprocess
import sys
import tempfile
import time
from collections import Counter
from pathlib import Path


HOST = "127.0.0.1"
PING = struct.Struct("!BHHHBQ")
PONG = struct.Struct("!BHHHBQQQ")


def check(ok, detail):
    if not ok:
        raise AssertionError(detail)


def pong(seq, stamp, version=3):
    return PONG.pack(5, seq, 24, version, 0, stamp, 100, 150)


def check_server(exe, work):
    log = work / "server.log"
    with subprocess.Popen([exe, "--port", "0"], cwd=work, stdout=subprocess.DEVNULL) as proc:
        try:
            deadline = time.monotonic() + 5
            while time.monotonic() < deadline:
                check(proc.poll() is None, "Сервер завершился при запуске")
                lines = log.read_text().splitlines() if log.exists() else []
                if lines and lines[0].startswith("LISTEN " + HOST + ":"):
                    port = int(lines[0].split(":")[-1])
                    break
                time.sleep(0.02)
            else:
                raise TimeoutError("Нет записи LISTEN")

            stamp = 0x0102030405060708
            ping = PING.pack(4, 42, 8, 3, 0, stamp)
            invalid = [ping[:5], ping[:-1], PING.pack(4, 42, 8, 1, 0, stamp),
                       PING.pack(77, 42, 8, 3, 0, stamp), pong(42, stamp)]
            with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
                sock.connect((HOST, port))
                sock.settimeout(0.2)
                for data in invalid:
                    sock.send(data)
                try:
                    reply = sock.recv(65535)
                except socket.timeout:
                    pass
                else:
                    raise AssertionError(f"Ответ на ошибочный пакет {reply.hex()}")
                sock.settimeout(2)
                sock.send(ping)
                kind, seq, size, version, flag, echo, start, end = PONG.unpack(sock.recv(65535))
                check((kind, seq, size, version, flag, echo) == (5, 42, 24, 3, 0, stamp) and start <= end,
                      "Неверные поля PONG")
        finally:
            if proc.poll() is None:
                proc.terminate()
    text = log.read_text()
    for reason in ("short header", "length", "protocol version", "unknown packet type",
                   "unexpected response"):
        check("DROP " + reason in text, text)
    print("OK server: invalid datagrams logged and discarded, valid PING answered")


def check_client(exe, work):
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
        sock.bind((HOST, 0))
        sock.settimeout(5)
        cmd = [exe, "--measure", "test", "--count", "2", "--interval", "200",
               "--csv", "test.csv", "--port", str(sock.getsockname()[1])]
        with subprocess.Popen(cmd, cwd=work, stdout=subprocess.PIPE, stderr=subprocess.PIPE) as proc:
            try:
                for i in range(2):
                    data, peer = sock.recvfrom(65535)
                    kind, seq, size, version, flag, stamp = PING.unpack(data)
                    check((kind, size, version, flag) == (4, 8, 3, 0), data.hex())
                    if i == 0:
                        first = seq
                        for reply in (pong(seq, stamp, 1), pong(seq, stamp ^ 1),
                                      pong(seq ^ 0x8000, stamp), pong(seq, stamp), pong(seq, stamp)):
                            sock.sendto(reply, peer)
                    else:
                        check(seq != first, "Повтор номера PING")
                        time.sleep(1.075)  # После тайм-аута, до конца окна ожидания.
                        sock.sendto(pong(seq, stamp), peer)
                out, err = proc.communicate(timeout=5)
                check(proc.returncode == 0 and b"DROP protocol version" in err, (out, err))
            finally:
                if proc.poll() is None:
                    proc.terminate()

    with (work / "test.csv").open(newline="", encoding="utf-8") as file:
        rows = list(csv.DictReader(file, delimiter=";"))
    counts = Counter(row["status"] for row in rows)
    check(counts == {"received": 1, "timeout": 1, "duplicate_response": 1,
                     "unknown_response": 2, "late_response": 1}, counts)
    for row in rows:
        check(row["experiment_id"] == "test", row)
        if row["status"] == "received":
            rtt = float(row["rtt_ms"])
            check(int(row["sequence"]) == first and 0 <= rtt <= 1000 and
                  float(row["srtt_ms"]) == rtt, row)
        else:
            check(not row["rtt_ms"] and not row["srtt_ms"], row)
            if row["status"] in ("timeout", "late_response"):
                check(int(row["sequence"]) == seq and row["sample"] == "2", row)
    print("OK client: received, timeout, late, duplicate, unknown, CSV")


if __name__ == "__main__":
    build = Path(__file__).resolve().parents[1] / "build"
    suffix = ".exe" if sys.platform == "win32" else ""
    paths = sys.argv[1:] or [build / ("server" + suffix), build / ("client" + suffix)]
    if len(paths) != 2:
        sys.exit("python tests/latency_integration.py [server client]")
    with tempfile.TemporaryDirectory() as temp:
        check_server(str(Path(paths[0]).resolve()), Path(temp))
        check_client(str(Path(paths[1]).resolve()), Path(temp))
