import importlib.util
import json
from pathlib import Path
import unittest

spec = importlib.util.spec_from_file_location('collect_perf', Path(__file__).resolve().parents[1] / 'collect_perf.py')
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)


def sample(seq, seconds, frames, payload):
    return dict(schema=1, session=1, seq=seq, at_us=seconds * 1000000,
                window_us=1000000, age_us=100, running=1, rates_valid=1,
                cpu_valid=1, v1_busy_x10=250, heap_valid=1, heap_free=12000000,
                counters={'submitted': frames, 'payload_bytes': payload},
                timing_window_us={k: [0, 0, 0] for k in module.STAGES})


class CollectorTests(unittest.TestCase):
    def test_uart_prompt_and_64bit(self):
        s = sample(1, 1, 50, 2**40)
        self.assertEqual(module.parse_line(('\x1b[32mshell> PERF ' + json.dumps(s) + '\r\n').encode())['counters']['payload_bytes'], 2**40)
        self.assertIsNone(module.parse_line(b'usb_display perf\r\n'))
        with self.assertRaises(ValueError):
            module.parse_line(b'PERF {truncated')

    def test_missed_windows_use_elapsed_and_counter_delta(self):
        report = module.summarize([sample(1, 1, 50, 2500000), sample(3, 3, 150, 7500000)])[0]
        self.assertEqual(report['submitted_fps'], 50)
        self.assertEqual(report['payload_MB_s'], 2.5)
        self.assertEqual(report['window_coverage_pct'], 50)
        self.assertEqual(report['cpu_coverage_pct'], 50)
        self.assertEqual(report['missed_sequences'], 1)

    def test_restart_and_invalid_fields(self):
        a, b = sample(1, 1, 50, 100), sample(2, 2, 100, 200)
        c, d = sample(1, 1, 1, 1), sample(2, 2, 2, 2)
        self.assertEqual(len(module.summarize([a, b, c, d])), 2)
        a.update(cpu_valid=0, heap_valid=0, rates_valid=0)
        row = module.flatten(a)
        self.assertIsNone(row['v1_busy_x10'])
        self.assertIsNone(row['heap_free'])
        self.assertIsNone(row['decode_avg_us'])
        self.assertIsNone(row['submit_fps_x10'])


if __name__ == '__main__':
    unittest.main()
