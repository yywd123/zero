from __future__ import annotations

from collections.abc import Callable

from structured_kv import StructuredKVError, parse_fields


class DumpSchemaError(ValueError):
    pass


SectionDecoder = Callable[[dict[str, object]], None]


def scalar_fields(tokens: list[str]) -> dict[str, str]:
    try:
        fields = parse_fields(" ".join(tokens))
    except StructuredKVError as error:
        raise DumpSchemaError("record contains malformed or duplicate fields") from error
    if not all(isinstance(value, str) for value in fields.values()):
        raise DumpSchemaError("record fields must be scalar strings")
    return {key: value for key, value in fields.items() if isinstance(value, str)}


def decode_ring(section: dict[str, object]) -> None:
    records = section["records"]
    assert isinstance(records, list)
    metadata = section["begin_fields"]
    assert isinstance(metadata, dict)
    if set(metadata) != {
        "status", "encoding", "commit_sequence", "total_bytes", "rotations",
        "available_bytes", "copied_bytes",
    } or metadata["encoding"] != "hex":
        raise DumpSchemaError("ring metadata does not match ring.v1")
    payload_hex = "".join(records)
    if any(character not in "0123456789abcdef" for character in payload_hex):
        raise DumpSchemaError("ring payload contains non-hex data")
    try:
        payload = bytes.fromhex(payload_hex)
        copied_bytes = int(str(metadata["copied_bytes"]), 16)
    except ValueError as error:
        raise DumpSchemaError("ring payload or copied_bytes is malformed") from error
    if len(payload) != copied_bytes:
        raise DumpSchemaError("ring payload length does not match copied_bytes")
    section["payload"] = payload
    section["records"] = []


def decode_stack(section: dict[str, object]) -> None:
    records = section["records"]
    assert isinstance(records, list)
    frames: list[dict[str, object]] = []
    for record in records:
        tokens = str(record).split()
        if not tokens or tokens[0] != "zero.dump.stack.v1":
            raise DumpSchemaError("stack record does not match stack.v1")
        fields = scalar_fields(tokens[1:])
        if set(fields) != {"frame", "address", "image_offset"}:
            raise DumpSchemaError("stack frame fields do not match stack.v1")
        try:
            depth = int(fields["frame"], 16)
            int(fields["address"], 16)
            int(fields["image_offset"], 16)
        except ValueError as error:
            raise DumpSchemaError("stack frame contains a malformed address") from error
        frames.append({
            "depth": depth,
            "address": fields["address"],
            "image_offset": fields["image_offset"],
        })
    if [frame["depth"] for frame in frames] != list(range(len(frames))):
        raise DumpSchemaError("stack frame depths are not contiguous")
    section["frames"] = frames
    section["records"] = []


SECTION_DECODERS: dict[str, SectionDecoder] = {
    "zero.dump.ring.v1": decode_ring,
    "zero.dump.stack.v1": decode_stack,
}


def decode_section(section: dict[str, object]) -> None:
    decoder = SECTION_DECODERS.get(str(section["schema"]))
    if decoder is not None:
        decoder(section)
