#!/usr/bin/env python3
"""Zero-dependency Modbus TCP Slave (PLC) simulator for imx6-edge-gw (v0.4)."""

import argparse
import math
import selectors
import socket
import struct
import sys
import time


class PlcState:
    def __init__(self) -> None:
        self.manual_temp = None
        self.manual_volt = None
        self.fault_mode = False
        self.poll_count = 0

    def registers(self):
        t = time.time()
        temp_c = self.manual_temp if self.manual_temp is not None else (36.5 + 0.8 * math.sin(t * 0.4))
        volt_v = self.manual_volt if self.manual_volt is not None else (220.0 + 1.2 * math.cos(t * 0.3))
        reg_temp = int(round(temp_c * 10.0)) & 0xFFFF
        reg_volt = max(0, int(round(volt_v * 10.0))) & 0xFFFF
        return [reg_temp, reg_volt], temp_c, volt_v


def handle_modbus_request(req: bytes, state: PlcState):
    if len(req) < 12:
        return None
    tx_id, proto_id, _length, unit_id, fc = struct.unpack(">HHHBB", req[:8])
    if proto_id != 0:
        return None
    if state.fault_mode:
        # 故意不回包，模拟工业 PLC 掉线/总线挂死，验证网关故障隔离能力
        return None

    if fc == 0x03:  # Read Holding Registers
        start_addr, qty = struct.unpack(">HH", req[8:12])
        regs, temp_c, volt_v = state.registers()
        if start_addr + qty <= len(regs):
            state.poll_count += 1
            data = struct.pack(f">{qty}H", *regs[start_addr : start_addr + qty])
            pdu = struct.pack(">BB", fc, len(data)) + data
            mbap = struct.pack(">HHHB", tx_id, proto_id, 1 + len(pdu), unit_id)
            ts = time.strftime("%H:%M:%S")
            print(f"[{ts}] [MODBUS TX] poll=#{state.poll_count} unit={unit_id} temp={temp_c:.1f}C volt={volt_v:.1f}V")
            return mbap + pdu
        pdu = struct.pack(">BB", fc | 0x80, 0x02)  # Illegal Data Address
    else:
        pdu = struct.pack(">BB", fc | 0x80, 0x01)  # Illegal Function

    mbap = struct.pack(">HHHB", tx_id, proto_id, 1 + len(pdu), unit_id)
    return mbap + pdu


def main() -> None:
    ap = argparse.ArgumentParser(description="Modbus TCP PLC Slave Simulator")
    ap.add_argument("--host", default="0.0.0.0", help="Listen IP (default: 0.0.0.0)")
    ap.add_argument("--port", type=int, default=1502, help="Listen port (default: 1502)")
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

    state = PlcState()
    clients = {}

    print(f"[MODBUS-SLAVE] listening on {args.host}:{args.port} (Reg0=Temp*10, Reg1=Volt*10)")
    print("[MODBUS-SLAVE] commands: temp <C> | volt <V> | auto | fault on | fault off | quit")

    try:
        while True:
            for key, _ in sel.select(timeout=0.5):
                if key.data == "accept":
                    conn, addr = srv.accept()
                    conn.setblocking(False)
                    clients[conn] = addr
                    sel.register(conn, selectors.EVENT_READ, data="client")
                    print(f"[MODBUS-SLAVE] master connected: {addr[0]}:{addr[1]}")
                elif key.data == "stdin":
                    line = sys.stdin.readline()
                    if not line:
                        continue
                    parts = line.strip().split()
                    if not parts:
                        continue
                    cmd = parts[0].lower()
                    if cmd in ("quit", "exit"):
                        return
                    elif cmd == "auto":
                        state.manual_temp = None
                        state.manual_volt = None
                        print("[MODBUS-SLAVE] back to auto sine simulation (~36.5C, ~220.0V)")
                    elif cmd == "temp" and len(parts) == 2:
                        state.manual_temp = float(parts[1])
                        print(f"[MODBUS-SLAVE] PLC temp forced to {state.manual_temp:.1f}C")
                    elif cmd == "volt" and len(parts) == 2:
                        state.manual_volt = float(parts[1])
                        print(f"[MODBUS-SLAVE] PLC volt forced to {state.manual_volt:.1f}V")
                    elif cmd == "fault" and len(parts) == 2:
                        state.fault_mode = parts[1].lower() in ("on", "1", "true")
                        print(f"[MODBUS-SLAVE] PLC fault_mode={'ON (silent timeout)' if state.fault_mode else 'OFF (normal)'}")
                    else:
                        print("[HELP] temp 75.5 | volt 225.0 | auto | fault on | fault off | quit")
                elif key.data == "client":
                    conn = key.fileobj
                    try:
                        data = conn.recv(260)
                    except OSError:
                        data = b""
                    if not data:
                        print(f"[MODBUS-SLAVE] master disconnected: {clients[conn]}")
                        sel.unregister(conn)
                        conn.close()
                        del clients[conn]
                        continue
                    resp = handle_modbus_request(data, state)
                    if resp:
                        try:
                            conn.sendall(resp)
                        except OSError:
                            pass
    except KeyboardInterrupt:
        print("\n[MODBUS-SLAVE] shutting down...")
    finally:
        for c in list(clients.keys()):
            sel.unregister(c)
            c.close()
        sel.close()
        srv.close()


if __name__ == "__main__":
    main()