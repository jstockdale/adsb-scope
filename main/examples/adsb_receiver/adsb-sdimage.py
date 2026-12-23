#!/usr/bin/env python3
"""adsb-sdimage.py - image the FAT32 metadata of the device's SD card over
its serial console, without a card reader, and without writing to the card.

The device's `sdraw` command (read-only, sdmmc_read_sectors) sends raw
sectors; this script asks for the ones that describe the file system - the
MBR, the partition's reserved area (boot sector, FSInfo, backup boot
sector), both copies of the FAT, and every directory's clusters, found by
walking the tree with FAT1 - and writes them into a sparse image of the
partition (the rest reads as zeros: file contents are not copied). That is
what fsck.fat -n and sd_forensics.py need to judge the file system's
structure, and it also compares FAT1 with FAT2 sector by sector.

    python3 adsb-sdimage.py /dev/ttyACM1 card.img        (opening the port resets the device)
    fsck.fat -n card.img

Every sector carries a CRC-32; a line that arrives garbled is asked for
again. A sector the card could not give is recorded and left as zeros.
Turn the device's SD logging off first (boot setup), so that nothing else
writes to a card being examined.
"""
import argparse, base64, json, os, re, struct, sys, time, zlib
import serial

ANSI = re.compile(rb'\x1b\[[0-9;]*[A-Za-z]')
S_RE = re.compile(r'^S (\d+) ([0-9a-f]{8}) ([A-Za-z0-9+/=]+)$')
Z_RE = re.compile(r'^Z (\d+)$')
E_RE = re.compile(r'^E (\d+) (0x[0-9a-f]+)$')
END_RE = re.compile(r'^SDRAW END (\d+) (\d+) (\d+)$')


class Console:
    def __init__(self, port, log):
        self.s = serial.Serial()
        self.s.port = port; self.s.baudrate = 115200; self.s.timeout = 0.2
        self.s.dtr = False; self.s.rts = False
        self.s.open()
        # A normal boot: EN low with the boot strap released, then EN high
        # (the port's open alone can leave the chip in download mode)
        self.s.rts = True; time.sleep(0.2); self.s.rts = False
        self.buf = b''
        self.log = log

    def lines(self, timeout, extend=False):
        """Lines for timeout seconds; with extend, for as long as they keep
        coming (an sdraw reply, which ends on its own END line) - not for a
        drain: the device's log output never stops."""
        end = time.time() + timeout
        while time.time() < end:
            c = self.s.read(65536)
            if c:
                self.buf += c
                if extend:
                    end = max(end, time.time() + 5)
            while b'\n' in self.buf:
                ln, self.buf = self.buf.split(b'\n', 1)
                t = ANSI.sub(b'', ln).rstrip(b'\r').decode('ascii', 'replace')
                self.log.write(t + '\n')
                yield t

    def wait_for(self, pattern, timeout):
        rx = re.compile(pattern)
        for t in self.lines(timeout):
            if rx.search(t):
                return t
        return None

    def command_mode(self):
        self.s.write(b'\x03')
        for _ in self.lines(1.5):
            pass

    def sdraw(self, lba, count):
        """{lba: bytes or None (unreadable)} for count sectors from lba."""
        self.s.write(f'sdraw {lba} {count}\r\n'.encode())
        got = {}
        for t in self.lines(60, extend=True):
            m = S_RE.match(t)
            if m:
                at, crc, b64 = int(m.group(1)), int(m.group(2), 16), m.group(3)
                try:
                    data = base64.b64decode(b64, validate=True)
                except Exception:
                    continue
                if len(data) == 512 and zlib.crc32(data) == crc:
                    got[at] = data
                continue
            m = Z_RE.match(t)
            if m:
                got[int(m.group(1))] = bytes(512); continue
            m = E_RE.match(t)
            if m:
                got[int(m.group(1))] = None; continue
            if END_RE.match(t):
                break
        return got


def read_range(con, lba, count, store, bad, what, chunk=1024):
    """Read [lba, lba+count) into store, asking again for what came garbled."""
    done = 0
    while done < count:
        n = min(chunk, count - done)
        want = set(range(lba + done, lba + done + n))
        for attempt in range(4):
            got = con.sdraw(lba + done, n) if attempt == 0 else {}
            if attempt:
                for at in sorted(want):          # one by one, the stragglers
                    got.update(con.sdraw(at, 1))
            for at, data in got.items():
                if at in want:
                    if data is None:
                        bad[at] = 'card read error'
                    else:
                        store[at] = data
                    want.discard(at)
            if not want:
                break
        for at in want:
            bad[at] = 'not received intact after 4 tries'
        done += n
        print(f'  {what}: {done}/{count} sectors', end='\r', flush=True)
    print()


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('port')
    ap.add_argument('image', help='output: a sparse image of the FAT partition')
    args = ap.parse_args()
    log = open(args.image + '.console.txt', 'w')
    con = Console(args.port, log)
    print('waiting for the device to boot ...')
    if not con.wait_for(r'filesystem mounted|SD BUS FAILED|Sample stream|Meshy started', 90):
        sys.exit('the device did not report its card within 90 s')
    for _ in con.lines(8):
        pass
    con.command_mode()

    store, bad = {}, {}
    read_range(con, 0, 1, store, bad, 'MBR')
    mbr = store.get(0)
    if not mbr or mbr[510:512] != b'\x55\xaa':
        sys.exit('sector 0 is unreadable or has no boot signature')
    part = 0
    if mbr[0] not in (0xEB, 0xE9):           # not a boot sector itself: an MBR
        for i in range(4):
            e = mbr[446 + 16 * i: 462 + 16 * i]
            if e[4] in (0x0B, 0x0C):
                part = struct.unpack_from('<I', e, 8)[0]
                break
        else:
            sys.exit('no FAT32 partition in the MBR')
    read_range(con, part, 1, store, bad, 'boot sector')
    vbr = store[part]
    bps, spc = struct.unpack_from('<H', vbr, 11)[0], vbr[13]
    rsv, nfats = struct.unpack_from('<H', vbr, 14)[0], vbr[16]
    totsec = struct.unpack_from('<I', vbr, 32)[0]
    fatsz, root = struct.unpack_from('<I', vbr, 36)[0], struct.unpack_from('<I', vbr, 44)[0]
    if bps != 512 or not spc or not fatsz:
        sys.exit(f'not a FAT32 boot sector: {bps} bytes a sector, {spc} a cluster, FAT of {fatsz}')
    fat1, data0 = part + rsv, part + rsv + nfats * fatsz
    nclus = (totsec - rsv - nfats * fatsz) // spc
    print(f'partition at sector {part}: {totsec} sectors, {spc} a cluster, {nfats} FATs of {fatsz} '
          f'sectors, {nclus} clusters, root directory at cluster {root}')

    read_range(con, part, rsv, store, bad, 'reserved area')
    for k in range(nfats):
        read_range(con, fat1 + k * fatsz, fatsz, store, bad, f'FAT{k + 1}')

    def fat_entry(c):
        sec = fat1 + (c * 4) // 512
        d = store.get(sec)
        return None if d is None else struct.unpack_from('<I', d, (c * 4) % 512)[0] & 0x0FFFFFFF

    # Walk the directory tree by FAT1
    problems, dirs_seen, queue = [], set(), [('/', root)]
    while queue:
        path, c = queue.pop(0)
        chain, seen = [], set()
        while 2 <= c < nclus + 2:
            if c in seen:
                problems.append(f'{path}: its cluster chain loops at cluster {c}'); break
            seen.add(c); chain.append(c)
            n = fat_entry(c)
            if n is None or n == 0:
                problems.append(f'{path}: cluster {c} is marked free in FAT1 (or its FAT sector is missing)'); break
            if n >= 0x0FFFFFF8:
                break
            if n == 0x0FFFFFF7:
                problems.append(f'{path}: cluster {c} is marked bad'); break
            c = n
        else:
            if c not in (0,) and not (c >= 0x0FFFFFF8):
                problems.append(f'{path}: points outside the volume (cluster {c})')
        if chain and chain[0] in dirs_seen:
            problems.append(f'{path}: its first cluster {chain[0]} is another directory\'s too'); continue
        dirs_seen.update(chain)
        for cl in chain:
            read_range(con, data0 + (cl - 2) * spc, spc, store, bad, f'dir {path} cluster {cl}')
        # entries
        raw = b''.join(store.get(data0 + (cl - 2) * spc + i, bytes(512)) for cl in chain for i in range(spc))
        lfn = []
        for off in range(0, len(raw), 32):
            e = raw[off:off + 32]
            if e[0] == 0:
                break
            if e[0] == 0xE5:
                lfn = []; continue
            attr = e[11]
            if attr == 0x0F:
                part_name = (e[1:11] + e[14:26] + e[28:32]).decode('utf-16le', 'replace').split('\x00')[0]
                lfn.insert(0, part_name); continue
            short = e[0:8].decode('ascii', 'replace').strip() + ('.' + e[8:11].decode('ascii', 'replace').strip() if e[8:11].strip() else '')
            name = ''.join(lfn) or short
            lfn = []
            if attr & 0x08:
                continue                                  # volume label
            first = struct.unpack_from('<H', e, 20)[0] << 16 | struct.unpack_from('<H', e, 26)[0]
            if attr & 0x10 and short not in ('.', '..'):
                queue.append((path.rstrip('/') + '/' + name, first))
    print(f'{len(dirs_seen)} directory clusters read')

    # FAT1 against FAT2
    fat_diff = []
    if nfats >= 2:
        for i in range(fatsz):
            a, b = store.get(fat1 + i), store.get(fat1 + fatsz + i)
            if a is not None and b is not None and a != b:
                ents = [(i * 128 + j, struct.unpack_from('<I', a, j * 4)[0], struct.unpack_from('<I', b, j * 4)[0])
                        for j in range(128) if a[j * 4:j * 4 + 4] != b[j * 4:j * 4 + 4]]
                fat_diff.append({'fat_sector': i, 'entries': [{'cluster': c, 'fat1': hex(x), 'fat2': hex(y)} for c, x, y in ents]})

    # The partition, sparse: only what was read is written
    with open(args.image, 'wb') as img:
        img.truncate(totsec * 512)
        for at, data in sorted(store.items()):
            if at >= part and any(data):
                img.seek((at - part) * 512); img.write(data)
    report = {'partition_start': part, 'total_sectors': totsec, 'sectors_per_cluster': spc,
              'fats': nfats, 'fat_sectors': fatsz, 'root_cluster': root, 'clusters': nclus,
              'sectors_read': len(store), 'unreadable_or_garbled': {str(k): v for k, v in sorted(bad.items())},
              'directory_problems': problems, 'fat1_vs_fat2': fat_diff}
    with open(args.image + '.report.json', 'w') as f:
        json.dump(report, f, indent=1)
    print(f'image: {args.image}; report: {args.image}.report.json')
    print(f'{len(bad)} sectors unreadable or garbled; {len(problems)} directory problems; '
          f'{len(fat_diff)} FAT sectors where FAT1 and FAT2 differ')
    for p in problems[:20]:
        print('  ' + p)
    con.s.write(b'log\r\n')


if __name__ == '__main__':
    main()
