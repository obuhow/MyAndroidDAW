#!/usr/bin/env python3
import argparse
import math
import os
import struct
import wave


NOTES = [220.0, 261.6256, 329.6276, 391.9954, 440.0, 523.2511]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--out')
    ap.add_argument('--vocal-out')
    ap.add_argument('--keys-out')
    ap.add_argument('--bass-out')
    ap.add_argument('--seconds', type=float, default=60.0)
    ap.add_argument('--seed', type=int, default=20261211)
    args = ap.parse_args()
    outputs = [(args.out, None), (args.vocal_out, 0), (args.keys_out, 1), (args.bass_out, 2)]
    outputs = [(path, role) for path, role in outputs if path]
    if not outputs:
        ap.error('one of --out, --vocal-out, --keys-out or --bass-out is required')

    sr = 48000
    n = int(args.seconds * sr)
    for path, _ in outputs:
        os.makedirs(os.path.dirname(path) or '.', exist_ok=True)

    handles = []
    for path, _ in outputs:
        handle = wave.open(path, 'wb')
        handle.setnchannels(2)
        handle.setsampwidth(2)
        handle.setframerate(sr)
        handles.append(handle)

    vocal_phase = 0.0
    keys_phase = 0.0
    bass_phase = 0.0
    harmonic_phases = [0.0, 0.0, 0.0, 0.0]
    try:
        chunk = 4096
        for start in range(0, n, chunk):
            count = min(chunk, n - start)
            buffers = [bytearray() for _ in outputs]
            for i in range(count):
                t = (start + i) / sr
                # Keep a deterministic invalid interval for the existing negative
                # modulation witness. The bass segments remain long enough for
                # the accepted three-hop acquisition rule.
                silence = (t % 10.0) >= 9.0
                keys_freq = NOTES[int(t // 8) % len(NOTES)]
                keys_freq *= 1.0 + 0.004 * math.sin(2.0 * math.pi * t / 17.0 + 0.3)
                vocal_freq = 196.0 if (int(t // 6) % 2 == 0) else 246.9417
                # A -> B -> A at 4-second boundaries, repeated as the witness
                # loops the fixture. The input is intentionally role-separated.
                bass_freq = 110.0 if (int(t // 4) % 2 == 0) else 82.4069
                if silence:
                    vocal = keys = bass = 0.0
                else:
                    vocal_phase += 2.0 * math.pi * vocal_freq / sr
                    keys_phase += 2.0 * math.pi * keys_freq / sr
                    bass_phase += 2.0 * math.pi * bass_freq / sr
                    vocal = 0.45 * math.sin(vocal_phase)
                    keys = 0.45 * math.sin(keys_phase)
                    for h in range(2, 6):
                        harmonic_phases[h - 2] += 2.0 * math.pi * keys_freq * h / sr
                        keys += (0.12 / h) * math.sin(harmonic_phases[h - 2] + 0.05 * h)
                    bass = 0.8 * math.sin(bass_phase)
                values = (vocal, keys, bass)
                for index, (_, role) in enumerate(outputs):
                    value = sum(values) if role is None else values[role]
                    sample = int(max(-1.0, min(1.0, value)) * 32767 * 0.7)
                    buffers[index] += struct.pack('<hh', sample, sample)
            for handle, data in zip(handles, buffers):
                handle.writeframes(data)
    finally:
        for handle in handles:
            handle.close()
    print(f"Wrote {', '.join(path for path, _ in outputs)} "
          f"({n} frames, {args.seconds}s, seed={args.seed})")


if __name__ == '__main__':
    main()
