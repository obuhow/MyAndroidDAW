#!/usr/bin/env python3
import argparse, math, struct, wave, os

NOTES = [220.0, 261.6256, 329.6276, 391.9954, 440.0, 523.2511]

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--out', required=True)
    ap.add_argument('--seconds', type=float, default=60.0)
    ap.add_argument('--seed', type=int, default=20261211)
    args = ap.parse_args()
    sr = 48000
    n = int(args.seconds * sr)
    os.makedirs(os.path.dirname(args.out) or '.', exist_ok=True)
    # Deterministic phases.
    vocal_phase = 0.0
    bass_phase = 0.0
    harmonic_phases = [0.0, 0.0, 0.0, 0.0]
    with wave.open(args.out, 'wb') as w:
        w.setnchannels(2)
        w.setsampwidth(2)
        w.setframerate(sr)
        chunk = 4096
        for start in range(0, n, chunk):
            m = min(chunk, n - start)
            data = bytearray()
            for i in range(m):
                t = (start + i) / sr
                # Explicit silence intervals: 1s silence every 12s.
                silence = (int(t) // 12) % 2 == 1 and (t % 12) >= 11.0
                # Stable musical note segments: 8s each.
                seg = int(t // 8) % len(NOTES)
                base = NOTES[seg]
                # Slowly varying deterministic tuning residual.
                residual = 1.0 + 0.004 * math.sin(2.0 * math.pi * t / 17.0 + 0.3)
                freq = base * residual
                # Bass transitions: alternate every 10s.
                bass_freq = 110.0 if (int(t // 10) % 2 == 0) else 82.4069
                if silence:
                    val = 0.0
                else:
                    # Continuous phase accumulation.
                    vocal_phase += 2.0 * math.pi * freq / sr
                    # Harmonics with continuous phases.
                    val = 0.45 * math.sin(vocal_phase)
                    for h in range(2, 6):
                        harmonic_phases[h-2] += 2.0 * math.pi * freq * h / sr
                        val += (0.12 / h) * math.sin(harmonic_phases[h-2] + 0.05 * h)
                    # Bass continuous phase.
                    bass_phase += 2.0 * math.pi * bass_freq / sr
                    val += 0.18 * math.sin(bass_phase)
                sample = int(val * 32767 * 0.7)
                sample = max(-32768, min(32767, sample))
                data += struct.pack('<hh', sample, sample)
            w.writeframes(data)
    print(f"Wrote {args.out} ({n} frames, {args.seconds}s, seed={args.seed})")

if __name__ == '__main__':
    main()