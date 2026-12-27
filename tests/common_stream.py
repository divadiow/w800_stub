"""Cross-check real command dispatch against an independent XMODEM/zlib peer."""
import binascii
import random
import struct
import subprocess
import sys
import zlib

exe, features = sys.argv[1:3]
variant = sys.argv[4] if len(sys.argv) > 4 else None
chip = sys.argv[3] if len(sys.argv) > 3 else 'XR806'
size, base = 131072, 8192
image = random.Random(806).randbytes(size)
ack, nak, can, eot = b'\x06', b'\x15', b'\x18\x18', b'\x04'


def checksum(data):
    return bytes([sum(data) & 255])


def reply(cmd, payload=b'', status=0):
    frame = struct.pack('<BBH', 0x5a, cmd, len(payload)) + payload + bytes([status])
    return frame + checksum(frame)


def command(cmd, payload=b'', stream=b'', *, fail_read=0, flash=image, written=b''):
    frame = struct.pack('<BBH', 0xa5, cmd, len(payload)) + payload
    data = bytes([fail_read]) + flash + frame + checksum(frame) + stream
    result = subprocess.check_output([exe], input=data)
    expected = flash[:base] + written + flash[base + len(written):]
    assert result[:size] == expected, (cmd, len(written))
    return result[size:]


def region(off, length):
    return struct.pack('<II', off, length)


def packet(seq, body, crc=True):
    header = bytes([1 if len(body) == 128 else 2, seq & 255, ~seq & 255])
    trailer = struct.pack('>H', binascii.crc_hqx(body, 0)) if crc else checksum(body)
    return header + body + trailer


def flash_read(cmd, off, length, block, level=b'', flash=image):
    # NAK the first block once to exercise retransmission.
    wire = command(cmd, region(off, length) + level,
                   (b'C' if block == 1024 else nak) + nak + ack * 1200, flash=flash)
    assert wire[:6] == reply(cmd) and wire[-1:] == eot, (cmd, length)
    received = bytearray()
    i, seq = 6, 1
    while i < len(wire) - 1:
        body = wire[i+3:i+3+block]
        assert len(body) == block
        frame = packet(seq, body, block == 1024)
        if seq == 1:
            frame *= 2
        assert wire.startswith(frame, i)
        received.extend(body)
        i += len(frame)
        seq += 1
    assert i == len(wire) - 1
    expected = flash[off:off+length]
    if cmd == 0x96:
        decoder = zlib.decompressobj(-15)
        assert decoder.decompress(received) == expected and decoder.eof
        padding = decoder.unused_data
    else:
        assert received[:length] == expected
        padding = received[length:]
    assert len(padding) < block and padding == b'\xff' * len(padding)


def flash_write(cmd, data, blocks, level=6, encoded=None):
    if encoded is None:
        encoded = zlib.compress(data, level)[2:-4] if cmd == 0x97 else data
    if cmd == 0x97 and level == 0 and len(data) in (123, 1019):
        assert len(encoded) == blocks[0]  # No XMODEM padding after end of stream.
    wire = bytearray()
    sent, seq = 0, 1
    expected = bytearray(reply(cmd) + b'C')
    while sent < len(encoded):
        block = blocks[(seq - 1) % len(blocks)]
        body = encoded[sent:sent+block].ljust(block, b'\xff')
        frame = packet(seq, body)
        if seq == 1:
            wire.extend(frame[:-1] + bytes([frame[-1] ^ 1]))
            expected += nak
        sent += block
        repeat = 2 if seq == 256 or sent >= len(encoded) else 1
        wire += frame * repeat
        expected += ack * repeat
        seq += 1
    assert command(cmd, region(base, len(data)), wire + eot, written=data) == expected + ack


capabilities = command(0xff)
cmds = capabilities[4:-2]
assert capabilities == reply(0xff, cmds)
assert len(set(cmds)) == len(cmds)
assert {0x8f, 0x91, 0x92} <= set(cmds)
if variant:
    from check_images import commands
    assert cmds == commands(chip, variant == "minimal"), (chip, variant, cmds)
else:
    assert (0x99 in cmds) == (chip == 'XR806')
    assert (0x09 in cmds) == (chip != 'XR872')
assert (0x96 in cmds) == ('r' in features)
assert (0x97 in cmds) == ('w' in features)
for off, length in [(0, 1), (0, size), (3, 65537), (size - 33, 33)]:
    crc = struct.pack('<I', zlib.crc32(image[off:off+length]))
    assert command(0x8f, region(off, length)) == reply(0x8f, crc)
for off, length in [(0, 0), (size, 1), (size - 1, 2)]:
    assert command(0x8f, region(off, length)) == reply(0x8f, status=2)
no_xip = chip.startswith('XR') or chip == 'OPL1000A2'
if no_xip:
    assert command(0x8f, region(0, size), fail_read=2) == reply(0x8f, status=1)
if 9 in cmds:
    assert command(0x09, region(7, 72)) == reply(0x09, b'\x55' * 32)
    assert command(0x09, region(7, 72), fail_read=1) == reply(0x09, status=1)

for cmd in (0x92, 0x96):
    if cmd not in cmds:
        assert command(cmd, region(0, 1)) == reply(cmd, status=0x10)
        continue
    for block in (128, 1024):
        flash_read(cmd, 0, 65537, block)
        flash_read(cmd, 7, 12289, block, b'\x01')
        flash_read(cmd, 3, 32768, block, b'\x0a', b'\xff' * size)
    if cmd == 0x92 or no_xip:
        assert command(cmd, region(0, size), b'C', fail_read=1) == reply(cmd) + can

for cmd in (0x91, 0x97):
    if cmd not in cmds:
        assert command(cmd, region(base, 1)) == reply(cmd, status=0x10)
        continue
    # After a valid last block, a block with a new payload and a valid
    # recalculated CRC cannot stand in for the original retransmission.
    raw = image[:42]
    first = (zlib.compress(raw)[2:-4] if cmd == 0x97 else raw).ljust(128, b'\xff')
    retry = bytes([first[0] ^ 1]) + first[1:]
    wire = command(cmd, region(base, len(raw)), packet(1, first) + packet(1, retry) + eot, written=raw)
    assert wire == reply(cmd) + b'C' + ack + can
    # A corrupted retransmission can still be corrected without a second write.
    bad = bytearray(packet(1, first))
    bad[-1] ^= 1
    wire = command(cmd, region(base, len(raw)), packet(1, first) + bad + packet(1, first) + eot, written=raw)
    assert wire == reply(cmd) + b'C' + ack + nak + ack + ack
    flash_write(cmd, image[:123], (128,), 0)
    flash_write(cmd, image[:1019], (1024,), 0)
    flash_write(cmd, image[:65537], (128,), 6)
    flash_write(cmd, image[:98304], (1024, 128), 9)
    flash_write(cmd, b'\xff' * 70003, (1024,), 6)
    if cmd == 0x97:
        # One stored block followed by a fixed-Huffman length-9, distance-9
        # match and end-of-block. The last packet fills the 32 KiB dictionary
        # with one output byte and the end code still buffered in tinfl.
        n = 32760
        raw = b'\x00' + struct.pack('<HH', n, n ^ 65535) + b'A' * n + b'\x83\x33\x00'
        assert len(raw) == 32768 and zlib.decompress(raw, -15) == b'A' * 32769
        for block in (128, 1024):
            flash_write(cmd, b'A' * 32769, (block,), encoded=raw)
        # The host claims a full sector, but the stream ends early or runs long.
        for count in (4095, 4097):
            body = zlib.compress(b'A' * count)[2:-4].ljust(128, b'\xff')
            wire = command(cmd, region(base, 4096), packet(1, body) + eot)
            assert wire == reply(cmd) + b'C' + can

print(f"{chip} {variant or 'no-XIP'} CRC, XMODEM and DEFLATE ({features}) passed")
