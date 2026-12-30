import contextlib
import io
import json
from pathlib import Path
import runpy
import unittest
from unittest.mock import patch

cli = runpy.run_path(str(Path(__file__).resolve().parents[1] / 'evo-x3-fan-control'))
BASE = bytes.fromhex('03 2d 32 50 0f 05 2d 32 50 0f 05')


class ServiceOwnership(unittest.TestCase):
    def test_exclusive_during_service_start_and_cleanup(self):
        with patch('builtins.open'), patch('fcntl.flock'), patch.object(Path, 'exists', return_value=True), \
                patch('os.open', return_value=123), patch('os.close'):
            with self.assertRaisesRegex(OSError, 'systemd'):
                with cli['device'](False):
                    self.fail('CLI accessed service-owned module')


class Controller(unittest.TestCase):
    def setUp(self):
        self.mem = bytearray(256)
        self.mem[80:91] = BASE
        self.mem[112:123] = bytes.fromhex('48 00 00 00 00 00 10 94 00 10 fb 00')
        self.writes = []
        self.writable = False
        self.fail = None
        self.start = cli['main'].__globals__
        self.enterContextCompat(patch.dict(self.start, device=self.device, identify=lambda: None))
        self.enterContextCompat(patch('os.pread', lambda fd, n, pos: bytes(self.mem[pos:pos+n])))
        self.enterContextCompat(patch('os.pwrite', self.write))

    def enterContextCompat(self, manager):
        manager.start()
        self.addCleanup(manager.stop)

    @contextlib.contextmanager
    def device(self, writable):
        self.writable = writable
        yield 123

    def write(self, fd, data, pos):
        self.assertTrue(self.writable)
        self.assertIn(pos, range(81, 91))
        self.assertEqual(len(data), 1)
        self.writes.append(pos)
        if len(self.writes) != self.fail:
            self.mem[pos] = data[0]
        return 1

    def call(self, args):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            cli['main'](args.split())
        return out.getvalue()

    def test_status(self):
        data = json.loads(self.call('status --json'))
        self.assertEqual(data['rpm'], [4244, 4347])
        self.assertEqual(data['temperature'], 72)
        self.assertFalse(self.writable)

    def test_dry_run(self):
        self.assertIn('slope', self.call('set --fan all --slope 1 --dry-run'))
        self.assertFalse(self.writable)
        self.assertFalse(self.writes)

    def test_fan1(self):
        self.call('set --fan 1 --slope 1')
        self.assertEqual(self.writes, [0x55])
        self.assertEqual(self.mem[0x55], 1)

    def test_fan2_guard(self):
        with self.assertRaises(ValueError):
            self.call('set --fan 2 --slope 2')
        self.assertFalse(self.writes)
        self.call('set --fan 2 --slope 2 --experimental-fan2')
        self.assertEqual(self.writes, [0x5a])

    def test_export_apply(self):
        profile = self.call('export')
        self.call('set --fan 1 --off-temp 35 --start-temp 40 --start-pwm 45')
        with patch('sys.stdin', io.StringIO(profile)):
            self.call('apply -')
        self.assertEqual(self.mem[80:91], BASE)
        self.assertLess(self.writes.index(81), self.writes.index(82))
        self.assertLess(self.writes[::-1].index(81), self.writes[::-1].index(82))

    def test_unsafe(self):
        for flags in ('--slope 0', '--start-temp 45', '--start-pwm 99', '--full-temp 105'):
            with self.assertRaises(ValueError):
                self.call('set --fan 1 ' + flags)
        self.mem[80] = 2
        with self.assertRaises(ValueError):
            self.call('set --fan 1 --slope 2')
        self.assertFalse(self.writes)

    def test_invalid_profile_never_opens_writable(self):
        profile = json.loads(self.call('export'))
        profile['fans'][0]['slope'] = True
        with patch('sys.stdin', io.StringIO(json.dumps(profile))):
            with self.assertRaises(ValueError):
                self.call('apply -')
        self.assertFalse(self.writable)

    def test_hot(self):
        self.mem[112] = 86
        with self.assertRaises(OSError):
            self.call('set --fan 1 --slope 1')
        self.assertFalse(self.writes)

    def test_bad_hardware(self):
        with patch('pathlib.Path.read_text', side_effect=['GMKtec', 'EVO-X3', 'unknown']):
            with self.assertRaises(ValueError):
                cli['identify']()

    def test_partial_rollback(self):
        self.fail = 2
        with self.assertRaises(OSError):
            self.call('set --fan 1 --off-temp 35 --start-temp 40')
        self.assertEqual(self.mem[80:91], BASE)

    def test_duration(self):
        with patch('time.sleep') as sleep:
            self.call('set --fan 1 --slope 1 --duration 1')
        sleep.assert_called()
        self.assertEqual(self.writes, [85, 85])
        self.assertEqual(self.mem[80:91], BASE)

    def test_interrupt(self):
        with patch('time.sleep', side_effect=KeyboardInterrupt):
            with self.assertRaises(KeyboardInterrupt):
                self.call('set --fan 1 --slope 1 --duration 10')
        self.assertEqual(self.mem[80:91], BASE)
