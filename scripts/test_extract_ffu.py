#!/usr/bin/env python3
"""Tests for scripts/extract_ffu.py against a synthetic FFU.

The test builds a small uncompressed (major 1, ffu 2) store from scratch - the
one extract_ffu.py implements and the one Lumia device FFUs use - with the
traits that actually bit us on the real thing:

  * a 248 byte store header and a *variable length* write descriptor table
    (8 + 8 * location count per descriptor), whose declared length is what
    decides where the payload starts;
  * a descriptor that writes several blocks at once, and one that counts its
    block index from the end of the disk (the backup GPT);
  * a payload that starts at the next chunk boundary, not right after the
    descriptor table;
  * a GPT at block 0 (written last, as the flash tool does) that names the disk
    size, so partition extraction can be checked.

Run: python3 scripts/test_extract_ffu.py
"""

import pathlib
import struct
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))

import extract_ffu as ffu

BLOCK = 4096
CHUNK = 4096
IMAGE_BLOCKS = 64
MANIFEST = (
    "[FullFlash]\r\n"
    "Description     = synthetic FFU for the extract_ffu tests\r\n"
    "[Store]\r\n"
    "SectorSize     = 512\r\n"
    "MinSectorCount = 512\r\n"
    "[Partition]\r\n"
    "Name = TEST\r\n"
)

# (location count, block count, [(access method, block index), ...])
DESCRIPTORS = [
    (2, 1, [(0, 0), (0, 0)]),      # initial table: the GPT, written first
    (1, 3, [(0, 4)]),              # three blocks in one descriptor
    (1, 1, [(0, 1)]),              # the block the TEST partition lives in
    (1, 1, [(0, 20)]),             # a stray block
    (1, 1, [(2, 0)]),              # from the end of the disk: the backup GPT
    (1, 1, [(0, 0)]),              # final table: the primary GPT, written last
]

PAYLOAD_BLOCKS = sum(block_count for _locations, block_count, _locs in DESCRIPTORS)


def store_header_offset() -> int:
    """Where build() puts the store header: after the security chunk and the
    image header plus manifest, rounded up to the chunk."""
    image_end = CHUNK + 24 + len(MANIFEST.encode())
    return (image_end + CHUNK - 1) // CHUNK * CHUNK


def payload_block(index: int) -> bytes:
    if index == PAYLOAD_BLOCKS - 1:
        # the last descriptor writes block 0 last, which is where the flash
        # tool puts the primary GPT
        return gpt_block()
    tag = b"payload-%02d" % index
    return (tag * (BLOCK // len(tag) + 1))[:BLOCK]


def gpt_block() -> bytes:
    """An MBR plus a GPT header at LBA 1 and one partition entry ("TEST")."""
    block = bytearray(BLOCK)

    block[510:512] = b"\x55\xaa"                       # protective/legacy MBR

    header = bytearray(92)
    header[0:8] = b"EFI PART"
    struct.pack_into("<I", header, 8, 0x00010000)       # revision
    struct.pack_into("<I", header, 12, 92)              # header size
    struct.pack_into("<Q", header, 24, 1)               # MyLBA
    struct.pack_into("<Q", header, 32, 511)             # AlternateLBA: 512 sectors
    struct.pack_into("<Q", header, 40, 34)              # first usable
    struct.pack_into("<Q", header, 48, 500)             # last usable
    struct.pack_into("<Q", header, 72, 2)               # entries LBA
    struct.pack_into("<I", header, 80, 24)              # entry count (the array
    struct.pack_into("<I", header, 84, 128)             # stays inside block 0)
    block[512:512 + 92] = header

    entry = bytearray(128)
    entry[0:16] = bytes.fromhex("0fc63daf848347728e793d69d8477de4")   # Linux fs data
    struct.pack_into("<Q", entry, 32, 8)                # first LBA
    struct.pack_into("<Q", entry, 40, 15)               # last LBA
    entry[56:56 + 8] = "TEST".encode("utf-16-le")
    block[1024:1024 + 128] = entry

    return bytes(block)


def build(path: pathlib.Path) -> None:
    out = bytearray()

    security = bytearray(32)
    security[4:16] = b"SignedImage "
    struct.pack_into("<I", security, 16, CHUNK // 1024)
    out += security
    out += bytes(-len(out) % CHUNK)

    manifest = MANIFEST.encode()
    image = bytearray(24)
    struct.pack_into("<I", image, 0, 24)
    image[4:16] = b"ImageFlash  "
    struct.pack_into("<I", image, 16, len(manifest))
    struct.pack_into("<I", image, 20, CHUNK // 1024)
    out += image + manifest
    out += bytes(-len(out) % CHUNK)

    descriptor_bytes = sum(8 + 8 * count for count, _blocks, _locs in DESCRIPTORS)
    platform = b"Nokia.MSM8974.P6180"
    header = bytearray(248)
    struct.pack_into("<H", header, 4, 1)                                    # major
    struct.pack_into("<H", header, 8, 2)                                    # ffu major
    header[12:12 + len(platform)] = platform                                # platform id
    struct.pack_into("<I", header, 204, BLOCK)                              # block size
    struct.pack_into("<I", header, 208, len(DESCRIPTORS))                   # write count
    struct.pack_into("<I", header, 212, descriptor_bytes)                   # descriptor bytes
    struct.pack_into("<I", header, 224, 0)                                  # initial index
    struct.pack_into("<I", header, 228, 1)                                  # initial count
    struct.pack_into("<I", header, 232, 3)                                  # flash-only index
    struct.pack_into("<I", header, 236, 1)                                  # flash-only count
    struct.pack_into("<I", header, 240, 5)                                  # final index
    struct.pack_into("<I", header, 244, 1)                                  # final count
    out += header

    for count, blocks, locations in DESCRIPTORS:
        out += struct.pack("<II", count, blocks)
        for method, index in locations:
            out += struct.pack("<II", method, index)

    assert len(out) == store_header_offset() + 248 + descriptor_bytes, len(out)
    out += bytes(-len(out) % CHUNK)
    for index in range(PAYLOAD_BLOCKS):
        out += payload_block(index)

    path.write_bytes(bytes(out))


def expected_image() -> bytes:
    """The image the descriptors describe, built independently of the reader."""
    image = bytearray(IMAGE_BLOCKS * BLOCK)
    ordinal = 0
    for _count, blocks, locations in DESCRIPTORS:
        for method, index in locations:
            start = index if method == 0 else IMAGE_BLOCKS - max(index, blocks)
            for i in range(blocks):
                image[(start + i) * BLOCK:(start + i + 1) * BLOCK] = payload_block(ordinal + i)
        ordinal += blocks
    return bytes(image)


def main() -> int:
    failures = []

    def check(what, condition, detail=""):
        if condition:
            print("  ok   %s" % what)
        else:
            print("  FAIL %s %s" % (what, detail))
            failures.append(what)

    with tempfile.TemporaryDirectory() as scratch:
        scratch = pathlib.Path(scratch)
        source = scratch / "synthetic.ffu"
        build(source)

        with open(source, "rb") as f:
            manifest, stores = ffu.parse(f)

            check("one store", len(stores) == 1)
            store = stores[0]
            check("block size", store.block_size == BLOCK, store.block_size)
            check("platform id", store.platform_id.startswith("Nokia."), store.platform_id)
            check(
                "write descriptors",
                store.write_count == len(DESCRIPTORS) == len(store.descriptors),
                len(store.descriptors),
            )
            check(
                "descriptor bytes",
                store.descriptor_bytes == sum(8 + 8 * c for c, _b, _l in DESCRIPTORS),
                store.descriptor_bytes,
            )
            check("payload alignment", store.payload_offset % CHUNK == 0, store.payload_offset)
            check(
                "payload is where the descriptor table ends, rounded up",
                store.payload_offset
                == (store_header_offset() + 248 + store.descriptor_bytes + CHUNK - 1)
                // CHUNK
                * CHUNK,
                store.payload_offset,
            )
            check("manifest [Store] section", ffu.manifest_sections(manifest)[0] == (512, 512))

            total, source_of_size = ffu.image_geometry(f, store, manifest, 0)
            check("image blocks from the GPT", total == IMAGE_BLOCKS, total)
            check("size source mentions the GPT", "GPT" in source_of_size, source_of_size)

            gpt_blocks, hits, partitions = ffu.find_gpt(f, store)
            check("GPT header found", len(hits) == 1, hits)
            check("one partition", len(partitions) == 1, [p.name for p in partitions])
            if partitions:
                check("partition name", partitions[0].name == "TEST", partitions[0].name)
                check(
                    "partition LBA range",
                    (partitions[0].first_lba, partitions[0].last_lba) == (8, 15),
                    (partitions[0].first_lba, partitions[0].last_lba),
                )

            raw = scratch / "raw.img"
            ffu.extract_raw(f, store, manifest, 0, raw)
            check("raw image size", raw.stat().st_size == IMAGE_BLOCKS * BLOCK)
            check("raw image content", raw.read_bytes() == expected_image())
            check("image block 0 holds the GPT", raw.read_bytes()[:BLOCK] == gpt_block())

            part = scratch / "TEST.img"
            ffu.extract_partition(f, store, manifest, 0, "TEST", part)
            check("partition size", part.stat().st_size == 8 * 512, part.stat().st_size)
            # image block 1 is written by the fourth descriptor, i.e. payload
            # block 4
            check(
                "partition content",
                part.read_bytes() == payload_block(4)[: 8 * 512],
                part.read_bytes()[:8].hex(),
            )

    print()
    if failures:
        print("%d check(s) failed" % len(failures))
        return 1
    print("all checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
