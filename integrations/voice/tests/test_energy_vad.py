import unittest

try:
    import numpy as np
except ImportError:  # optional dependency
    np = None

from integrations.voice import real_adapters as ra


@unittest.skipIf(np is None, "numpy not installed")
class EnergyVadTest(unittest.TestCase):
    def test_silence_false_loud_true(self):
        vad = ra.EnergyVad()
        quiet = (np.random.randint(-50, 50, ra.FRAME)).astype(np.int16).tobytes()
        loud = (np.random.randint(-8000, 8000, ra.FRAME)).astype(np.int16).tobytes()
        for _ in range(10):
            self.assertFalse(vad.is_speech(quiet))
        self.assertTrue(vad.is_speech(loud))

    def test_wrong_size_is_not_speech(self):
        self.assertFalse(ra.EnergyVad().is_speech(b"\0\0"))


if __name__ == "__main__":
    unittest.main()
