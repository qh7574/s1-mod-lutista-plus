"""Read-only S1KV v1 records with bounded reads and integrity checks."""
from hashlib import sha256
import re
import struct
from zlib import crc32

KV_HEADER = struct.Struct("<4sHHIIII")
SLOTS = ("S1_UD_A.BIN", "S1_UD_B.BIN")


def require(ok, message):
    if not ok:
        raise ValueError(message)


def digest(raw):
    return sha256(raw).hexdigest()


def read(path, limit):
    require(not path.is_symlink() and path.is_file(), f"不是普通文件（或缺失）：{path.name}")
    with path.open("rb") as stream:
        raw = stream.read(limit + 1)
    require(len(raw) <= limit, f"文件超出大小限制：{path.name}")
    return raw


def decode_kv(raw):
    require(KV_HEADER.size <= len(raw) <= 24576, "S1KV 长度错误")
    magic, version, modules, generation, size, checksum, header_crc = KV_HEADER.unpack_from(raw)
    require((magic, version) == (b"S1KV", 1), "不支持的 S1KV 标识或版本")
    payload = raw[KV_HEADER.size:]
    require(1 <= modules <= 20 and len(payload) == size and crc32(payload) == checksum
            and crc32(raw[:20]) == header_crc, "S1KV 长度、模块数量或 CRC 不符")
    pos = 0

    def take(n):
        nonlocal pos
        require(pos + n <= len(payload), "S1KV 记录截断")
        chunk = payload[pos:pos + n]
        pos += n
        return chunk

    def name(pattern):
        key = take(take(1)[0])
        require(re.fullmatch(pattern, key), "S1KV 名称不符合规范")
        return key.decode("ascii")

    records = {}
    count = used = 0
    for _ in range(modules):
        mod = name(rb"[a-z0-9_-]{1,23}")
        flags, entries = struct.unpack("<BH", take(3))
        require(mod not in records and flags == (mod == "__core__") and entries > 0,
                "S1KV 模块重复、标志未知或无条目")
        count += entries
        require(count <= 192, "S1KV 条目数超过上限")
        values = records[mod] = {}
        subtotal = 0
        for _ in range(entries):
            key = name(rb"[A-Za-z0-9_-]{1,23}")
            kind, n = struct.unpack("<BH", take(3))
            require(key not in values and kind in (1, 2, 3, 4) and n <= 1024
                    and (kind not in (1, 2) or n == 4), "S1KV 键重复或类型/长度不符")
            data = take(n)
            require(kind != 3 or b"\0" not in data, "S1KV 字符串含 NUL")
            values[key] = kind, data
            subtotal += n
        require(subtotal <= 4096, "S1KV 模块容量超限")
        used += subtotal
    require(used <= 20480 and pos == len(payload), "S1KV 值池超限或有尾随数据")
    return generation, records
