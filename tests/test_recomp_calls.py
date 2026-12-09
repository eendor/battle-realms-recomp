"""Relative x86 calls into a function body do not require relocation entries."""
from pathlib import Path
import sys
from types import SimpleNamespace
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "recomp"))
try:
    from recompile import Recompiler
except ModuleNotFoundError as exc:
    if exc.name not in {"capstone", "pefile"}:
        raise
    Recompiler = None


@unittest.skipIf(Recompiler is None, "the recompiler needs capstone and pefile")
class LocalSubroutineCalls(unittest.TestCase):
    def emit(self, code, stored=(), chunks=None):
        start = 0x401000
        end = start + len(code)
        fn = {"ea": start, "end": end, "name": "fixture", "size": len(code),
              "chunks": [{"start": start + low, "end": start + high}
                         for low, high in (chunks or [(0, len(code))])]}
        section = SimpleNamespace(VirtualAddress=0x1000, Misc_VirtualSize=len(code),
                                  get_data=lambda: code)
        pe = SimpleNamespace(OPTIONAL_HEADER=SimpleNamespace(ImageBase=0x400000),
                             sections=[section])
        rc = Recompiler({"functions": [fn], "imports": [], "switches": []}, pe)
        rc.mid_entries = {start: stored}
        rc.emitted_entries = {}
        rc.dropped_entries = []
        source, _, failed = rc.emit_function(fn)
        self.assertEqual(failed, 0)
        return source, rc.emitted_entries

    # call cleanup; inc eax; ret; cleanup: inc ebx; ret
    CODE = bytes.fromhex("e8 02 00 00 00 40 c3 43 c3")

    def test_call_without_a_stored_pointer(self):
        source, public = self.emit(self.CODE)
        self.assertIn("case 0x00401007u: goto L_00401007;", source)
        self.assertIn("cpu->esp -= 4;\n  recomp_mem_write32(mem, cpu->esp, 0x401005u);\n"
                      "  fn_00401000_body(cpu, 0x00401007u);\nL_00401005:", source)
        self.assertEqual(public, {})

    def test_address_taken_cleanup_keeps_its_public_entry(self):
        source, public = self.emit(self.CODE, stored=[0x401007])
        self.assertEqual(source.count("case 0x00401007u:"), 1)
        self.assertEqual(public, {0x401007: "fn_00401000__at_00401007"})

    def test_call_off_instruction_boundary_is_not_a_local_entry(self):
        # call 0x401002 (inside this call instruction); ret
        source, public = self.emit(bytes.fromhex("e8 fd ff ff ff c3"))
        self.assertIn("recomp_lookup(0x401002u)(cpu);", source)
        self.assertNotIn("goto L_00401002;", source)
        self.assertEqual(public, {})

    def test_gap_before_cold_chunk_preserves_fallthrough_address(self):
        # test eax,eax; jz cold; inc eax; [shared tail]; cold: inc ebx; ret.
        source, _ = self.emit(bytes.fromhex("85 c0 74 02 40 c3 43 c3"),
                              chunks=[(0, 5), (6, 8)])
        self.assertIn("goto L_00401006;", source)
        self.assertIn("recomp_lookup(0x401005u)(cpu);\n  return;\nL_00401006:", source)

    def test_nonadjacent_chunk_order_can_fall_through_locally(self):
        # Same instructions, with the shared tail exported as another chunk
        # of this function after the cold chunk.
        source, _ = self.emit(bytes.fromhex("85 c0 74 02 40 c3 43 c3"),
                              chunks=[(0, 5), (6, 8), (5, 6)])
        self.assertIn("  goto L_00401005;\nL_00401006:", source)
        self.assertNotIn("recomp_lookup", source)


@unittest.skipIf(Recompiler is None, "the recompiler needs capstone and pefile")
class StackRelativeOperands(LocalSubroutineCalls.__base__):
    """x86 evaluates esp-relative operands before the push moves esp."""

    emit = LocalSubroutineCalls.emit

    def body_of(self, code):
        source, _ = self.emit(code)
        return source

    def assert_read_before_decrement(self, source, read):
        read_at = source.index(read)
        decrement_at = source.index("cpu->esp -= 4;")
        self.assertLess(read_at, decrement_at, source)

    def test_push_esp_relative_memory(self):
        # push dword ptr [esp+0x10]; ret
        source = self.body_of(bytes.fromhex("ff 74 24 10 c3"))
        self.assert_read_before_decrement(
            source, "recomp_mem_read32(mem, (uint32_t)(cpu->esp + 0x10u))")

    def test_push_esp_pushes_old_value(self):
        # push esp; ret
        source = self.body_of(bytes.fromhex("54 c3"))
        self.assert_read_before_decrement(source, "= cpu->esp;")

    def test_call_esp_relative_reads_target_first(self):
        # call dword ptr [esp+8]; ret
        source = self.body_of(bytes.fromhex("ff 54 24 08 c3"))
        self.assert_read_before_decrement(
            source, "recomp_mem_read32(mem, (uint32_t)(cpu->esp + 0x8u))")


if __name__ == "__main__":
    unittest.main()
