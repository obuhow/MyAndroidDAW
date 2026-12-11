#!/usr/bin/env python3
import argparse, math, random, struct, wave, os

def main():
    ap=argparse.ArgumentParser()
    ap.add_argument('--out', required=True)
    ap.add_argument('--seconds', type=float, default=60.0)
    ap.add_argument('--seed', type=int, default=20261211)
    args=ap.parse_args()
    rng=random.Random(args.seed)
    sr=48000
    n=int(args.seconds*sr)
    os.makedirs(os.path.dirname(args.out) or '.', exist_ok=True)
    with wave.open(args.out,'wb') as w:
        w.setnchannels(2); w.setsampwidth(2); w.setframerate(sr)
        # Generate in chunks to allow pitch changes etc.
        chunk=4096
        for start in range(0,n,chunk):
            m=min(chunk,n-start)
            data=bytearray()
            for i in range(m):
                t=(start+i)/sr
                # pitch trajectory with changes
                seg=int(t//5)
                base=220.0*(1.0+0.03*seg)
                # tuning residual
                freq=base*(1.0+0.002*rng.random())
                # vocal-like harmonics
                val=0.3*math.sin(2*math.pi*freq*t)
                for h in range(2,6):
                    val+=0.15/h*math.sin(2*math.pi*freq*h*t+0.1*h)
                # polyphonic keys occasionally
                if seg%2==0:
                    val+=0.2*math.sin(2*math.pi*(freq*1.5)*t)
                # bass note changes
                bass=110.0 if (int(t//10)%2==0) else 82.4
                val+=0.25*math.sin(2*math.pi*bass*t)
                # silence/invalid pitch intervals
                if (int(t//3)%7==0):
                    val=0.0
                # transitions crossing boundaries: fade
                left=int(val*32767*0.6)
                right=int(val*32767*0.6)
                left=max(-32768,min(32767,left))
                right=max(-32768,min(32767,right))
                data+=struct.pack('<hh',left,right)
            w.writeframes(data)
    print(f"Wrote {args.out} ({n} frames, {args.seconds}s, seed={args.seed})")

if __name__=='__main__':
    main()
