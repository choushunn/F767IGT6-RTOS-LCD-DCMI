#!/usr/bin/env python3
"""Upload an application .bin over USART1 using the project OTA framing."""

import argparse
import binascii
import struct
import sys
import time
import zlib

SYNC = b"\xA5\x5A"
VERSION = 1
TYPE_BEGIN = 1
TYPE_DATA = 2
TYPE_END = 3
TYPE_RESPONSE = 0x80
STATUS_OK = 0
CHUNK_SIZE = 256


def make_frame(frame_type, sequence, payload=b""):
    header = struct.pack("<BBIH", VERSION, frame_type, sequence, len(payload))
    crc = binascii.crc_hqx(header + payload, 0xFFFF)
    return SYNC + header + payload + struct.pack("<H", crc)


def read_exact(port, length, deadline):
    data = bytearray()
    while len(data) < length:
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise TimeoutError("device response timed out")
        port.timeout = min(0.2, remaining)
        block = port.read(length - len(data))
        if block:
            data.extend(block)
    return bytes(data)


def read_response(port, timeout):
    deadline = time.monotonic() + timeout
    previous = None
    while time.monotonic() < deadline:
        byte = read_exact(port, 1, deadline)
        if previous == SYNC[0] and byte[0] == SYNC[1]:
            header = read_exact(port, 8, deadline)
            version, frame_type, sequence, length = struct.unpack("<BBIH", header)
            if version != VERSION or frame_type != TYPE_RESPONSE or length != 1:
                previous = None
                continue
            payload = read_exact(port, length, deadline)
            received_crc = struct.unpack("<H", read_exact(port, 2, deadline))[0]
            expected_crc = binascii.crc_hqx(header + payload, 0xFFFF)
            if received_crc == expected_crc:
                return sequence, payload[0]
        previous = byte[0]
    raise TimeoutError("device response timed out")


def send_and_wait(port, frame, sequence, timeout, retries=4):
    for attempt in range(retries):
        port.write(frame)
        port.flush()
        try:
            response_sequence, status = read_response(port, timeout)
        except TimeoutError:
            if attempt + 1 == retries:
                raise
            continue
        if response_sequence != sequence:
            continue
        if status != STATUS_OK:
            raise RuntimeError(f"device rejected frame: status={status}")
        return
    raise TimeoutError("no matching acknowledgement")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("port", help="serial port, for example COM9")
    parser.add_argument("image", help="application binary linked at 0x08020000")
    parser.add_argument("--baud", type=int, default=115200)
    args = parser.parse_args()

    try:
        import serial
    except ImportError:
        print("Install the serial dependency with: python -m pip install pyserial",
              file=sys.stderr)
        return 2

    with open(args.image, "rb") as image_file:
        image = image_file.read()

    if len(image) < 8:
        print("Image is too small to contain an STM32 vector table.", file=sys.stderr)
        return 2
    if len(image) > 0xE0000:
        print("Image exceeds the 896 KiB application slot.", file=sys.stderr)
        return 2

    image_crc = zlib.crc32(image) & 0xFFFFFFFF
    print(f"Uploading {len(image)} bytes, CRC32={image_crc:08X}")

    with serial.Serial(args.port, args.baud, timeout=0.2, write_timeout=5) as port:
        port.reset_input_buffer()
        begin_payload = struct.pack("<II", len(image), image_crc)
        send_and_wait(port,
                      make_frame(TYPE_BEGIN, 0, begin_payload),
                      0,
                      timeout=90)

        sequence = 0
        for offset in range(0, len(image), CHUNK_SIZE):
            chunk = image[offset:offset + CHUNK_SIZE]
            send_and_wait(port,
                          make_frame(TYPE_DATA, sequence, chunk),
                          sequence,
                          timeout=5)
            sequence += 1
            if sequence % 64 == 0 or offset + len(chunk) == len(image):
                sent = min(offset + len(chunk), len(image))
                print(f"\r{sent}/{len(image)} bytes", end="", flush=True)

        send_and_wait(port,
                      make_frame(TYPE_END, sequence),
                      sequence,
                      timeout=10)

    print("\nImage accepted. Device is restarting and installing the update.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
