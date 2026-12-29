"""Reads nvoglv64.dll files (NVIDIA OpenGL driver, x64) and tells whether the second pool can appear.

    python classify_driver.py nvoglv64.dll [more files or folders ...] [--markdown]

Nothing is loaded or run: the file is only read. Python 3.8 or later, no packages.

The thread's pool is freed before DllMain(DLL_THREAD_DETACH) runs, in an FLS or a TLS callback. What decides is
where the driver's general malloc gets its memory: if that is the thread's pool, an allocation in DllMain creates
a second one. If it is the Windows heap, nothing is left behind.
"""
import re
import struct
import sys
from pathlib import Path


def pattern(text):
    """'48 8b ? c3' -> compiled bytes pattern, '?' is any byte."""
    return re.compile(b"".join(b"." if b == "?" else re.escape(bytes.fromhex(b)) for b in text.split()), re.S)


# TLS callback that only forwards thread and process exit to the pool cleanup (last 4 bytes: jump distance)
TLS_CLEANUP = pattern("85 d2 74 ? 83 fa 03 75 ? 33 c9 e9 ? ? ? ?")

# The C runtime's dispatcher calling the driver's DllMain
DLLMAIN_CALL = pattern("4c 8b c6 8b d7 49 8b ce e8 ? ? ? ? 8b d8 89 44 24 30 83 ff 01 75")

# Allocation from the calling thread's pool: reads the thread's TLS block and takes the pool pointer from it
POOL_MALLOC = pattern("48 89 5c 24 08 57 48 83 ec 20 65 48 8b 04 25 58 00 00 00 48 8b d9 8b 15 ? ? ? ? 48 8b 3c d0")

# Thread exit code in DllMain that allocates 16 bytes through the driver's malloc table.
# It is used here because it names the table: "mov rax, [table]" / "mov ecx, 10h" / "call rax"
TABLE_USER = pattern("48 89 5c 24 08 57 48 83 ec 20 0f b6 05 ? ? ? ? 0f b6 da 8b f9 90 84 c0 74 ? "
                     "48 8b 05 ? ? ? ? b9 10 00 00 00 ff d0")
TABLE_OPERAND = 30                      # where the distance to the table is within TABLE_USER

STORE = pattern("48 8d 05 ? ? ? ? 48 89 05 ? ? ? ?")     # lea rax, [function] / mov [slot], rax


class Driver:
    def __init__(self, path):
        raw = Path(path).read_bytes()
        pe = struct.unpack_from("<I", raw, 0x3C)[0]
        if raw[:2] != b"MZ" or raw[pe:pe + 4] != b"PE\0\0" or struct.unpack_from("<H", raw, pe + 4)[0] != 0x8664:
            raise ValueError("not an x64 DLL")
        count, optional = struct.unpack_from("<H", raw, pe + 6)[0], struct.unpack_from("<H", raw, pe + 20)[0]
        self.base = struct.unpack_from("<Q", raw, pe + 48)[0]
        # lay the sections out as Windows does, so that offsets below are relative virtual addresses
        image = bytearray(struct.unpack_from("<I", raw, pe + 80)[0])
        for i in range(count):
            size, address, rawSize, rawStart = struct.unpack_from("<4I", raw, pe + 24 + optional + 40 * i + 8)
            n = min(size, rawSize)
            image[address:address + n] = raw[rawStart:rawStart + n]
        self.image, self.version = bytes(image), self._version(raw)

    @staticmethod
    def _version(raw):
        """File version 32.0.16.2147 -> 621.47"""
        at = raw.rfind(struct.pack("<I", 0xFEEF04BD))    # signature of the version resource
        if at < 0:
            return "?"
        high, low = struct.unpack_from("<2I", raw, at + 8)
        digits = "%d%04d" % (low >> 16, low & 0xFFFF)
        return digits[-5:-2] + "." + digits[-2:]

    def target(self, operand):
        """Address that a 4-byte relative operand points to."""
        return operand + 4 + struct.unpack_from("<i", self.image, operand)[0]

    def only(self, compiled, name):
        found = [m.start() for m in compiled.finditer(self.image)]
        if len(found) != 1:
            raise ValueError("%s: %d matches, expected 1" % (name, len(found)))
        return found[0]

    def allocates_from(self, function, poolMalloc):
        """'pool' or 'Windows', from the first call or jump of a small wrapper function."""
        code = self.image[function:function + 32]
        for i in range(len(code) - 6):
            if code[i] in (0xE8, 0xE9) and self.target(function + i + 1) == poolMalloc:
                return "pool"
            if code[i] == 0xFF and code[i + 1] in (0x15, 0x25):      # call or jump through the import table
                return "Windows"
        raise ValueError("unknown allocator at +0x%x" % function)

    def classify(self):
        result = {"version": self.version}

        cleanup = [m.start() for m in TLS_CLEANUP.finditer(self.image)]
        result["cleanup"] = "TLS" if len(cleanup) == 1 else "FLS" if not cleanup else "?"
        if cleanup:
            result["cleanup at"] = self.target(cleanup[0] + 12)
            # three calls in the dispatcher look alike; this one is followed by a check for DLL_PROCESS_ATTACH
            call = self.only(DLLMAIN_CALL, "DllMain call") + 8
            result["call at"], result["DllMain at"] = call, self.target(call + 1)

        poolMalloc = POOL_MALLOC.search(self.image)
        if not poolMalloc:
            raise ValueError("pool allocator not found")
        slot = self.target(self.only(TABLE_USER, "malloc table") + TABLE_OPERAND)
        initial = struct.unpack_from("<Q", self.image, slot)[0] - self.base
        result["malloc in file"] = self.allocates_from(initial, poolMalloc.start())
        # code that writes the table while the driver runs (from 610.47: setting 0x20AFAFD7, which selects the pool by default)
        written = {self.allocates_from(self.target(m.start() + 3), poolMalloc.start())
                   for m in STORE.finditer(self.image) if self.target(m.start() + 10) == slot}

        usesPool = result["malloc in file"] == "pool" or "pool" in written
        result["malloc"] = "pool" if usesPool else "Windows"
        result["affected"] = usesPool
        return result


def main(arguments):
    markdown = "--markdown" in arguments
    files = []
    for name in (a for a in arguments if not a.startswith("--")):
        files += sorted(Path(name).rglob("nvoglv64.dll")) if Path(name).is_dir() else [Path(name)]
    if not files:
        print(__doc__)
        return 2
    failed, rows = 0, []
    for file in files:
        try:
            rows.append(Driver(file).classify())
        except (OSError, ValueError, struct.error) as error:
            failed += 1
            print("%s: %s" % (file, error), file=sys.stderr)
    place = lambda row, key: "+0x%x" % row[key] if key in row else "-"
    line = "| %s | %s | %s | %s | %s | %s | %s |" if markdown else "%-8s %-8s %-9s %-13s %-13s %-13s %s"
    print(line % ("Driver", "Cleanup", "malloc", "DllMain call", "DllMain", "Pool cleanup", "Second pool"))
    if markdown:
        print("|" + "---|" * 7)
    for row in sorted(rows, key=lambda r: r["version"]):
        print(line % (row["version"], row["cleanup"], row["malloc"], place(row, "call at"), place(row, "DllMain at"),
                      place(row, "cleanup at"), "yes" if row["affected"] else "no"))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
