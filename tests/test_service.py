from pathlib import Path
import runpy
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import Mock, call


class ServiceModule(unittest.TestCase):
    def setUp(self):
        tmp = TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.marker = self.root / 'owned'
        self.support = self.root / 'module/parameters/write_support'
        self.probe = Mock()
        helper = Path(__file__).resolve().parents[1] / 'daemon/ec-module'
        self.manage = runpy.run_path(str(helper))['manage']

    def run_action(self, action):
        self.manage(action, self.root / 'module', self.marker, self.probe)

    def test_refuse_preloaded_and_never_unload_it(self):
        self.support.parent.mkdir(parents=True)
        self.support.write_text('Y')
        with self.assertRaises(RuntimeError):
            self.run_action('start')
        self.run_action('stop')
        self.probe.assert_not_called()
        self.assertEqual(self.support.read_text(), 'Y')

    def test_failed_load_does_not_claim_module(self):
        self.probe.side_effect = OSError
        with self.assertRaises(OSError):
            self.run_action('start')
        self.run_action('stop')
        self.assertEqual(self.probe.call_count, 1)

    def test_stop_disables_writes_even_if_unload_fails(self):
        self.run_action('start')
        self.support.parent.mkdir(parents=True)
        self.support.write_text('Y')
        self.probe.side_effect = OSError
        with self.assertRaises(OSError):
            self.run_action('stop')
        self.assertEqual(self.support.read_text(), '0')
        self.probe.side_effect = None
        self.run_action('stop')
        self.run_action('stop')
        self.assertEqual(self.probe.call_args_list, [call('--first-time', 'ec_sys', 'write_support=1'),
                                                   call('-r', 'ec_sys'), call('-r', 'ec_sys')])
