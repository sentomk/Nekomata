"""Exercise the host adapter with small AArch64 ELF tables; no cross-toolchain required."""

from pathlib import Path
import struct
import subprocess
import sys
import tempfile


def library(symbols):
    # One build ID note, a string table and a dynamic symbol table.
    data = bytearray(64 + 56)
    data[:16] = b'\x7fELF\x02\x01\x01' + bytes(9)
    note = struct.pack('<III4s4s', 4, 4, 3, b'GNU\0', b'abcd')
    struct.pack_into('<IIQQQQQQ', data, 64, 4, 0, len(data), 0, 0, len(note), len(note), 4)
    data.extend(note)
    strings = bytearray(b'\0')
    entries = bytearray(24)
    for name, address, info, visibility, section in symbols:
        entries.extend(struct.pack('<IBBHQQ', len(strings), info, visibility, section, address, 16))
        strings.extend(name.encode('ascii') + b'\0')
    sections = bytearray(64)
    for kind, contents, link, stride in ((3, strings, 0, 0), (11, entries, 1, 24)):
        sections.extend(struct.pack('<IIQQQQIIQQ', 0, kind, 0, 0, len(data), len(contents),
                                    link, 0, 1, stride))
        data.extend(contents)
    struct.pack_into('<HHIQQQIHHHHHH', data, 16, 3, 183, 1, 0, 64, len(data),
                     0, 64, 56, 1, 64, 3, 0)
    return data + sections


def exercise(root, publisher):
    host, module = root / 'host.so', root / 'module.so'
    expected, stream = root / 'names.txt', root / 'stream'
    publish = ['--root', stream, '--key', 'test', '--group', 'test', '--expected-redirects', expected]

    def run(*args, success=True):
        result = subprocess.run([publisher, 'android-interpose', '--host', host, '--module', module,
                                 *args], cwd=root, capture_output=True, text=True, check=False)
        assert (result.returncode == 0) == success, (result.returncode, result.stdout, result.stderr)
        return result.stdout if success else result.stderr

    f = ('f', 0x100, 0x12, 0, 1)
    g = ('g', 0x200, 0x12, 0, 1)
    h = ('h', 0x300, 0x12, 0, 1)
    alias = ('alias', 0x100, 0x12, 0, 1)
    host.write_bytes(library([h, g, f, alias, ('weak', 0x400, 0x12, 0, 1),
                              ('hidden', 0x500, 0x12, 2, 1)]))
    module.write_bytes(library([f, g, ('helper', 0x600, 0x12, 0, 1),
                                ('weak', 0x400, 0x22, 0, 1), ('hidden', 0x500, 0x12, 0, 1),
                                ('h', 0, 0x12, 0, 0)]))
    preview = run('--preview')
    assert 'Matched symbols: 2\nDistinct host entries: 2\n' in preview, preview
    assert 'Aliases at 0x100: alias f\n' in preview, preview
    assert set(root.iterdir()) == {host, module}
    expected.write_bytes(b'g\r\nf\r\n')
    run(*publish)
    latest = (stream / 'latest').read_bytes()
    artifacts = list((stream / 'modules').iterdir())
    assert latest.startswith(b'nekomata-android-interpose/1\n') and b'\nentry ' not in latest

    module.write_bytes(library([h, f]))
    error = run(*publish, success=False)
    assert 'missing: g\nunexpected: h' in error, error
    assert (stream / 'latest').read_bytes() == latest
    assert list((stream / 'modules').iterdir()) == artifacts

    module.write_bytes(library([alias, f]))
    assert 'Matched symbols: 2\nDistinct host entries: 1\n' in run('--preview')
    expected.write_bytes(b'')
    assert 'unexpected: alias' in run(*publish, success=False)
    module.write_bytes(library([]))
    run(*publish)
    wrong_arch = library([f])
    struct.pack_into('<H', wrong_arch, 18, 62)
    for invalid in (b'not ELF', wrong_arch, library([f])[:-1]):
        module.write_bytes(invalid)
        run('--preview', success=False)


if __name__ == '__main__':
    with tempfile.TemporaryDirectory() as temp:
        exercise(Path(temp), Path(sys.argv[1]).resolve())
