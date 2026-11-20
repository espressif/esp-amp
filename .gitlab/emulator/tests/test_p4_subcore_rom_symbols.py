# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Protect the subcore runtime link policy without requiring firmware builds."""
import importlib.util
from pathlib import Path
import unittest

path = Path(__file__).resolve().parents[2] / 'common' / 'check_p4_subcore_rom_symbols.py'
spec = importlib.util.spec_from_file_location('check_p4_subcore_rom_symbols', path)
check = importlib.util.module_from_spec(spec)
spec.loader.exec_module(check)


class RuntimeSymbols(unittest.TestCase):
    def test_rom_libc_entry_is_rejected(self):
        self.assertEqual(['memset'], check.forbidden_symbols('memset A 4fc00268\n', {('memset', 0x4FC00268)}))

    def test_compiler_helper_and_private_aliases(self):
        symbols = '__adddf3 A 4fc00738\nmalloc T 4ff64000 20\nesp_rom_delay_us A 4fc0003c\n'
        exports = {('__adddf3', 0x4FC00738), ('malloc', 0x4FC00300)}
        self.assertEqual(['__adddf3'], check.forbidden_symbols(symbols, exports))

    def test_picolibc_absolute_alias_is_accepted(self):
        exports = {('vfprintf', 0x4FC003C0)}
        self.assertEqual([], check.forbidden_symbols('vfprintf A 0 a66\n', exports))
        self.assertEqual([], check.forbidden_symbols('vfprintf A 4ff64000\n', exports))
        self.assertEqual(['vfprintf'], check.forbidden_symbols('vfprintf A 4fc003c0\n', exports))

    def test_rom_managed_state_in_sram_is_rejected_for_each_revision(self):
        exports = {('syscall_table_ptr', 0x4FF3FFE4), ('syscall_table_ptr', 0x4FFBFFE4)}
        for address in (0x4FF3FFE4, 0x4FFBFFE4):
            with self.subTest(address=address):
                symbols = f'syscall_table_ptr A {address:x}\n'
                self.assertEqual(['syscall_table_ptr'], check.forbidden_symbols(symbols, exports))

    def test_sdk_export_variants(self):
        import tempfile
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            (root / 'esp32p4.rom.eco0_4.newlib.ld').write_text('memset = 0x4fc00268;\n')
            (root / 'esp32p4.rom.libgcc.ld').write_text('PROVIDE ( __adddf3 = 0x4fc00738 );\n')
            (root / 'esp32p4.rom.api.ld').write_text('esp_rom_delay_us = ets_delay_us;\n')
            self.assertEqual({('memset', 0x4FC00268), ('__adddf3', 0x4FC00738)}, check.runtime_exports(root))

    def test_missing_export_data_is_an_error(self):
        import tempfile
        with tempfile.TemporaryDirectory() as name:
            with self.assertRaises(RuntimeError):
                check.runtime_exports(Path(name))

    def test_empty_nm_output_cannot_pass(self):
        with self.assertRaises(ValueError):
            check.forbidden_symbols('', {('malloc', 0x4FC00300)})
