import importlib.util
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import call, patch

spec = importlib.util.spec_from_file_location('firmware_power', Path(__file__).resolve().parents[1]
                                             / 'power/firmware_power.py')
mod = importlib.util.module_from_spec(spec)
spec.loader.exec_module(mod)

SILENT = (54000, 54000, 54000)
BALANCED = (85000, 85000, 85000)
PERFORMANCE = (115000, 140000, 115000)


class PowerCaps(unittest.TestCase):
    def test_literal_presets_and_custom_status(self):
        self.assertEqual(mod.PRESETS, {'silent': ('Silent', SILENT), 'balanced': ('Balanced', BALANCED),
                                      'performance': ('Performance', PERFORMANCE)})
        status = mod.snapshot(PERFORMANCE, PERFORMANCE)
        self.assertEqual(status['active'], 'performance')
        self.assertTrue(all(p['available'] for p in status['presets']))
        self.assertEqual(mod.snapshot((50000, 65000, 40000), PERFORMANCE)['active'], '')

    def test_observer_checks_table_version_and_limit_fields(self):
        text = 'PM Table Version: 64020c\n| STAPM LIMIT | 115.000 |\n| PPT LIMIT FAST | 140.000 |\n| PPT LIMIT SLOW | 115.000 |\n'
        with patch.object(mod, 'run', return_value=text) as run:
            self.assertEqual(mod.read_limits(), PERFORMANCE)
            run.assert_called_once_with(mod.RYZENADJ, '--info')
        for output in (text.replace('64020c', '64020f'), text.replace('115.000', 'nan'), text.replace('115.000', '0.000')):
            with patch.object(mod, 'run', return_value=output), self.assertRaises(RuntimeError):
                mod.read_limits()

    def test_rejects_raw_values_and_unknown_commands(self):
        with patch.object(mod, 'run') as run:
            for args in (['set', '140000'], ['set', 'silent', 'extra'], ['status', 'set'], []):
                with self.assertRaisesRegex(RuntimeError, 'Usage:'):
                    mod.main(args)
            run.assert_not_called()

    def test_readback_must_match(self):
        with patch.object(mod, 'run') as run, patch.object(mod.time, 'sleep'), patch.object(mod, 'read_limits', return_value=BALANCED):
            with self.assertRaisesRegex(RuntimeError, 'readback'):
                mod.write_verified(SILENT)
            run.assert_called_once_with(mod.RYZENADJ, '--stapm-limit=54000', '--fast-limit=54000', '--slow-limit=54000')

    def test_noop_and_rollback(self):
        with patch.object(mod, 'write_verified') as write:
            self.assertEqual(mod.apply_preset('performance', PERFORMANCE, PERFORMANCE), PERFORMANCE)
            write.assert_not_called()
            write.side_effect = [RuntimeError('partial write'), PERFORMANCE]
            with self.assertRaisesRegex(RuntimeError, 'Previous limits restored'):
                mod.apply_preset('silent', PERFORMANCE, PERFORMANCE)
            self.assertEqual(write.call_args_list, [call(SILENT), call(PERFORMANCE)])
        with patch.object(mod, 'write_verified', side_effect=RuntimeError('bad readback')):
            with self.assertRaisesRegex(RuntimeError, 'Rollback not verified'):
                mod.apply_preset('silent', PERFORMANCE, PERFORMANCE)

    def test_first_read_limits_are_stable_and_fail_closed(self):
        with TemporaryDirectory() as folder:
            file = Path(folder) / 'caps.json'
            with patch.object(mod, 'INITIAL_LIMITS', file):
                self.assertEqual(mod.initial_limits(PERFORMANCE), PERFORMANCE)
                self.assertEqual(mod.initial_limits(SILENT), PERFORMANCE)
                for contents in ('{', '[]', '[true, 85000, 85000]'):
                    file.write_text(contents)
                    with self.assertRaisesRegex(RuntimeError, 'saved power envelope'):
                        mod.initial_limits(SILENT)

    def test_ceiling_guards_all_fields_but_can_restore_performance_after_lowering(self):
        mixed = (115000, 140000, 70000)
        self.assertEqual([p['available'] for p in mod.snapshot(mixed, mixed)['presets']], [True, False, False])
        with patch.object(mod, 'write_verified', return_value=PERFORMANCE) as write:
            for ceiling in (SILENT, BALANCED, mixed):
                with self.assertRaisesRegex(RuntimeError, 'exceeds the limits'):
                    mod.apply_preset('performance', SILENT, ceiling)
            write.assert_not_called()
            self.assertEqual(mod.apply_preset('performance', SILENT, PERFORMANCE), PERFORMANCE)
            write.assert_called_once_with(PERFORMANCE)


if __name__ == '__main__':
    unittest.main()
