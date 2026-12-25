#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""How an ink mixture looks to the scanner: a Yule-Nielsen Neugebauer model.

Each plane's ink fraction becomes an area coverage a = 1 - (1 - x)^g. The 16
overprints of C, M, Y and K then mix by area, in linear light to the power
1/n. The overprint colours, g per plane and n are fitted to patches of known
ink. What that leaves over is smooth in the ink amounts, so it is
interpolated from the same patches (Gaussian-process regression). Needs numpy.
"""
import numpy as np

# Ink scale for judging how alike two mixtures are: 1 is linear, lower values
# spread out light tints. Too low makes a trace of ink look like a new colour.
POWER = 0.8
LIMITS = np.array([0.750, 0.750, 0.750, 0.940])  # the most ink measured


def _areas(ink, g):
    a = 1 - (1 - np.clip(np.asarray(ink) / LIMITS, 0, 1) * 0.98) ** np.asarray(g)
    w = np.ones(a.shape[:-1] + (1,))
    for i in range(4):
        w = np.concatenate([w * (1 - a[..., i:i + 1]), w * a[..., i:i + 1]], axis=-1)
    return w


class InkModel:
    def __init__(self, g, n, primaries):
        self.g, self.n, self.primaries = g, n, primaries
        self.known = None

    def _base(self, ink):
        """Cube root of linear RGB, roughly even in lightness."""
        return np.maximum(_areas(ink, self.g) @ self.primaries, 1e-4) ** (self.n / 3)

    def _kernel(self, a, b):
        a, b = np.clip(a / LIMITS, 0, 1) ** POWER, np.clip(b / LIMITS, 0, 1) ** POWER
        d2 = ((a[:, None, :] - b[None, :, :]) ** 2).sum(-1)
        return np.exp(-d2 / (2 * self.reach ** 2))

    def learn_residual(self, ink, target, reach=0.25, noise=0.2):
        """noise: patch-to-patch variance as a share of the residual's."""
        self.reach = reach
        rest = np.cbrt(np.clip(target, 0, None)) - self._base(ink)
        k = self._kernel(ink, ink) + noise * np.eye(len(ink))
        self.known, self.weights = ink, np.linalg.solve(k, rest)

    def linear(self, ink):
        ink = np.atleast_2d(np.asarray(ink, float))
        v = self._base(ink)
        if self.known is not None:
            v = v + self._kernel(ink, self.known) @ self.weights
        return np.maximum(v, 1e-3) ** 3

    @staticmethod
    def _primaries(ink, target, g, n, ridge=0.02):
        w = _areas(ink, g)
        y = np.clip(target, 1e-4, None) ** (1 / n)
        # Weakly pull overprints no patch pins down towards solid single inks
        # multiplied together.
        first = np.linalg.lstsq(np.vstack([w, 0.1 * np.eye(16)]),
                                np.vstack([y, np.zeros((16, 3))]), rcond=None)[0]
        single = [first[1 << (3 - i)] / first[0] for i in range(4)]
        prior = np.array([first[0] * np.prod([single[i] for i in range(4)
                                              if k >> (3 - i) & 1] or [np.ones(3)], axis=0)
                          for k in range(16)])
        return np.linalg.lstsq(np.vstack([w, ridge * len(ink) ** 0.5 * np.eye(16)]),
                               np.vstack([y, ridge * len(ink) ** 0.5 * prior]), rcond=None)[0]

    @classmethod
    def fit(cls, ink, target):
        ink, target = np.asarray(ink, float), np.asarray(target, float)

        def cost(p):
            g, n = p[:4], p[4]
            m = cls(g, n, cls._primaries(ink, target, g, n))
            return float(np.mean((m._base(ink) - np.cbrt(np.clip(target, 0, None))) ** 2))
        best = np.array([1.2, 1.2, 1.2, 1.2, 2.0])
        value, step = cost(best), 0.3
        while step > 0.01:
            improved = False
            for i in range(5):
                for sign in (1, -1):
                    trial = best.copy()
                    trial[i] = np.clip(trial[i] + sign * step, 0.4 if i < 4 else 1.0, 8.0)
                    c = cost(trial)
                    if c < value - 1e-10:
                        best, value, improved = trial, c, True
            if not improved:
                step /= 2
        return cls(best[:4], best[4], cls._primaries(ink, target, best[:4], best[4]))
