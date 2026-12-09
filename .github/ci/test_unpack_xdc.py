"""Exercise the public XDC extractor with a synthetic v1 recording."""

from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib


UNPACK = Path(__file__).resolve().parents[2] / 'scripts' / 'unpack_xdc.py'
MANIFEST = b'{"session":"ci-demo"}'
TIMESTAMPS = b'frame_index,timestamp_ms\r\n0,0\r\n1,8.333\r\n'
HEADER = struct.Struct('<4sHHIIQQQQ')
DIRECTORY_RECORD = struct.Struct('<HHIQQII')


def xdc_fixture(*, corrupt=False):
    payload = bytearray()
    directory = bytearray()
    entries = [(b'manifest.json', MANIFEST), (b'Left Eye_timestamps.csv', TIMESTAMPS)]
    for name, contents in entries:
        directory += DIRECTORY_RECORD.pack(
            len(name), 0, 0, HEADER.size + len(payload), len(contents),
            zlib.crc32(contents), 0,
        )
        directory += name
        payload += contents

    if corrupt:
        payload[-1] ^= 1  # Change a recorded byte without updating its on-disk CRC.
    return (
        HEADER.pack(b'XDC1', 1, 0, 0, len(entries), HEADER.size, len(MANIFEST),
                    HEADER.size + len(payload), len(directory))
        + payload + directory
    )


class XdcUnpackTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.archive = Path(tmp.name) / 'synthetic recording.xdc'
        self.output = Path(tmp.name) / 'unpacked recording'

    def unpack(self, *, corrupt=False):
        self.archive.write_bytes(xdc_fixture(corrupt=corrupt))
        return subprocess.run(
            [sys.executable, str(UNPACK), str(self.archive), '--out', str(self.output)],
            capture_output=True, text=True, timeout=20,
        )

    def test_extract_preserves_manifest_and_csv_bytes(self):
        result = self.unpack()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual((self.output / 'manifest.json').read_bytes(), MANIFEST)
        self.assertEqual((self.output / 'Left Eye_timestamps.csv').read_bytes(), TIMESTAMPS)

    def test_corrupted_payload_fails_crc_check(self):
        result = self.unpack(corrupt=True)
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn('CRC32 mismatch', result.stderr)


if __name__ == '__main__':
    unittest.main(verbosity=2)
