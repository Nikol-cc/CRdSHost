#!/usr/bin/env python3
"""
CRdS 设备模拟器（占位协议 v0），只用 Python 标准库。

TCP 模式（默认）：模拟器做服务端，上位机用"TCP 客户端"连过来
    python3 crds_sim.py --port 9000

UDP 模式：模拟器绑定 --port，向上位机 --host:--host-port 发数据
    python3 crds_sim.py --udp --port 9000 --host 127.0.0.1 --host-port 9001

可选：--rate 采样率(Hz)  --channels 通道数  --garbage 0.01 随机插入垃圾字节/坏帧，测试重同步
"""
import argparse
import math
import random
import select
import socket
import struct
import time

CMD_DATA, CMD_LOG, CMD_HEARTBEAT = 0x01, 0x02, 0x10


def crc16_modbus(data: bytes) -> int:
    crc = 0xFFFF
    for b in data:
        crc ^= b
        for _ in range(8):
            crc = (crc >> 1) ^ 0xA001 if crc & 1 else crc >> 1
    return crc


def build_frame(cmd: int, payload: bytes = b"") -> bytes:
    body = struct.pack("<BH", cmd, len(payload)) + payload
    return b"\xAA\x55" + body + struct.pack("<H", crc16_modbus(body))


def data_frame(t_ms: int, values) -> bytes:
    payload = struct.pack("<IB", t_ms & 0xFFFFFFFF, len(values)) + struct.pack("<%df" % len(values), *values)
    return build_frame(CMD_DATA, payload)


def log_frame(level: int, text: str) -> bytes:
    return build_frame(CMD_LOG, bytes([level]) + text.encode("utf-8"))


class FrameParser:
    """与上位机 PlaceholderProtocol 相同的拆包逻辑，用来识别上位机发来的心跳"""

    def __init__(self):
        self.buf = b""

    def feed(self, data: bytes):
        self.buf += data
        out = []
        while True:
            i = self.buf.find(b"\xAA\x55")
            if i < 0:
                self.buf = self.buf[-1:] if self.buf.endswith(b"\xAA") else b""
                return out
            self.buf = self.buf[i:]
            if len(self.buf) < 5:
                return out
            cmd, ln = struct.unpack_from("<BH", self.buf, 2)
            if ln > 4096:
                self.buf = self.buf[2:]
                continue
            total = 5 + ln + 2
            if len(self.buf) < total:
                return out
            (crc,) = struct.unpack_from("<H", self.buf, 5 + ln)
            if crc != crc16_modbus(self.buf[2:5 + ln]):
                self.buf = self.buf[2:]
                continue
            out.append((cmd, self.buf[5:5 + ln]))
            self.buf = self.buf[total:]


def waveform(ch: int, t: float) -> float:
    kind = ch % 5
    f = 0.5 + 0.25 * ch
    if kind == 0:
        return 10 * math.sin(2 * math.pi * f * t)
    if kind == 1:
        return 5.0 if math.sin(2 * math.pi * f * t) >= 0 else -5.0
    if kind == 2:
        return 8 * (2 * abs((t * f) % 1 - 0.5) - 0.5) * 2
    if kind == 3:
        return 25 + 3 * math.sin(2 * math.pi * 0.05 * t) + random.gauss(0, 0.3)
    return (t * 2) % 20 - 10


LOG_SAMPLES = [
    (1, "系统启动完成"),
    (0, "ADC 采样周期 1ms"),
    (1, "参数加载成功"),
    (2, "温度偏高: 71.5°C"),
    (1, "网络链路正常"),
    (3, "传感器 #2 读取超时"),
    (2, "缓冲区使用率 85%"),
]


class Device:
    def __init__(self, args):
        self.args = args
        self.t0 = time.monotonic()
        self.next_log = self.t0 + 1.0
        self.parser = FrameParser()
        self.hb_count = 0

    def frames_due(self, now: float) -> bytes:
        t = now - self.t0
        values = [waveform(ch, t) for ch in range(self.args.channels)]
        out = data_frame(int(t * 1000), values)
        if now >= self.next_log:
            out += log_frame(*random.choice(LOG_SAMPLES))
            self.next_log = now + random.uniform(0.5, 3.0)
        if self.args.garbage and random.random() < self.args.garbage:
            if random.random() < 0.5:
                out = bytes(random.getrandbits(8) for _ in range(random.randint(1, 12))) + out
            else:
                bad = bytearray(out)
                bad[-1] ^= 0xFF          # 破坏 CRC
                out = bytes(bad)
        return out

    def on_rx(self, data: bytes):
        for cmd, _ in self.parser.feed(data):
            if cmd == CMD_HEARTBEAT:
                self.hb_count += 1
                if self.hb_count % 10 == 1:
                    print(f"  收到上位机心跳 x{self.hb_count}")
            else:
                print(f"  收到上位机命令 0x{cmd:02X}")


def run_tcp(args):
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind((args.bind, args.port))
    srv.listen(1)
    print(f"[TCP] 监听 {args.bind}:{args.port}，等待上位机连接 ...")
    period = 1.0 / args.rate
    while True:
        conn, addr = srv.accept()
        conn.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        print(f"[TCP] 上位机已连接 {addr}")
        dev = Device(args)
        conn.sendall(log_frame(1, "模拟设备已连接"))
        nxt = time.monotonic()
        try:
            while True:
                r, _, _ = select.select([conn], [], [], max(0.0, nxt - time.monotonic()))
                if r:
                    data = conn.recv(4096)
                    if not data:
                        raise ConnectionResetError
                    dev.on_rx(data)
                now = time.monotonic()
                if now >= nxt:
                    conn.sendall(dev.frames_due(now))
                    nxt += period
                    if now - nxt > 1.0:      # 落后太多就追平，不补发
                        nxt = now + period
        except (ConnectionResetError, BrokenPipeError, OSError):
            print("[TCP] 上位机断开，继续等待 ...")
            conn.close()


def run_udp(args):
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.bind((args.bind, args.port))
    target = (args.host, args.host_port)
    print(f"[UDP] 本地 {args.bind}:{args.port} -> 上位机 {target[0]}:{target[1]}")
    dev = Device(args)
    period = 1.0 / args.rate
    nxt = time.monotonic()
    while True:
        r, _, _ = select.select([sock], [], [], max(0.0, nxt - time.monotonic()))
        if r:
            data, addr = sock.recvfrom(65535)
            dev.on_rx(data)
        now = time.monotonic()
        if now >= nxt:
            sock.sendto(dev.frames_due(now), target)
            nxt += period
            if now - nxt > 1.0:
                nxt = now + period


def main():
    ap = argparse.ArgumentParser(description="CRdS 设备模拟器（占位协议 v0）")
    ap.add_argument("--udp", action="store_true", help="使用 UDP（默认 TCP 服务端）")
    ap.add_argument("--bind", default="0.0.0.0")
    ap.add_argument("--port", type=int, default=9000, help="模拟器端口")
    ap.add_argument("--host", default="127.0.0.1", help="UDP: 上位机地址")
    ap.add_argument("--host-port", type=int, default=9001, help="UDP: 上位机本地端口")
    ap.add_argument("--rate", type=float, default=200, help="数据帧频率 Hz")
    ap.add_argument("--channels", type=int, default=5, help="通道数 (1~255)")
    ap.add_argument("--garbage", type=float, default=0.0, help="每帧插入垃圾/坏帧的概率")
    args = ap.parse_args()
    args.channels = max(1, min(255, args.channels))
    try:
        run_udp(args) if args.udp else run_tcp(args)
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
