#!/usr/bin/env python3
"""Validates and reports one shader library bundle.

The script mirrors the runtime loader's structural checks and additionally verifies the content
digest, so a clean CI job can prove that a generated bundle is complete without linking tgfx.
"""

import argparse
import json
import struct
import sys
import zlib
from pathlib import Path

CONTAINER_MAGIC = b"TGFXSLBZ"
CONTAINER_VERSION = 1
CONTAINER_HEADER_SIZE = 24
CONTAINER_MAX_UNCOMPRESSED_SIZE = 256 * 1024 * 1024
MAGIC = b"TGFXSLIB"
VERSION = 3
HEADER_SIZE = 32
SECTION_SIZE = 24
FUNCTION_SIZE = 16
DIGEST_OFFSET = 24
DIGEST_SIZE = 8
DIGEST_BASIS = 1469598103934665603
DIGEST_PRIME = 1099511628211
LANGUAGES = {1: "glsl", 2: "msl", 3: "hlsl", 4: "wgsl", 5: "spirv"}


class BundleError(Exception):
    pass


def read_u32(data: bytes, offset: int) -> int:
    return struct.unpack_from("<I", data, offset)[0]


def read_u64(data: bytes, offset: int) -> int:
    return struct.unpack_from("<Q", data, offset)[0]


def bundle_digest(data: bytes) -> int:
    digest = DIGEST_BASIS
    for index, value in enumerate(data):
        if DIGEST_OFFSET <= index < DIGEST_OFFSET + DIGEST_SIZE:
            continue
        digest ^= value
        digest = (digest * DIGEST_PRIME) & 0xFFFFFFFFFFFFFFFF
    return digest


def find_string(pool: bytes, offset: int) -> str:
    if offset >= len(pool) or pool.find(b"\0", offset) < 0:
        raise BundleError(f"string offset {offset} is outside its pool or has no terminator")
    return pool[offset : pool.index(b"\0", offset)].decode("utf-8")


def inspect_inner(data: bytes, path: Path) -> dict:
    if len(data) < HEADER_SIZE:
        raise BundleError("the bundle is shorter than its header")
    if data[: len(MAGIC)] != MAGIC:
        raise BundleError("the bundle magic does not match")
    version = read_u32(data, 8)
    header_size = read_u32(data, 12)
    section_count = read_u32(data, 16)
    language_mask = read_u32(data, 20)
    stored_digest = read_u64(data, DIGEST_OFFSET)
    if version != VERSION:
        raise BundleError(f"unsupported bundle version {version}")
    if header_size != HEADER_SIZE:
        raise BundleError(f"unexpected header size {header_size}")
    if section_count == 0 or section_count > (len(data) - header_size) // SECTION_SIZE:
        raise BundleError("the section table is empty or outside the bundle")
    if bundle_digest(data) != stored_digest:
        raise BundleError("the bundle digest does not match its content")

    sections = []
    section_mask = 0
    for section_index in range(section_count):
        offset = header_size + section_index * SECTION_SIZE
        language_value, function_count, entry_offset, pool_offset, pool_size, reserved = (
            struct.unpack_from("<IIIIII", data, offset)
        )
        if language_value not in LANGUAGES:
            raise BundleError(f"section {section_index} carries unknown language {language_value}")
        language = LANGUAGES[language_value]
        language_bit = 1 << (language_value - 1)
        if section_mask & language_bit:
            raise BundleError(f"language {language} appears more than once")
        section_mask |= language_bit
        if entry_offset > len(data) or function_count > (len(data) - entry_offset) // FUNCTION_SIZE:
            raise BundleError(f"the {language} entry table is outside the bundle")
        if pool_offset > len(data) or pool_size > len(data) - pool_offset:
            raise BundleError(f"the {language} pool is outside the bundle")
        pool = data[pool_offset : pool_offset + pool_size]
        functions = []
        function_names = set()
        for function_index in range(function_count):
            entry = entry_offset + function_index * FUNCTION_SIZE
            name_offset, source_offset, source_size, requires_offset = struct.unpack_from(
                "<IIII", data, entry
            )
            if source_offset > pool_size or source_size > pool_size - source_offset:
                raise BundleError(f"the {language} source of function {function_index} is outside its pool")
            if language == "spirv" and (pool_offset + source_offset) % 4 != 0:
                raise BundleError(f"the SPIR-V source of function {function_index} is not word aligned")
            name = find_string(pool, name_offset)
            if not name or name in function_names:
                raise BundleError(
                    f"the {language} section carries an empty or duplicate function name '{name}'"
                )
            function_names.add(name)
            functions.append(
                {
                    "name": name,
                    "requires": find_string(pool, requires_offset),
                    "sourceSize": source_size,
                }
            )
        sections.append(
            {
                "language": language,
                "functionCount": function_count,
                "entryBytes": function_count * FUNCTION_SIZE,
                "poolBytes": pool_size,
                "sectionBytes": function_count * FUNCTION_SIZE + pool_size,
                "zlibPoolBytes": len(zlib.compress(pool, 9)),
                "reserved": reserved,
                "functions": functions,
            }
        )
    if section_mask != language_mask:
        raise BundleError(
            f"the header language mask {language_mask:#x} disagrees with the sections {section_mask:#x}"
        )
    return {
        "path": str(path),
        "bytes": len(data),
        "version": version,
        "languageMask": language_mask,
        "digest": stored_digest,
        "sections": sections,
    }


def inspect(path: Path) -> dict:
    data = path.read_bytes()
    if len(data) < CONTAINER_HEADER_SIZE:
        raise BundleError("the container is shorter than its header")
    if data[: len(CONTAINER_MAGIC)] != CONTAINER_MAGIC:
        raise BundleError("the container magic does not match")
    version = read_u32(data, 8)
    compression = read_u32(data, 12)
    stored_size = read_u32(data, 16)
    uncompressed_size = read_u32(data, 20)
    if version != CONTAINER_VERSION:
        raise BundleError(f"unsupported container version {version}")
    if stored_size != len(data) - CONTAINER_HEADER_SIZE:
        raise BundleError("the container payload size does not match the file")
    if uncompressed_size == 0 or uncompressed_size > CONTAINER_MAX_UNCOMPRESSED_SIZE:
        raise BundleError("the container uncompressed size is empty or beyond the format ceiling")
    payload = data[CONTAINER_HEADER_SIZE:]
    if compression == 0:
        if stored_size != uncompressed_size:
            raise BundleError("the raw container sizes disagree")
        inner = payload
    elif compression == 1:
        try:
            decoder = zlib.decompressobj()
            inner = decoder.decompress(payload, uncompressed_size)
            inner += decoder.flush()
        except zlib.error as error:
            raise BundleError(f"the zlib container payload is corrupt: {error}") from error
        if not decoder.eof or decoder.unused_data or decoder.unconsumed_tail:
            raise BundleError("the zlib container payload is incomplete or carries trailing bytes")
    else:
        raise BundleError(f"the container carries unknown compression {compression}")
    if len(inner) != uncompressed_size:
        raise BundleError("the container payload does not inflate to its declared size")
    report = inspect_inner(inner, path)
    report.update(
        {
            "containerBytes": len(data),
            "containerCompression": "none" if compression == 0 else "zlib",
            "containerStoredBytes": stored_size,
            "containerUncompressedBytes": uncompressed_size,
        }
    )
    report["bytes"] = len(inner)
    return report


def expected_languages(value: str) -> set:
    languages = {item.strip().lower() for item in value.split(",") if item.strip()}
    unknown = languages - set(LANGUAGES.values())
    if unknown:
        raise BundleError(f"unknown expected language(s): {', '.join(sorted(unknown))}")
    return languages


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("bundle", type=Path)
    parser.add_argument("--expect", help="comma-separated languages the bundle must carry")
    parser.add_argument("--json", action="store_true", help="print the full report as JSON")
    args = parser.parse_args()
    try:
        report = inspect(args.bundle)
        if args.expect:
            actual = {section["language"] for section in report["sections"]}
            expected = expected_languages(args.expect)
            if actual != expected:
                raise BundleError(
                    f"expected languages {sorted(expected)} but the bundle carries {sorted(actual)}"
                )
    except (BundleError, OSError) as error:
        print(f"ERROR: {args.bundle}: {error}", file=sys.stderr)
        return 1

    if args.json:
        print(json.dumps(report, indent=2, sort_keys=True))
        return 0
    print(
        f"{report['path']}: container={report['containerBytes']} bytes "
        f"({report['containerCompression']}), inner={report['bytes']} bytes, "
        f"version {report['version']}"
    )
    for section in report["sections"]:
        ratio = section["poolBytes"] / max(1, section["zlibPoolBytes"])
        print(
            f"  {section['language']:5} functions={section['functionCount']:4} "
            f"entries={section['entryBytes']:7} pool={section['poolBytes']:8} "
            f"zlib9={section['zlibPoolBytes']:8} ratio={ratio:.2f}"
        )
    return 0


if __name__ == "__main__":
    sys.exit(main())
