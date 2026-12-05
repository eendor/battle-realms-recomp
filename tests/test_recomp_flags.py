"""Dead lazy-flag store elimination in the lifter must never drop a store
that some instruction can still observe."""
from __future__ import annotations

from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "recomp"))
try:
    from recompile import Recompiler, drop_dead_flag_stores
except ImportError:  # capstone / pefile missing
    Recompiler = None


def decode(code: bytes) -> list:
    section = type("S", (), {"VirtualAddress": 0x1000, "Misc_VirtualSize": len(code),
                             "get_data": lambda self: code})()
    pe = type("P", (), {"OPTIONAL_HEADER": type("O", (), {"ImageBase": 0x400000})(),
                        "sections": [section]})()
    rc = Recompiler({"functions": [], "imports": [], "switches": []}, pe)
    rc.begin_function()
    insns = list(rc.md.disasm(code, 0x401000))
    rc._chunks = [{"start": 0x401000, "end": 0x401000 + len(code)}]
    rc._targets = set()
    rc._decoded = {i.address for i in insns}
    rc._fn_ea = 0x401000
    rc._local_calls = set()
    out = []
    for insn in insns:
        out.append((insn.address, insn, rc.translate(insn, insn.address),
                    f"{insn.mnemonic} {insn.op_str}"))
    return out


def has_flag_stores(entry) -> bool:
    return any("cpu->flags_op =" in s for s in entry[2])


@unittest.skipIf(Recompiler is None, "the recompiler needs capstone and pefile")
class DeadFlagStores(unittest.TestCase):
    def test_overwritten_compare_is_dropped(self):
        # add eax, 1 ; mov ecx, eax ; cmp eax, 2 ; jb ...
        d = decode(bytes.fromhex("83c001" "89c1" "83f802" "72fe"))
        self.assertEqual(drop_dead_flag_stores(d), 1)
        self.assertFalse(has_flag_stores(d[0]))
        self.assertTrue(has_flag_stores(d[2]))  # read by jb

    def test_setcc_keeps_producer(self):
        # cmp eax, ebx ; setb cl ; cmp eax, 2
        d = decode(bytes.fromhex("39d8" "0f92c1" "83f802"))
        self.assertEqual(drop_dead_flag_stores(d), 0)
        self.assertTrue(has_flag_stores(d[0]))

    def test_carry_consumer_keeps_producer(self):
        # add eax, ebx ; adc edx, 0 ; cmp eax, 2
        d = decode(bytes.fromhex("01d8" "83d200" "83f802"))
        self.assertTrue(has_flag_stores(d[0]))
        drop_dead_flag_stores(d)
        self.assertTrue(has_flag_stores(d[0]))

    def test_inc_keeps_carry_producer(self):
        # add eax, ebx ; inc ecx (preserves CF) ; cmp eax, 2
        d = decode(bytes.fromhex("01d8" "41" "83f802"))
        drop_dead_flag_stores(d)
        self.assertTrue(has_flag_stores(d[0]))

    def test_call_keeps_producer(self):
        # cmp eax, ebx ; call $+5 ; cmp eax, 2
        d = decode(bytes.fromhex("39d8" "e800000000" "83f802"))
        self.assertEqual(drop_dead_flag_stores(d), 0)

    def test_lahf_keeps_producer(self):
        # cmp eax, ebx ; lahf ; cmp eax, 2
        d = decode(bytes.fromhex("39d8" "9f" "83f802"))
        self.assertEqual(drop_dead_flag_stores(d), 0)


if __name__ == "__main__":
    unittest.main()
