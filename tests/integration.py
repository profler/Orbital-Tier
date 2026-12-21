"""Проверка настоящего UDP-сервера двумя независимыми клиентами. Нужен Python 3."""

import socket
import struct
import subprocess
import sys
import tempfile
import time
import zlib
from pathlib import Path


AUTH, MOVEMENT, SHOOT, STATE, ERROR = 1, 2, 3, 128, 255
HOST = "127.0.0.1"


def packet(kind, seq, data, size=None):
    head = struct.pack("!BHHHB", kind, seq, len(data) if size is None else size, 3, int(kind == SHOOT))
    return head + struct.pack("!I", zlib.crc32(head + data)) + data


def login(name, password):
    return bytes([len(name)]) + name + bytes([len(password)]) + password


def move(x, y, z):
    return struct.pack("!fff", x, y, z)


def state(player, x, y, z, shots, score, team):
    return struct.pack("!BfffIII", player, x, y, z, shots, score, team)


def check(client, kind, seq, data, expected):
    client.send(packet(kind, seq, data))
    # Сравниваем всю датаграмму, включая номер, размер, порядок байтов и CRC32.
    reply = client.recv(65535)
    if kind == SHOOT:
        ack = struct.pack("!BHHHBH", 6, seq, 2, 3, 0, seq)
        if reply != ack:
            raise AssertionError(f"Ожидался ACK {ack.hex()}, получено {reply.hex()}")
        reply = client.recv(65535)
    want = (packet(ERROR, seq, bytes([expected])) if isinstance(expected, int)
            else packet(STATE, seq, expected))
    if reply != want:
        raise AssertionError(f"Тип {kind}, №{seq}. Ожидалось {want.hex()}, получено {reply.hex()}")


def wait_ready(server, address):
    # Пробный запрос не создаёт сессию. При старте Windows может вернуть ICMP-ошибку.
    deadline = time.monotonic() + 5
    while time.monotonic() < deadline:
        if server.poll() is not None:
            raise RuntimeError(f"Сервер завершился с кодом {server.returncode}")
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
            probe.connect(address)
            probe.settimeout(0.15)
            try:
                check(probe, SHOOT, 1, b"\x01", 2)
                return
            except (socket.timeout, ConnectionRefusedError, ConnectionResetError):
                time.sleep(0.05)
    raise TimeoutError("Сервер не ответил за 5 секунд")


def run_checks(first, second):
    pilot1 = login(b"pilot1", b"pulse1")
    pilot2 = login(b"pilot2", b"pulse2")
    for invalid in (b"", b"\xff", b"\x01a\x03b", login(b"", b"abc"),
                    login(b"a b", b"pass"), login(b"a" * 17, b"pass")):
        check(first, AUTH, 1, invalid, 3)
    check(first, AUTH, 1, login(b"pilot1", b"bad1234"), 1)
    check(first, MOVEMENT, 2, move(2, 1, 0), 2)
    check(first, AUTH, 65534, pilot1, state(1, 0, 0, 0, 0, 0, 0))
    check(first, AUTH, 65535, pilot2, 5)
    check(second, AUTH, 1, pilot1, 5)
    check(second, AUTH, 2, pilot2, state(2, 0, 0, 0, 0, 0, 0))
    print("OK  Вход, отказ без сессии, занятый логин и два клиента")

    check(first, MOVEMENT, 65535, move(2.5, 1, -3.25), state(1, 2.5, 1, -3.25, 0, 0, 0))
    check(first, SHOOT, 0, b"\x01", state(1, 2.5, 1, -3.25, 1, 2, 2))
    check(first, SHOOT, 0, b"\x01", state(1, 2.5, 1, -3.25, 1, 2, 2))
    check(first, SHOOT, 0, b"\x02", 4)
    check(first, MOVEMENT, 65535, move(0, 0, 0), 4)
    check(second, SHOOT, 3, b"\x01", state(2, 0, 0, 0, 1, 0, 2))
    check(second, MOVEMENT, 4, move(3, 1, 0), state(2, 3, 1, 0, 1, 0, 2))
    check(second, SHOOT, 5, b"\x02", state(2, 3, 1, 0, 2, 1, 3))
    print("OK  Переход 65535 -> 0, повторы, оба вида оружия, промах и общий счёт")

    check(first, MOVEMENT, 1, move(float("nan"), 1, 0), 3)
    check(first, MOVEMENT, 2, move(21, 1, 0), 3)
    check(first, MOVEMENT, 3, b"\x00", 3)
    check(first, SHOOT, 4, b"\x03", 3)
    print("OK  Неверные координаты, размеры данных и оружие")

    # Повреждённые пакеты не должны вызвать ответ или изменить счёт.
    broken = bytearray(packet(SHOOT, 6, b"\x01"))
    broken[8] ^= 1
    first.settimeout(0.2)
    for data in (broken, packet(SHOOT, 6, b"\x01", size=2), b"\x03\x00", packet(77, 5, b"")):
        first.send(data)
        try:
            unexpected = first.recv(65535)
        except socket.timeout:
            continue
        raise AssertionError(f"Ответ на повреждённый пакет {unexpected.hex()}")
    first.settimeout(2)
    check(first, SHOOT, 6, b"\x01", state(1, 2.5, 1, -3.25, 2, 4, 5))
    check(second, MOVEMENT, 6, move(2, 1, 10), state(2, 2, 1, 10, 2, 1, 5))
    check(second, SHOOT, 7, b"\x02", state(2, 2, 1, 10, 3, 1, 5))
    check(first, AUTH, 7, pilot1, state(1, 2.5, 1, -3.25, 2, 4, 5))
    check(first, SHOOT, 7 + 32768, b"\x01", 4)
    print("OK  Отброшены пакеты с ошибкой CRC32, неверной длиной и коротким заголовком")


def main():
    binary = "server.exe" if sys.platform == "win32" else "server"
    default = Path(__file__).resolve().parents[1] / "build" / binary
    exe = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else default
    if not exe.is_file():
        sys.exit(f"Сначала соберите сервер. Файл не найден — {exe}")
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as free:
        free.bind((HOST, 0))
        address = free.getsockname()
    with tempfile.TemporaryDirectory() as work:
        with subprocess.Popen([str(exe), "--port", str(address[1])], cwd=work) as server:
            try:
                wait_ready(server, address)
                with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as first, \
                        socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as second:
                    for client in (first, second):
                        client.connect(address)
                        client.settimeout(2)
                    run_checks(first, second)
            finally:
                server.terminate()
        log = (Path(work) / "server.log").read_bytes()
        if not all(name in log for name in (b"AUTH", b"MOVEMENT", b"SHOOT")):
            raise AssertionError("В журнале отсутствует один из типов команд")
        if any(secret in log for secret in (b"pulse1", b"pulse2", b"bad1234")):
            raise AssertionError("Пароль попал в журнал")
        print("OK  Журнал содержит все типы команд и не содержит паролей")


if __name__ == "__main__":
    main()
