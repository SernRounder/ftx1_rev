"""Deterministic 16 kHz Morse and noise fixtures."""

from array import array
import math
import random

RATE = 16000


LEAD_IN_SAMPLES = RATE // 5


ALPHABET = dict(zip("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789",
                    ".- -... -.-. -.. . ..-. --. .... .. .--- -.- .-.. -- -. --- "
                    ".--. --.- .-. ... - ..- ...- .-- -..- -.-- --.. "
                    "----- .---- ..--- ...-- ....- ..... -.... --... ---.. ----.".split(), strict=True))


class Colored:
    """Band-limited noise: adjacent samples correlate like real AF output."""

    def __init__(self, rng, amp):
        self.rng, self.amp = rng, amp
        self.window = [0.0, 0.0, 0.0, 0.0]

    def next(self):
        self.window = self.window[1:] + [self.rng.uniform(-self.amp, self.amp)]
        return sum(self.window) / 2


def audio(segments, pitch, *, noise=0, jitter=0, pause_units=7, soft=0):
    """soft: fixed rise/fall time in milliseconds, like real keying shaping."""
    rng = random.Random(2120)
    gen = Colored(rng, noise) if noise else None
    output = array("h")

    def interval(mark, units, dot):
        count = round(units * dot * (1 + rng.uniform(-jitter, jitter)))
        start = len(output)
        ramp = round(soft * RATE / 1000)
        for i in range(count):
            level = 1.0
            if ramp:
                level = min(1.0, min(i, count - 1 - i) / ramp)
            value = (gen.next() if gen else 0)
            if mark:
                value += 4000 * level * math.sin(2 * math.pi * pitch * (start + i) / RATE)
            output.append(int(round(value)))

    interval(False, 1, LEAD_IN_SAMPLES)
    for text, wpm in segments:
        dot = RATE * 1.2 / wpm
        words = text.split()
        for word_index, word in enumerate(words):
            for letter_index, letter in enumerate(word):
                for mark_index, mark in enumerate(ALPHABET[letter]):
                    if mark_index:
                        interval(False, 1, dot)
                    interval(True, 1 if mark == "." else 3, dot)
                if letter_index + 1 < len(word):
                    interval(False, 3, dot)
            if word_index + 1 < len(words):
                interval(False, 7, dot)
        interval(False, pause_units, dot)
    return output


def quiet_noise():
    noise = Colored(random.Random(11), 5)
    return array("h", (round(noise.next()) for _ in range(RATE * 8)))
