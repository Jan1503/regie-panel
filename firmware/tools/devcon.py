#!/usr/bin/env python3
"""PC side of the P4 dev console (main/devcon.c) on the USB-C serial port.

  python devcon.py COM8 snap out.png [step] [buf]   screenshot (step 4 -> 200x320; buf 0/1, default: on screen)
  python devcon.py COM8 tap 400 600                 virtual tap
  python devcon.py COM8 drag 100 900 700 900        virtual drag
  python devcon.py COM8 heap
  python devcon.py COM8 log 10                      read the log for 10 s

Opens the port without toggling DTR/RTS, so the board is not reset. Needs pyserial.
"""
import base64
import struct
import sys
import time
import zlib

import serial


def open_port(name):
    s = serial.Serial()
    s.port, s.baudrate, s.timeout = name, 115200, 0.2
    s.dtr = False
    s.rts = False
    s.open()
    return s


def send(s, line):
    # A screenshot still streaming from an earlier call would mix into this answer: wait until the line is quiet.
    t0 = time.time()
    while time.time() - t0 < 300 and s.read(65536):
        pass
    s.write(b'\n')  # the first byte after a reset can get lost
    time.sleep(0.2)
    s.reset_input_buffer()
    s.write((line + '\n').encode())


def write_png(path, w, h, rgb565):
    rows = []
    for y in range(h):
        row = bytearray([0])
        for x in range(w):
            v = rgb565[y * w + x]
            r, g, b = (v >> 11) & 31, (v >> 5) & 63, v & 31
            row += bytes(((r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2)))
        rows.append(bytes(row))

    def chunk(t, d):
        c = struct.pack('>I', len(d)) + t + d
        return c + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)

    png = b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0))
    png += chunk(b'IDAT', zlib.compress(b''.join(rows), 6)) + chunk(b'IEND', b'')
    with open(path, 'wb') as f:
        f.write(png)


def place(raw, ln, total):
    """Decode one '<index hex> <base64>' line into raw; return its index, or None if damaged."""
    try:
        idx, b64 = ln.strip().split(b' ', 1)
        i = int(idx, 16)
        chunk = base64.b64decode(b64, validate=True)
        if len(chunk) != min(96, total - i * 96):
            return None
        raw[i * 96:i * 96 + len(chunk)] = chunk
        return i
    except (ValueError, base64.binascii.Error):
        return None


def resend(s, i):
    s.reset_input_buffer()
    s.write(f'resend {i:x}\n'.encode())
    buf, t0 = b'', time.time()
    while time.time() - t0 < 1.0:
        buf += s.read(4096)
        for ln in buf.split(b'\n')[:-1]:
            if ln.startswith(b'R '):
                return ln[2:]
    return b''


def snap(s, path, step, which=-1):
    send(s, f'snap {step} {which}')
    buf, w, h, data, t0 = b'', 0, 0, [], time.time()
    while time.time() - t0 < 120:
        buf += s.read(65536)
        while b'\n' in buf:
            line, buf = buf.split(b'\n', 1)
            line = line.strip()
            if line.startswith(b'SNAP ERR'):
                sys.exit(line.decode())
            if line.startswith(b'SNAP END') and w:
                # Every line carries its index. Damaged or missing lines are asked for again;
                # what still fails stays magenta.
                total = w * h * 2
                raw = bytearray(b'\x1f\xf8' * (w * h))
                have = set()
                for ln in data:
                    i = place(raw, ln, total)
                    if i is not None:
                        have.add(i)
                lines = (total + 95) // 96
                missing = [i for i in range(lines) if i not in have]
                repaired = 0
                for i in missing:
                    for _ in range(3):
                        if place(raw, resend(s, i), total) == i:
                            repaired += 1
                            break
                bad = len(missing) - repaired
                write_png(path, w, h, struct.unpack(f'<{w * h}H', bytes(raw)))
                note = f', {len(missing)} lines sent again' if missing else ''
                note += f', {bad} still damaged (magenta)' if bad else ''
                print(f'{path}: {w}x{h}{note}')
                return
            if line.startswith(b'SNAP '):
                w, h = map(int, line.split()[1:3])
                data = []
            elif w:
                data.append(line)
    sys.exit('timeout')


def command(s, cmd, wait):
    if cmd:
        send(s, cmd)
    t0, out = time.time(), b''
    while time.time() - t0 < wait:
        out += s.read(4096)
    sys.stdout.buffer.write(out)
    sys.stdout.flush()


def main():
    port, cmd = sys.argv[1], sys.argv[2]
    s = open_port(port)
    if cmd == 'snap':
        snap(s, sys.argv[3], int(sys.argv[4]) if len(sys.argv) > 4 else 4,
             int(sys.argv[5]) if len(sys.argv) > 5 else -1)
    elif cmd == 'log':
        command(s, '', float(sys.argv[3]) if len(sys.argv) > 3 else 5)
    else:
        command(s, ' '.join(sys.argv[2:]), 2.5 if cmd == 'drag' else 1.5)
    s.close()


if __name__ == '__main__':
    main()
