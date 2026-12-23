#!/usr/bin/env python3
"""Analysis of captured 51 E0 frames (verification of the frame layout).

Compares the two interpretations of the 51 E0 response described in
docs/PROTOCOL_AI1600T.md:
  A - current libpsu decoder (12V/5V/3V3 V+A, power, efficiency, temp., fan),
  B - layout from the kernel driver for the Ai1300P (6 x 12 V pairs, 5 V, 3V3, power...).
For every frame it runs consistency checks and prints which hypothesis fits
the data better. It sends nothing to the PSU.

Data source (one of):
  analyze-capture.py frames.json        zapis z /api/v1/debug/raw-frames
  analyze-capture.py telemetry.db       copy of the database (raw_frames table)
  analyze-capture.py --self-test        test of the tool itself

Requires only the Python 3 standard library.
"""
import json
import sqlite3
import struct
import sys

CHECK_12V = (11.4, 12.6)
CHECK_5V = (4.75, 5.25)
CHECK_3V3 = (3.135, 3.465)


def linear11(raw, signed=True):
    exponent = raw >> 11
    if exponent > 15:
        exponent -= 32
    mantissa = raw & 0x7FF
    if signed and mantissa > 1023:
        mantissa -= 2048
    return mantissa * (2.0 ** exponent)


def word(frame, offset, signed=True):
    return linear11(struct.unpack_from("<H", frame, offset)[0], signed)


def decode_a(frame):
    return {
        "v12": word(frame, 2), "i12": word(frame, 4),
        "v5": word(frame, 6), "i5": word(frame, 8),
        "v33": word(frame, 10), "i33": word(frame, 12),
        "power": word(frame, 14), "efficiency": word(frame, 16),
        "temperature": word(frame, 18), "fan": word(frame, 20, signed=False),
    }


def decode_b(frame):
    rails = [(word(frame, 2 + 4 * k), word(frame, 4 + 4 * k)) for k in range(6)]
    efficiency = word(frame, 36)
    return {
        "v12": rails[5][0], "i12": rails[5][1], "rails12": rails,
        "v5": word(frame, 26), "i5": word(frame, 28),
        "v33": word(frame, 30), "i33": word(frame, 32),
        "power": word(frame, 34),
        # The kernel driver scales efficiency x100; check both scales.
        "efficiency": efficiency * 100.0 if 0.0 < efficiency <= 1.0 else efficiency,
        "temperature": word(frame, 38), "fan": word(frame, 40, signed=False),
    }


def within(value, bounds):
    return bounds[0] <= value <= bounds[1]


def checks(values):
    """Returns a list of (name, result) consistency checks for one frame."""
    result = [
        ("12V w [11,4; 12,6]", within(values["v12"], CHECK_12V)),
        ("5V w [4,75; 5,25]", within(values["v5"], CHECK_5V)),
        ("3,3V w [3,135; 3,465]", within(values["v33"], CHECK_3V3)),
        ("temperatura w [10; 90]", within(values["temperature"], (10.0, 90.0))),
        ("wentylator w [0; 3000]", within(values["fan"], (0.0, 3000.0))),
        ("power in [0; 2000]", within(values["power"], (0.0, 2000.0))),
    ]
    if values["power"] > 100.0:
        result.append(("efficiency in [50; 100] at P > 100 W",
                       within(values["efficiency"], (50.0, 100.0))))
        rails = values["v12"] * values["i12"] + values["v5"] * values["i5"] + \
            values["v33"] * values["i33"]
        # P may be input or output power; allow +-25%.
        result.append(("ΣV·I ≈ P (±25%)",
                       0.75 * values["power"] <= rails <= 1.25 * values["power"]))
    return result


def load_frames(path):
    if path.endswith(".json"):
        with open(path, encoding="utf-8") as handle:
            data = json.load(handle)
        items = data.get("frames", [])
        handshake = data.get("handshake")
        frames = [bytes.fromhex(item["hex"]) for item in items
                  if item.get("kind") == "telemetry" and item.get("result_code") == 0]
        return frames, (handshake or {}).get("hex")
    connection = sqlite3.connect("file:%s?mode=ro" % path, uri=True)
    try:
        rows = connection.execute(
            "SELECT kind, frame_hex FROM raw_frames WHERE frame_hex<>'' "
            "AND (kind='handshake' OR result_code=0) ORDER BY id").fetchall()
    finally:
        connection.close()
    frames = [bytes.fromhex(h) for kind, h in rows if kind == "telemetry"]
    handshakes = [h for kind, h in rows if kind == "handshake"]
    return frames, handshakes[-1] if handshakes else None


def analyze(frames, handshake_hex=None, out=sys.stdout):
    if not frames:
        print("No valid telemetry frames.", file=out)
        return None
    if handshake_hex:
        raw = bytes.fromhex(handshake_hex)[2:]
        text = raw.split(b"\0", 1)[0].decode("ascii", errors="replace")
        print("Handshake FA 51: %r" % text, file=out)
    tail_nonzero = sum(1 for f in frames if any(f[22:42]))
    print("Frames: %d; frames with non-zero bytes 22..41: %d" % (len(frames), tail_nonzero),
          file=out)
    scores = {}
    for name, decoder in (("A", decode_a), ("B", decode_b)):
        passed = total = 0
        failures = {}
        for frame in frames:
            for check, ok in checks(decoder(frame)):
                total += 1
                passed += ok
                if not ok:
                    failures[check] = failures.get(check, 0) + 1
        scores[name] = passed / total if total else 0.0
        print("\nHypothesis %s: %d/%d checks passed (%.0f%%)"
              % (name, passed, total, 100.0 * scores[name]), file=out)
        for check, count in sorted(failures.items()):
            print("  failed: %-38s %d frames" % (check, count), file=out)
        sample = decoder(frames[-1])
        print("  last frame: " + ", ".join(
            "%s=%.3g" % (k, v) for k, v in sample.items() if not isinstance(v, list)),
            file=out)
    best = max(scores, key=scores.get)
    margin = abs(scores["A"] - scores["B"])
    verdict = best if margin >= 0.2 and scores[best] >= 0.8 else None
    print("\nWniosek: " + (
        "the data clearly fits hypothesis %s." % verdict if verdict else
        "no clear result; compare with MSI Center or a meter."), file=out)
    if tail_nonzero:
        print("Note: bytes 22..41 are not zero; possibly the longer layout (B) or "
              "extra fields (check the 12 V rails).", file=out)
    return verdict


def build_frame(layout, power=412.0):
    def enc(value, signed=True):
        for exponent in range(-16, 16):
            mantissa = round(value / (2.0 ** exponent))
            if (-1024 <= mantissa <= 1023) if signed else (0 <= mantissa <= 2047):
                return ((exponent & 0x1F) << 11) | (mantissa & 0x7FF)
        raise ValueError(value)

    frame = bytearray(64)
    frame[0:2] = b"\x51\xe0"
    if layout == "A":
        fields = [(12.05, True), (30.0, True), (5.02, True), (2.0, True), (3.31, True),
                  (1.5, True), (power, True), (92.0, True), (40.0, True), (800.0, False)]
        for index, (value, signed) in enumerate(fields):
            struct.pack_into("<H", frame, 2 + 2 * index, enc(value, signed))
    else:
        for k in range(6):
            struct.pack_into("<HH", frame, 2 + 4 * k, enc(12.05), enc(30.0 if k == 5 else 6.0))
        rest = [(5.02, True), (2.0, True), (3.31, True), (1.5, True), (power, True),
                (0.92, True), (40.0, True), (800.0, False)]
        for index, (value, signed) in enumerate(rest):
            struct.pack_into("<H", frame, 26 + 2 * index, enc(value, signed))
    return bytes(frame)


def self_test():
    import io
    sink = io.StringIO()
    a = [build_frame("A", 300 + i) for i in range(10)]
    b = [build_frame("B", 300 + i) for i in range(10)]
    ok = analyze(a, out=sink) == "A" and analyze(b, out=sink) == "B"
    print("analyze-capture self-test:", "OK" if ok else "FAIL")
    return 0 if ok else 1


def main(argv):
    if len(argv) == 2 and argv[1] == "--self-test":
        return self_test()
    if len(argv) != 2:
        print(__doc__)
        return 2
    frames, handshake = load_frames(argv[1])
    analyze(frames, handshake)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
