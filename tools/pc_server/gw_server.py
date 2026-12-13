#!/usr/bin/env python3
"""PC-side monitoring, remote control & resume-integrity verifier for imx6-edge-gw (v0.4)."""

import argparse
import json
import selectors
import socket
import struct
import sys
import time

MAGIC = b"\xaa\x55"
VERSION = 0x01
HEADER_LEN = 8
CRC_LEN = 2
MAX_PAYLOAD = 4096
ACK_FLAG = 0x80

CMD_HEARTBEAT = 0x01
CMD_TELEMETRY = 0x02
CMD_ALARM = 0x03
CMD_REMOTE_CTRL = 0x04

CMD_NAMES = {
    CMD_HEARTBEAT: "HEARTBEAT",
    CMD_TELEMETRY: "TELEMETRY",
    CMD_ALARM: "ALARM",
    CMD_REMOTE_CTRL: "REMOTE_CTRL",
}


def crc16_modbus(data: bytes) -> int:
    crc = 0xFFFF
    for b in data:
        crc ^= b
        for _ in range(8):
            if crc & 1:
                crc = (crc >> 1) ^ 0xA001
            else:
                crc >>= 1
    return crc


def encode_frame(cmd: int, seq: int, payload: bytes = b"") -> bytes:
    header = struct.pack(">2sBBHH", MAGIC, VERSION, cmd, seq & 0xFFFF, len(payload))
    body = header + payload
    crc = crc16_modbus(body)
    return body + struct.pack(">H", crc)


class StreamParser:
    def __init__(self) -> None:
        self.buf = bytearray()
        self.valid_frames = 0
        self.crc_errors = 0

    def feed(self, data: bytes):
        self.buf.extend(data)
        frames = []
        while len(self.buf) >= 2:
            if self.buf[0] != 0xAA or self.buf[1] != 0x55:
                del self.buf[0]
                continue
            if len(self.buf) < HEADER_LEN:
                break
            version, cmd, seq, length = struct.unpack(">BBHH", self.buf[2:HEADER_LEN])
            if version != VERSION or length > MAX_PAYLOAD:
                del self.buf[0]
                continue
            frame_len = HEADER_LEN + length + CRC_LEN
            if len(self.buf) < frame_len:
                break
            expected = crc16_modbus(bytes(self.buf[: HEADER_LEN + length]))
            actual = struct.unpack(">H", self.buf[HEADER_LEN + length : frame_len])[0]
            if expected != actual:
                self.crc_errors += 1
                del self.buf[0]
                continue
            payload = bytes(self.buf[HEADER_LEN : HEADER_LEN + length])
            frames.append((cmd, seq, payload))
            self.valid_frames += 1
            del self.buf[:frame_len]
        return frames


class TelemetryAudit:
    """核验断网补传后的连续性：统计唯一帧数、缺失空洞、乱序与重复帧。"""

    def __init__(self) -> None:
        self.reset()

    def reset(self) -> None:
        self.seen_rids = set()
        self.first_rid = None
        self.max_rid = 0
        self.last_rid = None
        self.out_of_order = 0
        self.duplicates = 0
        self.alarm_count = 0

    def record_telemetry(self, text: str) -> str:
        try:
            obj = json.loads(text)
            rid = obj.get("rid")
        except Exception:
            return ""
        if not isinstance(rid, int):
            return ""

        # 如果网关重启从 rid=1 重新计数，自动重置本轮统计
        if rid == 1 and self.max_rid > 1:
            print("[AUDIT] new gateway session detected (rid=1), resetting audit counters")
            self.reset()

        if rid in self.seen_rids:
            self.duplicates += 1
            return " [DUP]"

        tag = ""
        if self.last_rid is not None and rid < self.last_rid:
            self.out_of_order += 1
            tag = " [OUT_OF_ORDER]"

        self.seen_rids.add(rid)
        if self.first_rid is None:
            self.first_rid = rid
        if rid > self.max_rid:
            self.max_rid = rid
        self.last_rid = rid
        return tag

    def summary(self) -> str:
        if self.first_rid is None:
            return "telemetry_unique=0 missing=0 out_of_order=0 duplicates=0 alarms=0"
        expected_span = self.max_rid - self.first_rid + 1
        missing = max(0, expected_span - len(self.seen_rids))
        return (
            f"telemetry_unique={len(self.seen_rids)} (rid {self.first_rid}..{self.max_rid}) "
            f"missing={missing} out_of_order={self.out_of_order} "
            f"duplicates={self.duplicates} alarms={self.alarm_count}"
        )


def main() -> None:
    ap = argparse.ArgumentParser(description="imx6-edge-gw PC Monitor Server")
    ap.add_argument("--host", default="0.0.0.0", help="Listen IP (default: 0.0.0.0)")
    ap.add_argument("--port", type=int, default=9000, help="Listen port (default: 9000)")
    args = ap.parse_args()

    sel = selectors.DefaultSelector()
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind((args.host, args.port))
    srv.listen(4)
    srv.setblocking(False)
    sel.register(srv, selectors.EVENT_READ, data="accept")

    if sys.stdin.isatty():
        sel.register(sys.stdin, selectors.EVENT_READ, data="stdin")

    clients = {}  # sock -> {"addr": ..., "parser": StreamParser}
    audit = TelemetryAudit()
    ctrl_seq = 0
    total_valid_closed = 0
    total_crc_err_closed = 0

    print(f"[SERVER] listening on {args.host}:{args.port}")
    print(
        "[SERVER] commands: led 1 | led 0 | led auto | beep 1 | beep 0 | "
        "als_low <N> | ps_high <N> | stats | reset | quit"
    )

    try:
        while True:
            for key, _ in sel.select(timeout=0.5):
                if key.data == "accept":
                    conn, addr = srv.accept()
                    conn.setblocking(False)
                    clients[conn] = {"addr": addr, "parser": StreamParser()}
                    sel.register(conn, selectors.EVENT_READ, data="client")
                    print(f"[CONNECT] gateway online: {addr[0]}:{addr[1]}")
                elif key.data == "stdin":
                    line = sys.stdin.readline()
                    if not line:
                        continue
                    cmd_str = line.strip()
                    if not cmd_str:
                        continue
                    if cmd_str in ("quit", "exit"):
                        return
                    if cmd_str == "reset":
                        audit.reset()
                        print("[AUDIT] counters reset")
                        continue
                    if cmd_str == "stats":
                        total_ok = total_valid_closed + sum(
                            c["parser"].valid_frames for c in clients.values()
                        )
                        total_err = total_crc_err_closed + sum(
                            c["parser"].crc_errors for c in clients.values()
                        )
                        print(
                            f"[STATS] online={len(clients)} valid_frames={total_ok} "
                            f"crc_errors={total_err} | {audit.summary()}"
                        )
                        continue
                    parts = cmd_str.split()
                    if len(parts) == 2:
                        payload = f"{parts[0]}={parts[1]}".encode("utf-8")
                        ctrl_seq = (ctrl_seq + 1) & 0xFFFF
                        pkt = encode_frame(CMD_REMOTE_CTRL, ctrl_seq, payload)
                        for c_sock in list(clients.keys()):
                            try:
                                c_sock.sendall(pkt)
                                print(
                                    f"[TX CTRL] seq={ctrl_seq} payload='{payload.decode()}' "
                                    f"-> {clients[c_sock]['addr']}"
                                )
                            except OSError as exc:
                                print(f"[TX ERR] {exc}")
                    else:
                        print(
                            "[HELP] examples: led 1 | led auto | als_low 250 | stats | reset | quit"
                        )
                elif key.data == "client":
                    conn = key.fileobj
                    info = clients[conn]
                    try:
                        chunk = conn.recv(4096)
                    except OSError:
                        chunk = b""
                    if not chunk:
                        total_valid_closed += info["parser"].valid_frames
                        total_crc_err_closed += info["parser"].crc_errors
                        print(f"[DISCONNECT] gateway offline: {info['addr'][0]}:{info['addr'][1]}")
                        sel.unregister(conn)
                        conn.close()
                        del clients[conn]
                        continue
                    for cmd, seq, payload in info["parser"].feed(chunk):
                        ts = time.strftime("%H:%M:%S")
                        text = payload.decode("utf-8", errors="replace")
                        if cmd & ACK_FLAG:
                            orig = CMD_NAMES.get(cmd & ~ACK_FLAG, hex(cmd))
                            print(f"[{ts}] [RX ACK ] orig={orig} seq={seq} payload='{text}'")
                        else:
                            name = CMD_NAMES.get(cmd, hex(cmd))
                            extra_tag = ""
                            if cmd == CMD_TELEMETRY:
                                extra_tag = audit.record_telemetry(text)
                            elif cmd == CMD_ALARM:
                                audit.alarm_count += 1
                            print(f"[{ts}] [RX {name:9s}] seq={seq:<5d} {text}{extra_tag}")
                            ack_pkt = encode_frame(cmd | ACK_FLAG, seq, b"OK")
                            try:
                                conn.sendall(ack_pkt)
                            except OSError:
                                pass
    except KeyboardInterrupt:
        print("\n[SERVER] shutting down...")
    finally:
        for c_sock in list(clients.keys()):
            sel.unregister(c_sock)
            c_sock.close()
        sel.close()
        srv.close()


if __name__ == "__main__":
    main()