import struct, sys
from pathlib import Path

disk = Path(sys.argv[1]).read_bytes()
u16 = lambda data, offset: struct.unpack_from('<H', data, offset)[0]
u32 = lambda data, offset: struct.unpack_from('<I', data, offset)[0]
sector_size = u16(disk, 11)
cluster_size = disk[13] * sector_size
fat = u16(disk, 14) * sector_size
start = fat + disk[16] * u32(disk, 36) * sector_size

def chain(cluster):
    seen = set()
    while 2 <= cluster < 0x0ffffff8:
        assert cluster not in seen, 'cluster loop'
        seen.add(cluster)
        offset = start + (cluster - 2) * cluster_size
        yield disk[offset:offset + cluster_size]
        cluster = u32(disk, fat + 4 * cluster) & 0x0fffffff

def entry(cluster, name):
    for data in chain(cluster):
        for offset in range(0, len(data), 32):
            item = data[offset:offset + 32]
            if item[:11] == name:
                return (u16(item, 20) << 16) | u16(item, 26), u32(item, 28)
    raise ValueError(f'missing {name!r}')

folder, _ = entry(u32(disk, 44), b'SSAM       ')
file, length = entry(folder, b'SSPS2LOGTXT')
data = b''.join(chain(file))[:length]
assert len(data) == length and data.endswith(b'\n')
sys.stdout.buffer.write(data)
