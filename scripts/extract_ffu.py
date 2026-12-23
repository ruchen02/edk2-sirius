#!/usr/bin/env python3
"""Read a Microsoft Full Flash Update (.ffu) image: describe it, extract it as a
raw disk, or lift a single partition out of it.

Written for one specific job: lifting the ACPI tables (and the PSCI flags) out of
a **Lumia 930 (RM-1087 "Martini", MSM8974) firmware FFU**, because the
Windows-on-ARM build for that phone boots on the phone's own Microsoft UEFI -
and that UEFI carries the ACPI tables and the PSCI for MSM8974, which is the same
SoC as the Sony Xperia Z2 this port targets. The HIDs in its DSDT are the values
the placeholders in MSM8974Pkg/AcpiTables/DSDT.asl have to be replaced with.

The format is implemented from the two community readers that agree on it, so
this can be cross-checked against them:

  * `ffu2img.py` (github.com/t0x0/random, MIT) - the classic FFU -> raw converter;
  * `WPinternals/Models/FFU.cs` (github.com/ReneLergner/WPinternals) - the Lumia
    flashing suite's reader.

Layout:

  security header ("SignedImage ") + catalog + hash table, padded to the chunk;
  image header ("ImageFlash  ") + text manifest, padded to the chunk;
  store header (248 bytes):
      +0    u32  update type
      +4    u16  major version          1 = FFU
      +6    u16  minor version
      +8    u16  full-flash major       2 = Windows Phone / Lumia
      +10   u16  full-flash minor
      +12   char[192] platform id       "Nokia.MSM8974.P6180"
      +204  u32  block size             131072
      +208  u32  write descriptor count
      +212  u32  write descriptor length (bytes; used here as a parse check)
      +216  u32  validate descriptor count
      +220  u32  validate descriptor length
      +224  u32  initial table index / +228 count  (written first: the GPT)
      +232  u32  flash-only table index / +236 count
      +240  u32  final table index / +244 count    (written last: backup GPT)
  validate descriptors (validate descriptor length bytes, skipped);
  write descriptors, variable length:
      u32 location count, u32 block count,
      then location count x (u32 access method, u32 block index)
      access method 0 = index counted from the start of the image,
                    2 = counted from the end (the backup GPT)
  payload: "block count" blocks per descriptor, in descriptor order, starting at
      the next chunk boundary after the descriptor table.

Only uncompressed FFU stores are supported (compression == 0), which is what
Lumia device FFUs use.

    python3 scripts/extract_ffu.py --info Lumia930.ffu
    python3 scripts/extract_ffu.py --list-partitions Lumia930.ffu
    python3 scripts/extract_ffu.py --extract-partition UEFI --output UEFI.img Lumia930.ffu
    python3 scripts/extract_ffu.py --extract lumia930-raw.img Lumia930.ffu
    python3 scripts/extract_acpi.py UEFI.img --output-dir device-originals/acpi
"""

import argparse
import pathlib
import struct
import sys

SECURITY_SIGNATURE = b"SignedImage "
IMAGE_SIGNATURE = b"ImageFlash  "
STORE_HEADER_SIZE = 248
SECTOR_SIZE = 512
GPT_SIGNATURE = b"EFI PART"
GPT_HEADER_SIZE = 92


def u16(blob: bytes, offset: int) -> int:
    return struct.unpack_from("<H", blob, offset)[0]


def u32(blob: bytes, offset: int) -> int:
    return struct.unpack_from("<I", blob, offset)[0]


def u64(blob: bytes, offset: int) -> int:
    return struct.unpack_from("<Q", blob, offset)[0]


def guid(blob: bytes, offset: int = 0) -> str:
    data1, data2, data3 = struct.unpack_from("<IHH", blob, offset)
    data4 = blob[offset + 8 : offset + 10]
    data5 = blob[offset + 10 : offset + 16]
    return f"{data1:08x}-{data2:04x}-{data3:04x}-{data4.hex()}-{data5.hex()}"


class Store:
    def __init__(self) -> None:
        self.major = 0
        self.ffu_major = 0
        self.platform_id = ""
        self.block_size = 0
        self.write_count = 0
        self.descriptor_bytes = 0
        self.validate_count = 0
        self.validate_bytes = 0
        self.initial_table = (0, 0)
        self.flash_only_table = (0, 0)
        self.final_table = (0, 0)
        self.compression = 0
        self.device_path = None
        # (block count, [(access method, block index), ...]) per write descriptor
        self.descriptors = []
        self.payload_offset = 0

    def blocks_stored(self) -> int:
        return sum(block_count for block_count, _ in self.descriptors)

    def access_methods(self) -> dict:
        methods = {}
        for _block_count, locations in self.descriptors:
            for method, _index in locations:
                methods[method] = methods.get(method, 0) + 1
        return methods


class Partition:
    def __init__(self, name, type_guid, first_lba, last_lba, attributes):
        self.name = name
        self.type_guid = type_guid
        self.first_lba = first_lba
        self.last_lba = last_lba
        self.attributes = attributes

    @property
    def sectors(self) -> int:
        return self.last_lba - self.first_lba + 1

    @property
    def bytes(self) -> int:
        return self.sectors * SECTOR_SIZE


def align_to(f, alignment: int) -> None:
    if alignment <= 0:
        return
    position = f.tell()
    remainder = position % alignment
    if remainder:
        f.seek(alignment - remainder, 1)


def parse_store(f) -> tuple:
    header = f.read(STORE_HEADER_SIZE)
    if len(header) != STORE_HEADER_SIZE:
        raise SystemExit("truncated store header")

    store = Store()
    store.major = u16(header, 4)
    store.ffu_major = u16(header, 8)
    store.platform_id = header[12:204].split(b"\0", 1)[0].decode("utf-8", "replace")
    store.block_size = u32(header, 204)
    store.write_count = u32(header, 208)
    store.descriptor_bytes = u32(header, 212)
    store.validate_count = u32(header, 216)
    store.validate_bytes = u32(header, 220)
    store.initial_table = (u32(header, 224), u32(header, 228))
    store.flash_only_table = (u32(header, 232), u32(header, 236))
    store.final_table = (u32(header, 240), u32(header, 244))

    store_count = 1
    if (store.major, store.ffu_major) == (2, 2):
        # Lumia / Windows Phone variant: a store count then a UTF-16 device path.
        # Untested - no (2, 2) sample was available; the descriptor layout below
        # is the one the (1, 2) stores use.
        extra = f.read(14)
        if len(extra) != 14:
            raise SystemExit("truncated store header")
        store_count = u16(extra, 0)
        store.device_path = f.read(u16(extra, 12) * 2).decode("utf-16-le", "replace")
    elif (store.major, store.ffu_major) == (1, 3):
        store.compression = u32(f.read(4), 0)
    elif (store.major, store.ffu_major) != (1, 2):
        raise SystemExit(
            f"unsupported store format major={store.major} ffu={store.ffu_major}"
        )

    if store.validate_bytes:
        f.seek(store.validate_bytes, 1)

    table_start = f.tell()
    for _ in range(store.write_count):
        head = f.read(8)
        if len(head) != 8:
            raise SystemExit("truncated write descriptor table")
        location_count = u32(head, 0)
        block_count = u32(head, 4)
        locations = []
        for _ in range(location_count):
            entry = f.read(8)
            if len(entry) != 8:
                raise SystemExit("truncated write descriptor location")
            locations.append((u32(entry, 0), u32(entry, 4)))
        store.descriptors.append((block_count, locations))

    consumed = f.tell() - table_start
    if store.descriptor_bytes:
        if consumed != store.descriptor_bytes:
            print(
                f"warning: read {consumed} write descriptor bytes, the store header "
                f"declares {store.descriptor_bytes}",
                file=sys.stderr,
            )
        # the header's own length decides where the payload starts
        f.seek(table_start + store.descriptor_bytes)

    return store, store_count


def manifest_sections(manifest: str) -> list:
    """[Store] sections of the manifest, as (MinSectorCount, SectorSize)."""
    sections = []
    in_store = False
    min_sectors = 0
    sector_size = 0

    for raw_line in manifest.splitlines():
        line = raw_line.strip()
        if line.startswith("[") and "]" in line:
            if in_store:
                sections.append((min_sectors, sector_size))
            name = line[1 : line.index("]")]
            in_store = name.lower() == "store"
            min_sectors = 0
            sector_size = 0
        elif in_store:
            if line.lower().startswith("minsectorcount"):
                min_sectors = int(line.split("=")[-1].strip() or 0)
            elif line.lower().startswith("sectorsize"):
                sector_size = int(line.split("=")[-1].strip() or 0)

    if in_store:
        sections.append((min_sectors, sector_size))

    return sections


def parse(f) -> tuple:
    """(manifest text, [Store, ...]) for an open FFU file object."""
    security = f.read(32)
    if len(security) < 32 or security[4:16] != SECURITY_SIGNATURE:
        raise SystemExit("not an FFU: missing the 'SignedImage ' signature")

    chunk = u32(security, 16) * 1024
    f.seek(u32(security, 24) + u32(security, 28), 1)
    align_to(f, chunk)

    start = f.tell()
    image = f.read(24)
    if len(image) < 24 or image[4:16] != IMAGE_SIGNATURE:
        raise SystemExit("not an FFU: missing the 'ImageFlash  ' signature")

    image_header_size = u32(image, 0)
    manifest_size = u32(image, 16)
    image_chunk = u32(image, 20) * 1024

    dtc_count = 0
    if image_header_size == 28:
        dtc_count = u32(f.read(4), 0)

    f.seek(start + image_header_size)
    manifest = f.read(manifest_size).decode("utf-8", "replace")

    if dtc_count:
        header = f.read(28)
        f.seek(sum(u32(header, i * 4) for i in range(7)), 1)

    align_to(f, image_chunk or chunk)
    payload_chunk = image_chunk or chunk

    first, store_count = parse_store(f)
    stores = [first]
    if (first.major, first.ffu_major) == (2, 2):
        for _ in range(2, store_count + 1):
            extra, _ = parse_store(f)
            stores.append(extra)

    # the payload of each store starts at the next chunk boundary after its
    # descriptor table
    payload = f.tell()
    for store in stores:
        alignment = payload_chunk or store.block_size
        if alignment:
            payload += -payload % alignment
        store.payload_offset = payload
        payload += store.blocks_stored() * store.block_size

    return manifest, stores


def block_map(store: Store, total_blocks: int) -> dict:
    """image block -> payload block ordinal, for every block the store holds."""
    mapping = {}
    ordinal = 0
    for block_count, locations in store.descriptors:
        for method, index in locations:
            if method == 0:
                start = index
            elif method == 2:
                start = total_blocks - max(index, block_count)
            else:
                continue
            for i in range(block_count):
                if 0 <= start + i < total_blocks:
                    mapping[start + i] = ordinal + i
        ordinal += block_count
    return mapping


def read_image(f, store: Store, mapping: dict, first_block: int, block_count: int) -> bytes:
    """A run of image blocks; blocks the FFU does not hold read back as zeroes."""
    out = bytearray()
    for block in range(first_block, first_block + block_count):
        ordinal = mapping.get(block)
        if ordinal is None:
            out += bytes(store.block_size)
        else:
            f.seek(store.payload_offset + ordinal * store.block_size)
            out += f.read(store.block_size)
    return bytes(out)


def find_gpt(f, store: Store) -> tuple:
    """Scan the payload for a GPT header.

    Returns (total_blocks, [(payload block, offset in block)], [Partition, ...]);
    the header's MyLBA/AlternateLBA are what tell us the size of the disk even
    when the FFU only writes part of it (the Lumia FFU writes a 12.88 GB disk out
    of a 32 GB eMMC).
    """
    hits = []
    total_blocks = 0
    for block in range(store.blocks_stored()):
        f.seek(store.payload_offset + block * store.block_size)
        head = f.read(min(store.block_size, 8192))
        for offset in range(0, max(0, len(head) - GPT_HEADER_SIZE), SECTOR_SIZE):
            if head[offset : offset + 8] != GPT_SIGNATURE:
                continue
            if u32(head, offset + 12) != GPT_HEADER_SIZE:
                continue
            my_lba = u64(head, offset + 24)
            alt_lba = u64(head, offset + 32)
            if min(my_lba, alt_lba) != 1:
                continue
            hits.append((block, offset))
            sectors = max(my_lba, alt_lba) + 1
            total_blocks = max(
                total_blocks,
                sectors * SECTOR_SIZE // store.block_size
                + (1 if sectors * SECTOR_SIZE % store.block_size else 0),
            )
        if hits:
            break

    if not hits:
        return 0, [], []

    partitions = []
    mapping = block_map(store, total_blocks)
    image = read_image(f, store, mapping, 0, 1)
    header = image[SECTOR_SIZE : SECTOR_SIZE + GPT_HEADER_SIZE]
    if header[:8] == GPT_SIGNATURE:
        entries_lba = u64(header, 72)
        entry_count = u32(header, 80)
        entry_size = u32(header, 84)
        first_block = entries_lba * SECTOR_SIZE // store.block_size
        block_count = (
            entries_lba * SECTOR_SIZE % store.block_size + entry_count * entry_size
            + store.block_size - 1
        ) // store.block_size
        entries = read_image(f, store, mapping, first_block, block_count)
        entries = entries[entries_lba * SECTOR_SIZE % store.block_size :]
        for i in range(entry_count):
            entry = entries[i * entry_size : (i + 1) * entry_size]
            if len(entry) < entry_size or entry[:16] == bytes(16):
                continue
            partitions.append(
                Partition(
                    entry[56 : 56 + 72].decode("utf-16-le", "replace").rstrip("\0"),
                    guid(entry),
                    u64(entry, 32),
                    u64(entry, 40),
                    u64(entry, 48),
                )
            )

    return total_blocks, hits, partitions


def image_geometry(f, store: Store, manifest: str, index: int) -> tuple:
    """(total image blocks, where the number came from)."""

    def blocks_for(byte_count: int) -> int:
        return byte_count // store.block_size + (1 if byte_count % store.block_size else 0)

    writes = 0
    for block_count, locations in store.descriptors:
        for method, block in locations:
            if method == 0:
                writes = max(writes, block + block_count)

    manifest_blocks = 0
    sections = manifest_sections(manifest)
    if sections:
        min_sectors, sector_size = sections[index] if index < len(sections) else sections[0]
        manifest_blocks = blocks_for(min_sectors * (sector_size or SECTOR_SIZE))

    gpt_blocks, _hits, _partitions = find_gpt(f, store)

    total = max(writes, manifest_blocks, gpt_blocks)
    sources = []
    if gpt_blocks:
        sources.append("GPT")
    if manifest_blocks:
        sources.append("manifest [Store]")
    if writes:
        sources.append("write descriptors")
    return total, "+".join(sources)


def extract_raw(f, store: Store, manifest: str, index: int, output: pathlib.Path) -> int:
    if store.compression:
        raise SystemExit(
            f"store {index} uses compression {store.compression}; only uncompressed FFUs "
            "are supported (this is what Lumia device FFUs use)"
        )

    if not store.descriptors or not store.block_size:
        raise SystemExit(f"store {index} has no write descriptors or a zero block size")

    total, _source = image_geometry(f, store, manifest, index)
    mapping = block_map(store, total)
    highest = max(mapping) + 1 if mapping else 0
    length = max(total, highest) * store.block_size

    with open(output, "wb") as out:
        out.truncate(length)
        for destination, ordinal in sorted(mapping.items()):
            f.seek(store.payload_offset + ordinal * store.block_size)
            data = f.read(store.block_size)
            if len(data) != store.block_size:
                raise SystemExit("truncated payload")
            out.seek(destination * store.block_size)
            out.write(data)

    print(
        f"wrote {output} ({length} bytes = {length // store.block_size} blocks of "
        f"{store.block_size}, {len(mapping)} of them written)"
    )
    return 0


def extract_partition(
    f, store: Store, manifest: str, index: int, name: str, output: pathlib.Path
) -> int:
    total, _source = image_geometry(f, store, manifest, index)
    _gpt_blocks, _hits, partitions = find_gpt(f, store)
    if not partitions:
        raise SystemExit("no GPT found in this FFU; cannot pick a partition by name")

    matches = [p for p in partitions if p.name.lower() == name.lower()]
    if not matches:
        names = ", ".join(p.name for p in partitions)
        raise SystemExit(f"no partition named {name!r}; the image has: {names}")
    partition = matches[0]

    mapping = block_map(store, total)
    first_byte = partition.first_lba * SECTOR_SIZE
    first_block = first_byte // store.block_size
    block_count = (
        first_byte + partition.bytes + store.block_size - 1
    ) // store.block_size - first_block
    image = read_image(f, store, mapping, first_block, block_count)
    start = first_byte - first_block * store.block_size
    data = image[start : start + partition.bytes]

    output.write_bytes(data)
    print(
        f"wrote {output} ({len(data)} bytes: {partition.name}, LBA "
        f"{partition.first_lba}..{partition.last_lba}, {partition.sectors} sectors)"
    )
    return 0


def describe(manifest: str, stores: list) -> None:
    sections = manifest_sections(manifest)
    print(f"stores: {len(stores)}   manifest [Store] sections: {len(sections)}")

    for index, store in enumerate(stores):
        print(
            f"  store {index}: major={store.major} ffu={store.ffu_major} "
            f"block={store.block_size} platform={store.platform_id!r}"
        )
        print(
            f"      write descriptors={store.write_count} "
            f"({store.descriptor_bytes} bytes) compression={store.compression} "
            f"blocks stored={store.blocks_stored()}"
        )
        print(
            f"      tables: initial={store.initial_table} "
            f"flash-only={store.flash_only_table} final={store.final_table}"
        )
        if store.device_path:
            print(f"      device: {store.device_path}")

        methods = store.access_methods()
        if methods:
            print(
                "      block placement: "
                + ", ".join(f"method {m}: {c} location(s)" for m, c in sorted(methods.items()))
            )

        if sections:
            min_sectors, sector_size = sections[index] if index < len(sections) else sections[0]
            print(
                f"      manifest: MinSectorCount={min_sectors} SectorSize={sector_size} "
                f"= {min_sectors * (sector_size or SECTOR_SIZE) / 1e9:.2f} GB"
            )

    if any(store.compression for store in stores):
        print(
            "\nwarning: this FFU uses compression; only uncompressed images can be "
            "read here",
            file=sys.stderr,
        )


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("ffu", help="the .ffu file to read")
    parser.add_argument("--info", action="store_true", help="only describe the image")
    parser.add_argument("--extract", help="write the raw disk image here")
    parser.add_argument("--list-partitions", action="store_true", help="list the GPT partitions")
    parser.add_argument("--extract-partition", metavar="NAME", help="extract one GPT partition")
    parser.add_argument("--output", help="output file for --extract-partition")
    parser.add_argument("--store", type=int, default=0, help="store index (default 0)")
    args = parser.parse_args()

    if args.extract_partition and not args.output:
        parser.error("--extract-partition needs --output")

    path = pathlib.Path(args.ffu)
    if not path.is_file():
        raise SystemExit(f"no such file: {path}")

    with open(path, "rb") as f:
        manifest, stores = parse(f)
        index = args.store
        if not 0 <= index < len(stores):
            raise SystemExit(f"store {index} does not exist (the FFU has {len(stores)})")
        store = stores[index]

        if args.info or not (
            args.extract or args.list_partitions or args.extract_partition
        ):
            describe(manifest, stores)
            if not store.compression:
                total, source = image_geometry(f, store, manifest, index)
                _gpt_blocks, hits, partitions = find_gpt(f, store)
                print(
                    f"  store {index} image: {total} blocks of {store.block_size} "
                    f"= {total * store.block_size / 1e9:.2f} GB (from {source})"
                )
                print(
                    f"      GPT headers in payload: {len(hits)}"
                    + (f" at payload blocks {[h[0] for h in hits]}" if hits else "")
                )
                for partition in partitions:
                    print(
                        f"      {partition.name:<18} LBA {partition.first_lba:>9}.."
                        f"{partition.last_lba:<9} {partition.sectors:>8} sectors "
                        f"({partition.bytes / 1e6:.1f} MB)"
                    )

        if args.list_partitions:
            total, _source = image_geometry(f, store, manifest, index)
            _gpt_blocks, _hits, partitions = find_gpt(f, store)
            if not partitions:
                raise SystemExit("no GPT found in this FFU")
            print(f"{'name':<18} {'first LBA':>12} {'last LBA':>12} {'sectors':>10} {'size':>10}")
            for partition in partitions:
                print(
                    f"{partition.name:<18} {partition.first_lba:>12} {partition.last_lba:>12} "
                    f"{partition.sectors:>10} {partition.bytes / 1e6:>8.1f} MB"
                )

        if args.extract:
            extract_raw(f, store, manifest, index, pathlib.Path(args.extract))

        if args.extract_partition:
            extract_partition(
                f, store, manifest, index, args.extract_partition, pathlib.Path(args.output)
            )

    return 0


if __name__ == "__main__":
    sys.exit(main())
