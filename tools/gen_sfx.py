#!/usr/bin/env python3
"""Generates placeholder sound effects into assets/sfx/*.wav (16-bit mono 44.1 kHz).

Pure standard library and deterministic. Gunshots are layered the way real ones
are perceived: supersonic crack + muzzle blast + low thump + action noise
(bolt cycling) + room reverb tail. Several variants per sound are written as
name_1.wav, name_2.wav, ...; the client picks one at random per play.

These are stand-ins: recorded/licensed samples will always sound better. Drop
replacements in with the same names (any count of variants up to 4).
"""
import math
import random
import struct
import wave
from pathlib import Path

RATE = 44100
OUT = Path(__file__).resolve().parent.parent / "assets" / "sfx"
TAU = 2.0 * math.pi


# ---- building blocks ---------------------------------------------------------

def n(sec):
    return int(sec * RATE)


def silence(sec):
    return [0.0] * n(sec)


def noise(rng, sec):
    return [rng.uniform(-1.0, 1.0) for _ in range(n(sec))]


def lowpass(x, fc):
    a = 1.0 - math.exp(-TAU * fc / RATE)
    y, out = 0.0, []
    for s in x:
        y += a * (s - y)
        out.append(y)
    return out


def highpass(x, fc):
    return [s - l for s, l in zip(x, lowpass(x, fc))]


def biquad(x, kind, fc, q=0.707):
    """RBJ cookbook biquad: kind in lp, hp, bp."""
    w0 = TAU * fc / RATE
    cw, sw = math.cos(w0), math.sin(w0)
    alpha = sw / (2.0 * q)
    if kind == "lp":
        b0, b1, b2 = (1 - cw) / 2, 1 - cw, (1 - cw) / 2
    elif kind == "hp":
        b0, b1, b2 = (1 + cw) / 2, -(1 + cw), (1 + cw) / 2
    else:  # band-pass, constant 0 dB peak
        b0, b1, b2 = alpha, 0.0, -alpha
    a0, a1, a2 = 1 + alpha, -2 * cw, 1 - alpha
    b0, b1, b2, a1, a2 = b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0
    x1 = x2 = y1 = y2 = 0.0
    out = []
    for s in x:
        y = b0 * s + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2
        x2, x1, y2, y1 = x1, s, y1, y
        out.append(y)
    return out


def env(x, tau, attack=0.0005):
    """Exponential decay with a short linear attack."""
    out = []
    for i, s in enumerate(x):
        t = i / RATE
        a = t / attack if t < attack else 1.0
        out.append(s * a * math.exp(-max(0.0, t - attack) / tau))
    return out


def sweep(sec, f_start, f_end, glide_tau):
    """Sine whose frequency glides exponentially from f_start to f_end."""
    out, phase = [], 0.0
    for i in range(n(sec)):
        t = i / RATE
        f = f_end + (f_start - f_end) * math.exp(-t / glide_tau)
        phase += TAU * f / RATE
        out.append(math.sin(phase))
    return out


def partials(sec, freqs, rng=None, detune=0.0):
    """Inharmonic sum of sines: metallic 'ting' material."""
    fs = [f * (1.0 + (rng.uniform(-detune, detune) if rng else 0.0)) for f in freqs]
    out = []
    for i in range(n(sec)):
        t = i / RATE
        out.append(sum(math.sin(TAU * f * t + k) / (k + 1) for k, f in enumerate(fs)))
    return out


def gain(x, g):
    return [s * g for s in x]


def mix_into(dst, src, at=0.0, g=1.0):
    off = n(at)
    if off + len(src) > len(dst):
        dst.extend([0.0] * (off + len(src) - len(dst)))
    for i, s in enumerate(src):
        dst[off + i] += s * g
    return dst


def softclip(x, drive):
    k = math.tanh(drive)
    return [math.tanh(s * drive) / k for s in x]


def reverb(x, tail_sec, room=0.82, damp=0.35):
    """Small Freeverb-style reverb (4 combs + 2 all-passes). Returns the wet signal."""
    total = len(x) + n(tail_sec)
    src = x + [0.0] * (total - len(x))
    wet = [0.0] * total
    for d in (1116, 1188, 1277, 1356):
        buf = [0.0] * d
        idx, store = 0, 0.0
        for i in range(total):
            y = buf[idx]
            store = y * (1 - damp) + store * damp
            buf[idx] = src[i] + store * room
            wet[i] += y
            idx = (idx + 1) % d
    for d in (556, 441):
        buf = [0.0] * d
        idx = 0
        for i in range(total):
            b = buf[idx]
            y = -wet[i] + b
            buf[idx] = wet[i] + b * 0.5
            wet[i] = y
            idx = (idx + 1) % d
    return gain(wet, 0.25)


def with_reverb(dry, wet_gain, tail_sec, room=0.82, damp=0.35, wet_lp=4000):
    wet = lowpass(reverb(dry, tail_sec, room, damp), wet_lp)
    out = dry + [0.0] * (len(wet) - len(dry))
    return [d + w * wet_gain for d, w in zip(out, wet)]


def fade_out(x, sec):
    k = n(sec)
    for i in range(max(0, len(x) - k), len(x)):
        x[i] *= (len(x) - i) / k
    return x


def write(name, samples, peak=0.9):
    m = max(1e-9, max(abs(s) for s in samples))
    scale = peak / m
    OUT.mkdir(parents=True, exist_ok=True)
    with wave.open(str(OUT / f"{name}.wav"), "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(RATE)
        w.writeframes(b"".join(struct.pack("<h", int(max(-1.0, min(1.0, s * scale)) * 32767)) for s in samples))


# ---- sounds ------------------------------------------------------------------

def gunshot(rng, body_fc, thump, blast_tau, crack_amt, wet, tail, action=True, bright=1.0):
    """thump = (start Hz, end Hz)."""
    dur = 0.35
    out = silence(dur)
    # Supersonic crack: very short, very bright.
    mix_into(out, env(highpass(noise(rng, 0.02), 2500 * bright), 0.0012, 0.0001), 0.0, crack_amt)
    # Muzzle blast: broadband burst, the main "bang".
    blast = biquad(noise(rng, dur), "lp", body_fc * rng.uniform(0.92, 1.08), 0.8)
    mix_into(out, env(blast, blast_tau * rng.uniform(0.9, 1.1), 0.0003), 0.0, 1.3)
    # Low-frequency boom and chest thump.
    mix_into(out, env(lowpass(noise(rng, dur), 420), 0.05, 0.001), 0.0, 1.2)
    mix_into(out, env(sweep(0.25, thump[0], thump[1], 0.018), 0.045, 0.0008), 0.0, 0.9)
    if action:
        # Bolt carrier cycling: two small metallic clicks.
        clack = env(partials(0.03, [2700, 4100, 5900], rng, 0.05), 0.005, 0.0002)
        mix_into(out, clack, rng.uniform(0.040, 0.050), 0.10)
        mix_into(out, clack, rng.uniform(0.068, 0.078), 0.07)
    out = softclip(out, 2.2)
    out = with_reverb(out, wet, tail, room=0.84, damp=0.4, wet_lp=3000)
    return fade_out(out, 0.08)


def impact_wall(rng):
    out = silence(0.2)
    mix_into(out, env(highpass(noise(rng, 0.03), 2000), 0.002, 0.0001), 0.0, 0.9)
    mix_into(out, env(lowpass(noise(rng, 0.1), 900), 0.015, 0.0005), 0.0, 0.8)
    for _ in range(rng.randint(4, 7)):  # debris / grit
        chip = env(biquad(noise(rng, 0.02), "bp", rng.uniform(2500, 6000), 2.0), 0.002, 0.0001)
        mix_into(out, chip, rng.uniform(0.01, 0.14), rng.uniform(0.08, 0.25))
    return fade_out(with_reverb(out, 0.18, 0.25, wet_lp=2500), 0.05)


def impact_flesh(rng, heavy=False):
    out = silence(0.2)
    mix_into(out, env(lowpass(noise(rng, 0.15), 300 if heavy else 380), 0.03 if heavy else 0.022, 0.001), 0.0, 1.2)
    mix_into(out, env(biquad(noise(rng, 0.06), "bp", rng.uniform(700, 1000), 1.2), 0.012, 0.0005), 0.0, 0.5)
    mix_into(out, env(sweep(0.12, 120, 60, 0.02), 0.04, 0.001), 0.0, 0.6 if heavy else 0.35)
    return fade_out(out, 0.04)


def body_fall(rng):
    out = silence(0.5)
    for at, g in ((0.0, 1.0), (rng.uniform(0.09, 0.13), 0.7)):
        mix_into(out, env(lowpass(noise(rng, 0.2), 260), 0.04, 0.002), at, g)
    for _ in range(3):  # gear rattle
        mix_into(out, env(partials(0.04, [2200, 3500, 5200], rng, 0.1), 0.008, 0.0003),
                 rng.uniform(0.02, 0.2), 0.06)
    return fade_out(with_reverb(out, 0.15, 0.3, wet_lp=2000), 0.05)


def metal_click(rng, freqs, tau, amount=1.0):
    return gain(env(partials(0.06, freqs, rng, 0.03), tau, 0.0002), amount)


def casing(rng):
    out = silence(0.3)
    base = [3400, 5500, 7800, 9900]
    for at, g in ((0.0, 1.0), (rng.uniform(0.07, 0.1), 0.45), (rng.uniform(0.13, 0.17), 0.2)):
        mix_into(out, env(partials(0.12, base, rng, 0.04), 0.035, 0.0002), at, g)
        mix_into(out, env(highpass(noise(rng, 0.01), 4000), 0.001, 0.0001), at, g * 0.3)
    return fade_out(out, 0.05)


def scrape(rng, sec, fc):
    return env(biquad(noise(rng, sec), "bp", fc, 2.5), sec / 3, sec / 4)


def main():
    rng = random.Random(1337)

    for i in range(1, 5):  # player rifle: 5.56 carbine, close
        write(f"shoot_{i}", gunshot(rng, body_fc=2800, thump=(180, 55), blast_tau=0.018,
                                     crack_amt=1.0, wet=0.32, tail=0.6), 0.95)
    for i in range(1, 4):  # enemy rifles: darker 7.62, usually heard from further away
        write(f"enemy_shoot_{i}", lowpass(gunshot(rng, body_fc=1700, thump=(140, 45), blast_tau=0.026,
                                                  crack_amt=0.6, wet=0.45, tail=0.7, bright=0.7), 6000), 0.9)
    for i in range(1, 4):
        write(f"impact_wall_{i}", impact_wall(rng), 0.7)
        write(f"impact_flesh_{i}", impact_flesh(rng), 0.8)
        write(f"casing_{i}", casing(rng), 0.5)

    write("enemy_die", body_fall(rng), 0.8)

    hurt = impact_flesh(rng, heavy=True)
    mix_into(hurt, env(sweep(0.25, 90, 60, 0.05), 0.08, 0.002), 0.0, 0.5)
    write("player_hurt", hurt, 0.9)

    die = body_fall(rng)
    mix_into(die, impact_flesh(rng, heavy=True), 0.0, 1.0)
    ring = env([math.sin(TAU * 3800 * i / RATE) for i in range(n(2.0))], 0.8, 0.08)  # ears ringing
    mix_into(die, ring, 0.05, 0.08)
    write("player_die", fade_out(die, 0.3), 0.85)

    # Reload foley.
    mag_out = silence(0.25)
    mix_into(mag_out, metal_click(rng, [3200, 5100, 7300], 0.004), 0.0, 0.8)   # mag release
    mix_into(mag_out, scrape(rng, 0.1, 2200), 0.04, 0.35)                     # mag sliding out
    write("reload_start", fade_out(mag_out, 0.03), 0.55)

    mag_in = silence(0.25)
    mix_into(mag_in, scrape(rng, 0.07, 1900), 0.0, 0.3)
    mix_into(mag_in, metal_click(rng, [1800, 2900, 4400], 0.01), 0.07, 1.0)   # mag seats
    mix_into(mag_in, env(lowpass(noise(rng, 0.05), 600), 0.01, 0.0003), 0.07, 0.6)
    write("reload_end", fade_out(mag_in, 0.03), 0.6)

    empty = list(mag_in)
    mix_into(empty, metal_click(rng, [1200, 2600, 3900, 5200], 0.015), 0.28, 1.2)  # bolt slams home
    mix_into(empty, env(lowpass(noise(rng, 0.06), 400), 0.02, 0.0003), 0.28, 0.9)
    mix_into(empty, env(partials(0.3, [900, 1430], rng, 0.02), 0.08, 0.001), 0.28, 0.12)  # spring ring
    write("reload_end_empty", fade_out(empty, 0.05), 0.65)

    write("dry_fire", metal_click(rng, [4000, 6300, 8100], 0.003), 0.4)

    # Wave start: distant artillery rumble. Wave clear: radio squelch.
    boom = env(lowpass(noise(rng, 2.0), 160), 0.45, 0.02)
    mix_into(boom, env(sweep(1.0, 70, 35, 0.2), 0.3, 0.01), 0.0, 0.7)
    write("wave_start", fade_out(with_reverb(boom, 0.4, 0.8, room=0.88, wet_lp=800), 0.4), 0.7)

    radio = silence(0.45)
    for at, sec in ((0.0, 0.12), (0.2, 0.18)):
        chirp = biquad(noise(rng, sec), "bp", 1800, 1.4)
        mix_into(radio, softclip(chirp, 3.0), at, 0.5)
        mix_into(radio, metal_click(rng, [2500, 3700], 0.002), at, 0.4)
        mix_into(radio, metal_click(rng, [2500, 3700], 0.002), at + sec, 0.4)
    write("wave_clear", fade_out(radio, 0.03), 0.4)

    # ---- added with the pistol and shotgun (appended so earlier clips keep their RNG stream) ----
    for i in range(1, 5):  # 9 mm pistol: snappy, less low end, slide cycles fast
        write(f"pistol_shoot_{i}", gunshot(rng, body_fc=3400, thump=(230, 80), blast_tau=0.012,
                                            crack_amt=0.55, wet=0.28, tail=0.45, bright=1.2), 0.9)
    for i in range(1, 4):  # 12 gauge: big low boom, long blast, no action (the pump is its own sound)
        blast = gunshot(rng, body_fc=1500, thump=(120, 38), blast_tau=0.034,
                        crack_amt=0.35, wet=0.45, tail=0.9, action=False, bright=0.8)
        mix_into(blast, env(lowpass(noise(rng, 0.3), 220), 0.09, 0.002), 0.0, 0.9)  # extra chest punch
        write(f"shotgun_shoot_{i}", fade_out(blast, 0.1), 0.95)

    # Pump: fore-end racked back (click + slide), then slammed forward.
    pump = silence(0.36)
    mix_into(pump, metal_click(rng, [1500, 2600, 3900], 0.008), 0.0, 0.7)
    mix_into(pump, scrape(rng, 0.09, 1500), 0.005, 0.45)
    mix_into(pump, metal_click(rng, [1100, 2100, 3300, 4700], 0.012), 0.13, 1.0)
    mix_into(pump, scrape(rng, 0.07, 1700), 0.17, 0.35)
    mix_into(pump, metal_click(rng, [1300, 2400, 3600, 5000], 0.014), 0.25, 1.2)
    mix_into(pump, env(lowpass(noise(rng, 0.05), 500), 0.012, 0.0003), 0.25, 0.7)
    write("shotgun_pump", fade_out(pump, 0.04), 0.65)

    # One shell thumbed into the tube: plastic/brass slide, spring, latch click.
    shell = silence(0.2)
    mix_into(shell, scrape(rng, 0.05, 1200), 0.0, 0.4)
    mix_into(shell, env(partials(0.1, [620, 1050], rng, 0.03), 0.02, 0.001), 0.03, 0.25)
    mix_into(shell, metal_click(rng, [2300, 3900, 5600], 0.005), 0.055, 0.8)
    write("shell_load", fade_out(shell, 0.03), 0.5)

    # Spent hull hitting the floor: dull plastic with a small brass head ping.
    hull = silence(0.3)
    for at, g in ((0.0, 1.0), (rng.uniform(0.08, 0.11), 0.4), (rng.uniform(0.15, 0.19), 0.15)):
        mix_into(hull, env(biquad(noise(rng, 0.05), "bp", rng.uniform(900, 1300), 1.5), 0.012, 0.0003), at, g)
        mix_into(hull, env(partials(0.08, [2900, 4600], rng, 0.05), 0.015, 0.0002), at, g * 0.25)
    write("shell_casing", fade_out(hull, 0.05), 0.45)

    # Weapon draw: gear rustle and a light metallic handling click.
    draw = silence(0.3)
    mix_into(draw, env(biquad(noise(rng, 0.2), "bp", 900, 0.8), 0.05, 0.03), 0.0, 0.5)
    mix_into(draw, metal_click(rng, [2600, 4200, 6100], 0.006), 0.14, 0.6)
    write("weapon_draw", fade_out(draw, 0.04), 0.45)

    # Kill confirm (UI cue, not a world sound): a muted low knock with a soft
    # tick on top. Own RNG so adding it doesn't change the sounds above.
    krng = random.Random(4242)
    kc = silence(0.25)
    mix_into(kc, env(sweep(0.2, 150, 72, 0.025), 0.05, 0.001), 0.0, 1.0)
    mix_into(kc, env(lowpass(noise(krng, 0.06), 500), 0.012, 0.0005), 0.0, 0.5)
    mix_into(kc, env(partials(0.05, [1900, 2850], krng, 0.02), 0.01, 0.0003), 0.0, 0.18)
    write("kill_confirm", fade_out(kc, 0.05), 0.6)

    # Pickups. Own RNG so they don't change the sounds above.
    prng = random.Random(5150)
    # Gun picked up: grabbed off the floor (cloth/gear rustle), then the action
    # checked with a two-part metallic clack.
    gun = silence(0.42)
    mix_into(gun, env(biquad(noise(prng, 0.16), "bp", 750, 0.9), 0.04, 0.02), 0.0, 0.45)
    mix_into(gun, metal_click(prng, [1400, 2500, 3800, 5200], 0.012), 0.15, 0.9)
    mix_into(gun, scrape(prng, 0.06, 1600), 0.17, 0.3)
    mix_into(gun, metal_click(prng, [1200, 2200, 3500, 4900], 0.015), 0.26, 1.1)
    mix_into(gun, env(lowpass(noise(prng, 0.04), 450), 0.01, 0.0003), 0.26, 0.5)
    write("pickup_gun", fade_out(gun, 0.04), 0.6)

    # Ammo picked up: a cardboard/metal box lifted, rounds shifting inside.
    ammo = silence(0.38)
    mix_into(ammo, env(biquad(noise(prng, 0.08), "bp", 600, 1.2), 0.02, 0.003), 0.0, 0.6)
    for k in range(7):
        at = 0.04 + k * prng.uniform(0.018, 0.034)
        mix_into(ammo, env(partials(0.05, [prng.uniform(3200, 4200), prng.uniform(5600, 7200)], prng, 0.04),
                           0.008, 0.0002), at, prng.uniform(0.25, 0.5))
    mix_into(ammo, env(lowpass(noise(prng, 0.05), 700), 0.015, 0.0005), 0.25, 0.55)
    write("pickup_ammo", fade_out(ammo, 0.04), 0.5)

    # Medkit: a velcro rip and a soft fabric pouch thump.
    med = silence(0.4)
    rip = highpass(noise(prng, 0.2), 1800)
    rip = [x * (0.55 + 0.45 * math.sin(TAU * 70 * i / RATE)) for i, x in enumerate(rip)]  # velcro grain
    mix_into(med, env(rip, 0.07, 0.03), 0.0, 0.5)
    mix_into(med, env(lowpass(noise(prng, 0.08), 400), 0.025, 0.002), 0.24, 0.8)
    write("pickup_med", fade_out(med, 0.05), 0.5)

    # Uzi: 9 mm from a short barrel, so a harsher, boxier bang than the Glock with a
    # short tail (it fires 10 rounds a second), plus the heavy open bolt slamming
    # home. Own RNG so it doesn't change the sounds above.
    urng = random.Random(9019)
    for i in range(1, 5):
        shot = gunshot(urng, body_fc=3000, thump=(210, 75), blast_tau=0.011,
                       crack_amt=0.5, wet=0.22, tail=0.3, action=False, bright=1.1)
        bolt = env(partials(0.04, [1800, 2900, 4300], urng, 0.05), 0.006, 0.0002)
        mix_into(shot, bolt, urng.uniform(0.022, 0.030), 0.16)
        mix_into(shot, env(lowpass(noise(urng, 0.03), 700), 0.008, 0.0003), 0.026, 0.25)
        write(f"smg_shoot_{i}", fade_out(shot, 0.12), 0.88)

    # Melee: a fast swing (cloth and air whoosh, rising then falling band) and a
    # blunt strike (a low body thump with a slap and gear rattle). Own RNG.
    mrng = random.Random(4471)
    for i in range(1, 4):
        sec = mrng.uniform(0.16, 0.2)
        air = noise(mrng, sec)
        # A low band at the ends and a high band in the middle: the pitch of the
        # air rises and falls as the swing passes by.
        low = biquad(air, "bp", 550, 1.2)
        high = biquad(air, "bp", mrng.uniform(1800, 2300), 1.4)
        whoosh = []
        for k in range(len(air)):
            u = math.sin(math.pi * k / len(air))
            whoosh.append(u * u * (low[k] * (1.0 - u) + high[k] * u))
        out = silence(sec + 0.05)
        mix_into(out, whoosh, 0.0, 0.8)
        mix_into(out, env(lowpass(noise(mrng, 0.05), 500), 0.02, 0.004), 0.0, 0.25)  # clothing
        write(f"melee_swing_{i}", fade_out(out, 0.03), 0.45)
    for i in range(1, 4):
        out = silence(0.3)
        mix_into(out, env(lowpass(noise(mrng, 0.15), 220), 0.035, 0.0008), 0.0, 1.3)
        mix_into(out, env(sweep(0.15, 140, 55, 0.025), 0.05, 0.0008), 0.0, 0.8)
        mix_into(out, env(biquad(noise(mrng, 0.05), "bp", mrng.uniform(900, 1300), 1.0), 0.008, 0.0003), 0.0, 0.55)
        for _ in range(2):  # gear rattle
            mix_into(out, env(partials(0.03, [2100, 3300, 4800], mrng, 0.1), 0.006, 0.0003),
                     mrng.uniform(0.01, 0.06), 0.07)
        write(f"melee_hit_{i}", fade_out(softclip(out, 1.5), 0.05), 0.8)

    # Armor vest: velcro cummerbund straps ripped and pressed shut, then the heavy
    # plate carrier settling on the shoulders (a dull, weighty thud with a faint
    # hard-plate knock). Own RNG.
    arng = random.Random(6203)
    vest = silence(0.62)
    for at, sec, g in ((0.0, 0.14, 0.45), (0.17, 0.1, 0.35)):
        rip = highpass(noise(arng, sec), 1600)
        rate = arng.uniform(55, 80)
        rip = [x * (0.55 + 0.45 * math.sin(TAU * rate * i / RATE)) for i, x in enumerate(rip)]
        mix_into(vest, env(rip, sec * 0.45, 0.02), at, g)
    mix_into(vest, env(lowpass(noise(arng, 0.2), 260), 0.05, 0.002), 0.33, 1.2)    # carrier weight
    mix_into(vest, env(sweep(0.18, 110, 60, 0.04), 0.06, 0.002), 0.33, 0.6)
    mix_into(vest, env(biquad(noise(arng, 0.05), "bp", 900, 1.4), 0.012, 0.0005), 0.335, 0.35)  # plate knock
    mix_into(vest, env(lowpass(noise(arng, 0.08), 600), 0.03, 0.004), 0.45, 0.3)   # straps settle
    write("pickup_armor", fade_out(softclip(vest, 1.2), 0.06), 0.55)

    print(f"wrote sounds to {OUT}")


if __name__ == "__main__":
    main()
