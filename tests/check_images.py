"""Check the images produced by build_all.sh, including the compiled command tables."""
from pathlib import Path
from struct import unpack_from
from zlib import crc32
import gzip

ROOT = Path(__file__).resolve().parents[1]
SHA256 = {"ECR6600", "GD32VW553", "MT7697", "OPL1000A2",
          "RTL8710B", "RTL8710C", "RTL8720E", "RTL8721DA", "XR806", "XR809"}


def commands(target, minimal):
    codes = [0, 1, 2, 3, 4, 5]
    if target == "ECR6600":
        codes.append(6)
    codes.append(7)
    if target in SHA256:
        codes.append(9)
    codes.extend([0x20, 0x21, 0x22, 0x8F])
    if target != "GD32VW553":
        codes.append(0x90)
    codes.extend([0x91, 0x92])
    if not minimal and target in {"RTL8720E", "RTL8721DA"}:
        codes.extend([0x93, 0x94])
    if target in {"RTL8710C", "W800"}:
        codes.append(0x95)
    if not minimal and target not in {"LN8825", "RTL8720D", "TR6260"}:
        codes.extend([0x96, 0x97])
    codes.append(0x98)
    if target not in {"W800", "XR809", "XR872"}:
        codes.append(0x99)
    if target not in {"GD32VW553", "OPL1000A2"}:
        codes.append(0x9A)
    codes.extend([0x9F, 0xFF])
    return bytes(codes)


def check_image(path, target, minimal):
    image = gzip.decompress(path.read_bytes())
    assert len(image) % 4 == 0, path
    assert image.count(commands(target, minimal)) == 1, path
    if target in {"RTL8710B", "RTL8720D", "RTL8720E", "RTL8721DA"}:
        origin = {"RTL8710B": 0x10002000, "RTL8720D": 0x82000}.get(target, 0x3000a020)
        table = unpack_from("<5I" if target == "RTL8710B" else "<6I", image)
        assert len(set(table)) == 1 and table[0] & 1, path
        offset = table[0] - 1 - origin
        assert 0 <= offset < len(image), path
        if target in {"RTL8720E", "RTL8721DA"}:
            assert image[offset:offset+2] == b"\x72\xb6", path
    if target == "MT7697":
        sp, pc = unpack_from("<II", image)
        assert sp == 0x20038000 and pc == 0x20000081, path
        assert image[128:130] == b"\x72\xb6", path
    if target == "RDA5981":
        assert image[:2] == b"\x72\xb6", path
    if target == "XR809":
        assert unpack_from("<II", image) == (0x50000, 0x10101), path
        assert image[0x100:0x102] == b"\x72\xb6", path  # cpsid i
    if target in {"XR806", "XR872"}:
        assert image[:2] == b"\x72\xb6", path
    if target == "W800":
        magic, _, base, size, header, _, crc = unpack_from("<7I", image)
        assert magic == 0xA0FFFF9F and base == header == 0x20004000, path
        assert size == len(image) - 64, path
        assert crc32(image[64:]) ^ 0xFFFFFFFF == crc, path
        assert crc32(image[:60]) ^ 0xFFFFFFFF == unpack_from("<I", image, 60)[0], path
    if target == "TR6260":
        magic, header_crc, _, size, offset, base, crc = unpack_from(">7I", image)
        assert magic == 0x02262018 and offset == 64 and base == 0x1C000, path
        assert size == len(image) - offset, path
        assert crc32(image[:4] + bytes(4) + image[8:offset]) == header_crc, path
        assert crc32(image[offset:]) == crc, path


if __name__ == "__main__":
    if not __debug__:
        raise SystemExit("Run with Python assertions enabled")
    targets = sorted(p.parent.name for p in (ROOT / "platforms").glob("*/Makefile"))
    assert targets
    for name in targets:
        for variant in ("", "minimal"):
            file = ROOT / "build" / "all" / variant / (name + "_Stub.bin")
            check_image(file, name, bool(variant))
    print(f"Validated {2 * len(targets)} packaged stub images")
