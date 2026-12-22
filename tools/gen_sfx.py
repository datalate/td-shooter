#!/usr/bin/env python3
"""Generates placeholder sound effects into assets/sfx/*.wav (16-bit mono 44.1 kHz).

Pure standard library and deterministic. Replace the files with real assets any
time; the client only cares about the file names (see client/src/audio.hpp).
"""
import math
import random
import struct
import wave
from pathlib import Path

RATE = 44100
OUT = Path(__file__).resolve().parent.parent / "assets" / "sfx"
rng = random.Random(42)


def env(t, dur, attack=0.004, curve=2.0):
    if t < attack:
        return t / attack
    return max(0.0, 1.0 - (t - attack) / max(1e-6, dur - attack)) ** curve


def square(phase):
    return 1.0 if (phase % 1.0) < 0.5 else -1.0


def tri(phase):
    p = phase % 1.0
    return 4.0 * p - 1.0 if p < 0.5 else 3.0 - 4.0 * p


def synth(dur, tone_freq, tone_wave, noise_amt, tone_amt, curve=2.0, lowpass=1.0, attack=0.004):
    """tone_freq(t) -> Hz; noise is one-pole low-passed (lowpass 0..1, 1 = bright)."""
    n = int(dur * RATE)
    samples, phase, lp = [], 0.0, 0.0
    for i in range(n):
        t = i / RATE
        phase += tone_freq(t) / RATE
        lp += lowpass * (rng.uniform(-1, 1) - lp)
        s = tone_amt * tone_wave(phase) + noise_amt * lp
        samples.append(s * env(t, dur, attack, curve))
    return samples


def mix(*tracks):
    n = max(len(t) for t in tracks)
    return [sum(t[i] for t in tracks if i < len(t)) for i in range(n)]


def delay(samples, seconds):
    return [0.0] * int(seconds * RATE) + samples


def arpeggio(notes, step, wave_fn, dur_each, amp=0.5):
    tracks = [delay(synth(dur_each, lambda t, f=f: f, wave_fn, 0.0, amp, 1.5), i * step)
              for i, f in enumerate(notes)]
    return mix(*tracks)


def write(name, samples, gain=0.8):
    peak = max(1e-6, max(abs(s) for s in samples))
    scale = gain / peak
    OUT.mkdir(parents=True, exist_ok=True)
    with wave.open(str(OUT / f"{name}.wav"), "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(RATE)
        w.writeframes(b"".join(struct.pack("<h", int(max(-1, min(1, s * scale)) * 32767)) for s in samples))


write("shoot", synth(0.09, lambda t: 900 - 6000 * t, square, 0.6, 0.35, curve=2.5, lowpass=0.6), 0.55)
write("enemy_shoot", synth(0.13, lambda t: 520 - 2200 * t, tri, 0.25, 0.7, curve=2.0, lowpass=0.3), 0.5)
write("enemy_hurt", synth(0.06, lambda t: 260 - 1500 * t, square, 0.5, 0.5, curve=2.0, lowpass=0.4), 0.6)
write("enemy_die", mix(synth(0.28, lambda t: 300 - 700 * t, square, 0.0, 0.4, curve=1.5),
                       synth(0.22, lambda t: 0, tri, 1.0, 0.0, curve=2.5, lowpass=0.25)), 0.7)
write("player_hurt", synth(0.22, lambda t: 420 - 1000 * t, square, 0.35, 0.6, curve=1.5, lowpass=0.5), 0.75)
write("player_die", mix(synth(0.9, lambda t: 380 * (1 - t) ** 2 + 40, square, 0.0, 0.5, curve=1.2),
                        synth(0.6, lambda t: 0, tri, 1.0, 0.0, curve=2.0, lowpass=0.15)), 0.8)
write("reload_start", synth(0.05, lambda t: 1800, square, 0.7, 0.2, curve=3.0, lowpass=0.9), 0.4)
write("reload_end", mix(synth(0.04, lambda t: 1400, square, 0.6, 0.3, curve=3.0, lowpass=0.9),
                        delay(synth(0.06, lambda t: 2200, square, 0.6, 0.3, curve=3.0, lowpass=0.9), 0.07)), 0.45)
write("dry_fire", synth(0.03, lambda t: 2500, square, 0.8, 0.1, curve=4.0, lowpass=1.0), 0.3)
write("wall_hit", synth(0.045, lambda t: 0, tri, 1.0, 0.0, curve=3.0, lowpass=0.5), 0.3)
write("spawn", synth(0.3, lambda t: 90 + 300 * t, tri, 0.4, 0.5, curve=1.0, lowpass=0.08, attack=0.12), 0.35)
write("wave_start", arpeggio([330, 440, 554, 660], 0.09, square, 0.14, 0.4), 0.45)
write("wave_clear", arpeggio([523, 659, 784, 1047], 0.08, tri, 0.25, 0.5), 0.5)
print(f"wrote sounds to {OUT}")
