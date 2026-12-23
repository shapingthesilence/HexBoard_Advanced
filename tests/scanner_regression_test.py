import sys
import json
import unittest
from unittest.mock import Mock
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
from scanner_regression import assess, assess_snapshot, query_fields

class RegressionGateTests(unittest.TestCase):
    def setUp(self):
        self.limits = json.loads((Path(__file__).parent / 'scanner_limits.json').read_text())
        self.first = dict(frame=20, settle_us=30, timing_epoch=2, window_frames=1, window_overruns=0,
                          window_invalid_frames=0, period_min_us=893, period_max_us=893,
                          window_scan_max_us=897,
                          jitter_pp_us=0, jitter_samples=1, valid=133, processed=133,
                          queue_dropped=0, queue_gaps=0, window_slack_min_us=8,
                          timing_state='measuring')
        self.last = dict(self.first, frame=3520, window_frames=3501, jitter_samples=3501)
    def check(self):
        return assess([self.first, self.last], 2, self.limits, 3)
    def test_audio_update_during_startup(self):
        device = Mock()
        stream = iter(['updater,stage=transferring', 'updater,stage=programming_and_rebooting',
                       'board,firmware=p2-main-web-1', 'cal,status=loaded'])
        def query(command, done, timeout):
            return [next(line for line in stream if done(line))]
        device.query.side_effect = query
        self.assertEqual(query_fields(device, 'cal status', 'cal,status=', startup=True), {'status': 'loaded'})
        self.assertEqual([call.args[2] for call in device.query.call_args_list], [5, 120])

    def test_no_retry_on_silent_board(self):
        device = Mock()
        device.query.side_effect = TimeoutError()
        with self.assertRaises(TimeoutError):
            query_fields(device, 'board status', 'board,firmware=', startup=True)
        device.query.assert_called_once()

    def test_valid(self): self.assertEqual(self.check(), [])
    def test_bad_unsampled_frame(self):
        self.last['window_overruns'] = 1
        self.assertTrue(self.check())
    def test_stale_reset(self):
        self.last['timing_epoch'] = 1
        self.assertTrue(self.check())
    def test_reboot(self):
        self.last['frame'] = 1
        self.assertTrue(self.check())
    def test_missing_telemetry(self):
        del self.last['window_frames']
        self.assertTrue(self.check())
    def test_short_window(self):
        self.last['window_frames'] = 10
        self.assertTrue(self.check())
    def test_jitter(self):
        self.last['jitter_pp_us'] = 1
        self.last['period_min_us'] = 892
        self.assertTrue(self.check())
    def test_one_us_period_regression(self):
        self.last['period_min_us'] = self.last['period_max_us'] = 894
        self.assertTrue(self.check())
    def test_bounded_completion_overlap(self):
        for completion in (898, 914, 919, 923):
            with self.subTest(completion=completion):
                self.last['window_scan_max_us'] = completion
                self.assertEqual(self.check(), [])
    def test_completion_misses_next_settle(self):
        self.last['window_scan_max_us'] = 924
        self.assertTrue(self.check())
    def test_completion_bound_tracks_actual_period(self):
        self.first['period_min_us'] = self.first['period_max_us'] = 892
        self.last['period_min_us'] = self.last['period_max_us'] = 892
        self.last['window_scan_max_us'] = 923
        self.assertIn('processing completion exceeds next-frame settle window', self.check())
    def test_slack_exhausted(self):
        self.last['window_slack_min_us'] = 0
        self.assertTrue(self.check())
    def test_lost_slack_evidence(self):
        self.last['window_slack_min_us'] = 9
        self.assertTrue(self.check())
    def test_processed_frames_fall_behind(self):
        self.last['window_frames'] -= 1
        self.last['jitter_samples'] -= 1
        self.assertIn('frame progress and processed window disagree', self.check())
    def test_startup_uses_same_completion_and_slack_contract(self):
        sample = dict(self.first, window_scan_max_us=919)
        self.assertEqual(assess_snapshot(sample, self.limits), [])
        sample['window_slack_min_us'] = 0
        self.assertTrue(assess_snapshot(sample, self.limits))
    def test_erased_evidence(self):
        self.first['window_overruns'] = 1
        self.assertTrue(self.check())
    def test_malformed_telemetry(self):
        self.last['period_max_us'] = 'bad'
        self.assertTrue(self.check())
    def test_negative_telemetry(self):
        self.last['window_overruns'] = -1
        self.assertTrue(self.check())
    def test_settle(self):
        self.last['settle_us'] = 40
        self.assertTrue(self.check())

if __name__ == '__main__': unittest.main()
