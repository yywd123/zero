from __future__ import annotations

import re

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


def decode_capture(section: dict[str, object]) -> None:
    fields = section["fields"]
    assert isinstance(fields, dict)
    expected = {
        "status", "ready_cpus", "committed_cpus", "targeted_cpus",
        "targeted_committed", "local_status", "local_source", "local_vector",
        "local_rip",
    }
    if set(fields) != expected or fields["status"] not in ("complete", "incomplete") \
            or fields["local_status"] not in ("committed", "missing"):
        raise DumpSchemaError("capture fields do not match capture.v1")
    ready = _hex64(fields["ready_cpus"], "capture ready_cpus")
    committed = _hex64(fields["committed_cpus"], "capture committed_cpus")
    targeted = _hex64(fields["targeted_cpus"], "capture targeted_cpus")
    targeted_committed = _hex64(
        fields["targeted_committed"], "capture targeted_committed",
    )
    source = _hex64(fields["local_source"], "capture local_source")
    vector = _hex64(fields["local_vector"], "capture local_vector")
    rip = _hex64(fields["local_rip"], "capture local_rip")
    local_committed = fields["local_status"] == "committed"
    complete = local_committed and targeted == targeted_committed
    if targeted > ready or targeted_committed > targeted \
            or committed < targeted_committed + (1 if local_committed else 0) \
            or vector > 0xff:
        raise DumpSchemaError("capture counters or local record exceed capture.v1")
    if local_committed:
        if source not in (1, 2, 3) or committed == 0 \
                or (source == 3 and vector != 0):
            raise DumpSchemaError("committed local record contradicts capture.v1")
    elif source != 0 or vector != 0 or rip != 0:
        raise DumpSchemaError("missing local record carries capture evidence")
    if fields["status"] != ("complete" if complete else "incomplete"):
        raise DumpSchemaError("capture status contradicts capture evidence")


def decode_boot(section: dict[str, object]) -> None:
    fields = section["fields"]
    assert isinstance(fields, dict)
    if set(fields) != {"status", "source", "nonce"}:
        raise DumpSchemaError("boot fields do not match boot.v1")
    if fields["status"] == "available":
        if fields["source"] not in ("rdseed", "rdrand") \
                or re.fullmatch(r"[0-9a-f]{32}", fields["nonce"]) is None:
            raise DumpSchemaError("available boot nonce is malformed")
    elif fields["status"] == "unavailable":
        if fields["source"] != "none" or fields["nonce"] != "unavailable":
            raise DumpSchemaError("unavailable boot nonce carries entropy evidence")
    else:
        raise DumpSchemaError("boot nonce status is invalid")



def decode_root_terminal(section: dict[str, object]) -> None:
    records = section["records"]
    if section.get("begin_fields") != {} or section.get("end_fields") != {} \
            or not isinstance(records, list) or len(records) != 1:
        raise DumpSchemaError("root terminal requires exactly one scalar record")
    record = str(records[0])
    if re.fullmatch(r"[!-~]+(?: [!-~]+)*", record) is None:
        raise DumpSchemaError("root terminal requires canonical ASCII spaces")
    fields = scalar_fields(record.split(" "))
    expected = {
        "main_state", "main_source", "main_status_state", "primary_state",
        "stop_available", "delivery_failed", "targets", "acknowledgements",
        "started_cpu_coverage", "started", "skipped_unusable", "stop_status",
        "report_delivery",
    }
    source = fields.get("main_source")
    state = fields.get("main_status_state")
    if fields.get("main_state") != "exited" or source not in {
        "thread-exit", "process-exit", "process-terminate", "thread-terminate",
        "user-fault", "process-dying", "address-space-unavailable", "unknown",
    } or state not in {"known", "not-applicable", "unknown"}:
        raise DumpSchemaError("root terminal main fact is invalid")
    if source in {"thread-exit", "thread-terminate"}:
        allowed = {"not-applicable"}
    elif source in {"process-exit", "process-terminate", "user-fault"}:
        allowed = {"known", "unknown"}
    else:
        allowed = {"unknown"}
    if state not in allowed:
        raise DumpSchemaError("root terminal main status is not applicable")
    if state == "known":
        expected.add("main_status")
    primary = fields.get("primary_state")
    if primary == "present":
        expected.update({"primary_reason", "primary_status_state"})
        reason = fields.get("primary_reason")
        primary_status = fields.get("primary_status_state")
        if reason not in {"normal", "terminated", "user-fault", "last-thread", "construction"} \
                or primary_status not in {"known", "unknown"} \
                or (reason == "last-thread" and primary_status != "unknown"):
            raise DumpSchemaError("root terminal process primary is invalid")
        if primary_status == "known":
            expected.add("primary_status")
    elif primary != "absent":
        raise DumpSchemaError("root terminal primary presence is invalid")
    if set(fields) != expected:
        raise DumpSchemaError("root terminal fields are missing or undeclared")
    for name in ("main_status", "primary_status"):
        if name in fields:
            _hex64(fields[name], name)
    available = _hex64(fields["stop_available"], "stop availability")
    failed = _hex64(fields["delivery_failed"], "stop delivery")
    targets = _hex64(fields["targets"], "stop targets")
    acknowledgements = _hex64(fields["acknowledgements"], "stop acknowledgements")
    report_delivery = _hex64(fields["report_delivery"], "terminal report delivery")
    started = _hex64(fields["started"], "started CPUs")
    skipped = _hex64(fields["skipped_unusable"], "skipped unusable CPUs")
    coverage = fields["started_cpu_coverage"]
    if available not in {0, 1} or failed not in {0, 1} \
            or acknowledgements > targets or targets > 0xffffffff \
            or (not available and (failed or targets or acknowledgements)) \
            or coverage not in {"proven", "unknown", "incomplete"} \
            or (coverage == "proven" and started == 0 and targets != 0) \
            or report_delivery == 0 or started + skipped > 0xffffffff:
        raise DumpSchemaError("root terminal stop observations are invalid")
    status = "incomplete" if (not available or failed or acknowledgements < targets
                              or coverage == "incomplete") else (
                                  "unknown" if coverage == "unknown" else "complete")
    if fields["stop_status"] != status:
        raise DumpSchemaError("root terminal stop status contradicts observations")
    section["fields"] = fields
    section["records"] = []


def decode_diagnostic(section: dict[str, object]) -> None:
    records = section["records"]
    assert isinstance(records, list)
    if section.get("begin_fields") != {} or section.get("end_fields") != {} \
            or len(records) != 1:
        raise DumpSchemaError("diagnostic section does not match diagnostic.v1")
    fields = scalar_fields(str(records[0]).split())
    expected = {"entry", "origin", "source", "vector", "rip", "cs", "rflags", "rsp"}
    if set(fields) != expected or fields["entry"] != "architectural-nmi" \
            or fields["origin"] != "unknown" or fields["source"] != "ist":
        raise DumpSchemaError("diagnostic fields do not match diagnostic.v1")
    for name in ("vector", "rip", "cs", "rflags", "rsp"):
        _hex64(fields[name], f"diagnostic {name}")
    section["fields"] = fields
    section["records"] = []


def decode_test(section: dict[str, object]) -> None:
    records = section["records"]
    assert isinstance(records, list)
    if section.get("begin_fields") != {} or section.get("end_fields") != {} \
            or len(records) != 1:
        raise DumpSchemaError("test section does not match test.v1")
    fields = scalar_fields(str(records[0]).split())
    if set(fields) != {"test_result"} or fields["test_result"] not in ("pass", "fail"):
        raise DumpSchemaError("test fields do not match test.v1")
    section["fields"] = fields
    section["records"] = []


def decode_stop(section: dict[str, object]) -> None:
    fields = section["fields"]
    assert isinstance(fields, dict)
    if set(fields) != {
        "targets", "acknowledgements", "stop_available", "delivery_failed", "status",
    }:
        raise DumpSchemaError("stop.v1 fields do not match its schema")
    targets = _hex64(fields["targets"], "stop targets")
    acknowledgements = _hex64(fields["acknowledgements"], "stop acknowledgements")
    stop_available = _hex64(fields["stop_available"], "stop availability")
    delivery_failed = _hex64(fields["delivery_failed"], "stop delivery status")
    complete = delivery_failed == 0 and acknowledgements == targets
    if stop_available not in (0, 1) or delivery_failed not in (0, 1) \
            or acknowledgements > targets or (targets != 0 and stop_available == 0) \
            or fields["status"] != ("complete" if complete else "incomplete"):
        raise DumpSchemaError("stop.v1 values contradict its schema")


def _read_uint(payload: bytes, offset: int, width: int, description: str) -> tuple[int, int]:
    end = offset + width
    if end > len(payload):
        raise DumpSchemaError(f"cpus payload truncates {description}")
    return int.from_bytes(payload[offset:end], "little"), end


def decode_cpus(section: dict[str, object]) -> None:
    raw_records = section["records"]
    metadata = section["begin_fields"]
    end_fields = section.get("end_fields")
    assert isinstance(raw_records, list)
    assert isinstance(metadata, dict)
    if set(metadata) != {
        "status", "encoding", "total_cpus", "serialized_cpus", "payload_bytes",
    } or metadata["status"] not in ("complete", "truncated") \
            or metadata["encoding"] != "hex" or end_fields != {}:
        raise DumpSchemaError("cpus metadata does not match cpus.v1")
    total_cpus = _hex64(metadata["total_cpus"], "cpus total_cpus")
    serialized_cpus = _hex64(metadata["serialized_cpus"], "cpus serialized_cpus")
    payload_bytes = _hex64(metadata["payload_bytes"], "cpus payload_bytes")
    payload_hex = "".join(str(record) for record in raw_records)
    if any(character not in "0123456789abcdef" for character in payload_hex):
        raise DumpSchemaError("cpus payload contains non-hex data")
    try:
        payload = bytes.fromhex(payload_hex)
    except ValueError as error:
        raise DumpSchemaError("cpus payload is malformed") from error
    if len(payload) != payload_bytes or serialized_cpus != min(total_cpus, 256):
        raise DumpSchemaError("cpus payload length or count exceeds cpus.v1")
    if metadata["status"] != ("complete" if total_cpus <= 256 else "truncated"):
        raise DumpSchemaError("cpus status contradicts its counts")

    names = (
        "rax", "rbx", "rcx", "rdx", "rsi", "rdi", "rbp", "r8", "r9",
        "r10", "r11", "r12", "r13", "r14", "r15", "rip", "cs",
        "rflags", "rsp", "ss", "cr2", "cr3",
    )
    records: list[dict[str, object]] = []
    offset = 0
    for _ in range(serialized_cpus):
        apic_id, offset = _read_uint(payload, offset, 4, "APIC ID")
        slot_state, offset = _read_uint(payload, offset, 1, "slot state")
        cpu_flags, offset = _read_uint(payload, offset, 1, "CPU flags")
        if slot_state not in (0, 1, 2) or cpu_flags & ~0x0f:
            raise DumpSchemaError("cpus entry has invalid state or flags")
        ready = bool(cpu_flags & 0x01)
        targeted = bool(cpu_flags & 0x02)
        acknowledged = bool(cpu_flags & 0x04)
        local = bool(cpu_flags & 0x08)
        if local and targeted or targeted and not ready \
                or acknowledged and (not targeted or slot_state != 2):
            raise DumpSchemaError("cpus entry contradicts target/ACK invariants")
        record: dict[str, object] = {
            "apic_id": apic_id,
            "slot_state": ("missing", "active", "committed")[slot_state],
            "diag_ready": ready,
            "targeted": targeted,
            "acknowledged": acknowledged,
            "local": local,
        }
        if slot_state == 2:
            source, offset = _read_uint(payload, offset, 1, "source")
            validity, offset = _read_uint(payload, offset, 1, "validity flags")
            vector, offset = _read_uint(payload, offset, 1, "vector")
            error_code, offset = _read_uint(payload, offset, 8, "error code")
            values: dict[str, int] = {}
            for name in names:
                values[name], offset = _read_uint(payload, offset, 8, name)
            if source not in (1, 2, 3):
                raise DumpSchemaError("cpus committed record has invalid source")
            if source == 1:
                required = 0x01 | 0x04 | 0x08 | 0x20 | 0x80
                if validity not in (required, required | 0x40) or values["cr2"] != 0 \
                        or bool(validity & 0x40) != ((values["cs"] & 3) == 3):
                    raise DumpSchemaError("cpus IST record contradicts its validity")
            elif source == 2:
                required = 0x01 | 0x02 | 0x04 | 0x20
                expected = required
                if vector == 0x0e:
                    expected |= 0x10
                if (values["cs"] & 3) == 3:
                    expected |= 0x08 | 0x40
                if validity != expected or (vector != 0x0e and values["cr2"] != 0) \
                        or not (validity & 0x08) and values["ss"] != 0:
                    raise DumpSchemaError("cpus exception record contradicts its validity")
            else:
                if validity != (0x02 | 0x04 | 0x20) or vector != 0 or error_code != 0 \
                        or any(values[name] != 0 for name in names[:6] + names[7:15]) \
                        or any(values[name] != 0 for name in ("cs", "rflags", "ss", "cr2")):
                    raise DumpSchemaError("cpus panic record contradicts its validity")
            record.update({
                "source": source,
                "validity": validity,
                "vector": vector,
                "error_code": f"{error_code:016x}",
            })
            record.update({name: f"{value:016x}" for name, value in values.items()})
        records.append(record)
    if offset != len(payload):
        raise DumpSchemaError("cpus payload has trailing bytes")
    apic_ids = [int(record["apic_id"]) for record in records]
    if apic_ids != sorted(set(apic_ids)):
        raise DumpSchemaError("cpus APIC IDs are not strictly increasing")
    if sum(bool(record["local"]) for record in records) > 1:
        raise DumpSchemaError("cpus payload has multiple local records")
    section["crash_records"] = records
    section["counts"] = {
        "ready_cpus": sum(bool(record["diag_ready"]) for record in records),
        "committed_cpus": sum(record["slot_state"] == "committed" for record in records),
        "targeted_cpus": sum(bool(record["targeted"]) for record in records),
        "targeted_committed": sum(bool(record["targeted"])
                                    and record["slot_state"] == "committed" for record in records),
        "acknowledged_cpus": sum(bool(record["acknowledged"]) for record in records),
    }
    section["records"] = []


def validate_sections(
    sections: list[dict[str, object]], kind: str, reason: str,
) -> None:
    boot = [section for section in sections
            if section.get("schema") == "zero.dump.boot.v1"]
    if len(boot) != 1 or not isinstance(boot[0].get("fields"), dict):
        raise DumpSchemaError("expected exactly one boot.v1 record")
    if kind == "termination":
        roots = [section for section in sections
                 if section.get("schema") == "zero.dump.root-terminal.experimental"]
        reports = [section for section in sections
                   if section.get("schema") == "zero.dump.root-report.experimental"]
        if len(roots) != 1 or len(reports) > 1 or len(sections) != 2 + len(reports):
            raise DumpSchemaError("root terminal permits only boot, unique root primary and optional root report")
        return

    primary_schemas = {
        "zero.dump.test.v1", "zero.dump.root-terminal.experimental", "zero.dump.panic.v1",
        "zero.dump.exception.v1", "zero.dump.ist.v1", "zero.dump.diagnostic.v1",
    }
    expected_primary = {
        ("completion", "test-pass"): "zero.dump.test.v1",
        ("completion", "test-fail"): "zero.dump.test.v1",

        ("fatal", "panic"): "zero.dump.panic.v1",
        ("fatal", "kernel-exception"): "zero.dump.exception.v1",
        ("fatal", "ist"): "zero.dump.ist.v1",
        ("diagnostic", "nmi-snapshot"): "zero.dump.diagnostic.v1",
    }[(kind, reason)]
    primaries = [section for section in sections
                 if section.get("schema") in primary_schemas]
    if len(primaries) != 1 or primaries[0].get("schema") != expected_primary:
        raise DumpSchemaError(
            f"{kind}/{reason} requires exactly one {expected_primary} primary section"
        )

    if expected_primary == "zero.dump.test.v1":
        fields = primaries[0].get("fields")
        expected_result = "pass" if reason == "test-pass" else "fail"
        if not isinstance(fields, dict) or fields.get("test_result") != expected_result:
            raise DumpSchemaError("test.v1 result contradicts terminal reason")

    if reason == "nmi-snapshot":
        stops = [section for section in sections
                 if section.get("schema") == "zero.dump.stop.v1"]
        rings = [section for section in sections
                 if section.get("schema") == "zero.dump.ring.v1"]
        if len(stops) != 1 or stops[0].get("fields", {}).get("status") != "complete":
            raise DumpSchemaError("diagnostic snapshot requires complete stop.v1")
        if len(rings) != 1 or rings[0].get("begin_fields", {}).get("status") != "ok" \
                or not isinstance(rings[0].get("payload"), bytes):
            raise DumpSchemaError("diagnostic snapshot requires readable ring.v1")
    cpus = [section for section in sections if section.get("schema") == "zero.dump.cpus.v1"]
    if not cpus:
        return
    if len(cpus) != 1:
        raise DumpSchemaError("expected exactly one cpus.v1 section")
    metadata = cpus[0].get("begin_fields")
    if not isinstance(metadata, dict):
        raise DumpSchemaError("cpus.v1 has no metadata")
    complete = metadata.get("status") == "complete"
    counts = cpus[0].get("counts")
    records = cpus[0].get("crash_records")
    if not isinstance(counts, dict) or not isinstance(records, list):
        raise DumpSchemaError("cpus.v1 has no decoded evidence")
    captures = [section for section in sections
                if section.get("schema") == "zero.dump.capture.v1"]
    if len(captures) != 1 or not isinstance(captures[0].get("fields"), dict):
        raise DumpSchemaError("complete cpus.v1 requires one capture.v1")
    capture = captures[0]["fields"]
    assert isinstance(capture, dict)
    total_cpus = _hex64(metadata["total_cpus"], "cpus total_cpus")
    for name in ("ready_cpus", "committed_cpus", "targeted_cpus", "targeted_committed"):
        captured = _hex64(capture[name], f"capture {name}")
        if captured > total_cpus or (complete and captured != counts[name]) \
                or (not complete and captured < counts[name]):
            raise DumpSchemaError("capture.v1 counts contradict cpus.v1")
    local = next((record for record in records if record.get("local")), None)
    local_committed = local is not None and local.get("slot_state") == "committed"
    if local_committed:
        if capture["local_status"] != "committed" \
                or _hex64(capture["local_source"], "capture local_source") != local["source"] \
                or _hex64(capture["local_vector"], "capture local_vector") != local["vector"] \
                or capture["local_rip"] != local["rip"]:
            raise DumpSchemaError("capture.v1 local evidence contradicts cpus.v1")
    elif (local is not None and capture["local_status"] != "missing") \
            or (complete and capture["local_status"] == "committed"):
        raise DumpSchemaError("capture.v1 local status contradicts cpus.v1")
    stops = [section for section in sections if section.get("schema") == "zero.dump.stop.v1"]
    if len(stops) != 1 or not isinstance(stops[0].get("fields"), dict):
        raise DumpSchemaError("cpus.v1 requires one stop.v1 record")
    stop = stops[0]["fields"]
    assert isinstance(stop, dict)
    if set(stop) != {
        "targets", "acknowledgements", "stop_available", "delivery_failed", "status",
    }:
        raise DumpSchemaError("stop.v1 fields do not match its schema")
    stop_targets = _hex64(stop["targets"], "stop targets")
    stop_acknowledgements = _hex64(stop["acknowledgements"], "stop acknowledgements")
    stop_available = _hex64(stop["stop_available"], "stop availability")
    delivery_failed = _hex64(stop["delivery_failed"], "stop delivery status")
    stop_complete = delivery_failed == 0 and stop_acknowledgements == stop_targets
    if stop_available not in (0, 1) or delivery_failed not in (0, 1) \
            or stop_acknowledgements > stop_targets \
            or (stop_targets != 0 and stop_available == 0) \
            or stop["status"] != ("complete" if stop_complete else "incomplete"):
        raise DumpSchemaError("stop.v1 values contradict its schema")
    capture_targets = _hex64(capture["targeted_cpus"], "capture targeted_cpus")
    capture_targeted_committed = _hex64(
        capture["targeted_committed"], "capture targeted_committed",
    )
    if stop_targets != capture_targets or stop_targets > total_cpus \
            or stop_acknowledgements > capture_targeted_committed:
        raise DumpSchemaError("stop.v1 summary contradicts capture.v1")
    if (complete and (stop_targets != counts["targeted_cpus"]
                      or stop_acknowledgements != counts["acknowledged_cpus"])) \
            or (not complete and (stop_targets < counts["targeted_cpus"]
                                  or stop_acknowledgements < counts["acknowledged_cpus"])):
        raise DumpSchemaError("stop.v1 counts contradict cpus.v1")


def _integrity_mix(value: int, field: int) -> int:
    return ((value ^ (field & 0xffffffffffffffff)) * 1099511628211) & 0xffffffffffffffff


def _hex64(value: object, description: str) -> int:
    text = str(value)
    if re.fullmatch(r"[0-9a-f]{16}", text) is None:
        raise DumpSchemaError(f"{description} is not fixed-width lowercase hex")
    return int(text, 16)


def decode_sidecar(section: dict[str, object]) -> None:
    raw_records = section["records"]
    assert isinstance(raw_records, list)
    metadata = section["begin_fields"]
    assert isinstance(metadata, dict)
    if set(metadata) != {
        "status", "first_sequence", "next_sequence", "copied_records",
        "missing_records", "dropped_records", "truncated",
    } or metadata["status"] != "ok":
        raise DumpSchemaError("sidecar metadata does not match sidecar.v1")
    first_sequence = _hex64(metadata["first_sequence"], "sidecar first_sequence")
    next_sequence = _hex64(metadata["next_sequence"], "sidecar next_sequence")
    copied_records = _hex64(metadata["copied_records"], "sidecar copied_records")
    missing_records = _hex64(metadata["missing_records"], "sidecar missing_records")
    dropped_records = _hex64(metadata["dropped_records"], "sidecar dropped_records")
    truncated = _hex64(metadata["truncated"], "sidecar truncated")
    if truncated not in (0, 1) or copied_records != len(raw_records):
        raise DumpSchemaError("sidecar metadata does not match its records")
    if truncated != 0 or next_sequence > 256:
        raise DumpSchemaError("sidecar metadata exceeds sidecar.v1 capacity")
    if dropped_records != 0 and next_sequence != 256:
        raise DumpSchemaError("sidecar dropped records require a full sidecar")
    if next_sequence == 0 and (first_sequence != 0 or copied_records != 0
                              or missing_records != 0):
        raise DumpSchemaError("empty sidecar sequence bounds are inconsistent")
    if next_sequence != 0 and (first_sequence != 1
                               or copied_records + missing_records != next_sequence):
        raise DumpSchemaError("sidecar sequence bounds are inconsistent")

    records: list[dict[str, object]] = []
    expected_fields = (
        "sequence", "event", "status", "flags", "arg0", "arg1", "arg2",
        "arg3", "integrity",
    )
    parsed_sequences: list[int] = []
    for raw_record in raw_records:
        tokens = str(raw_record).split()
        if not tokens or tokens[0] != "zero.dump.sidecar.v1":
            raise DumpSchemaError("sidecar record does not match sidecar.v1")
        fields = scalar_fields(tokens[1:])
        if set(fields) != set(expected_fields):
            raise DumpSchemaError("sidecar record fields do not match sidecar.v1")
        values = {name: _hex64(fields[name], f"sidecar {name}") for name in expected_fields}
        if values["event"] > 0xffffffff or values["flags"] > 0xffffffff \
                or values["status"] > 0xffffffff:
            raise DumpSchemaError("sidecar record field exceeds its ABI width")
        status = values["status"]
        if status & 0x80000000:
            status -= 0x100000000
        integrity = 1469598103934665603
        for value in (
                values["sequence"], values["event"], status, values["flags"],
                values["arg0"], values["arg1"], values["arg2"], values["arg3"],
                ):
            integrity = _integrity_mix(integrity, value)
        if integrity != values["integrity"]:
            raise DumpSchemaError("sidecar record integrity mismatch")
        record: dict[str, object] = {
            "sequence": fields["sequence"],
            "event": values["event"],
            "status": status,
            "flags": values["flags"],
            "arg0": fields["arg0"],
            "arg1": fields["arg1"],
            "arg2": fields["arg2"],
            "arg3": fields["arg3"],
            "integrity": fields["integrity"],
        }
        records.append(record)
        parsed_sequences.append(values["sequence"])
    if parsed_sequences != sorted(set(parsed_sequences)):
        raise DumpSchemaError("sidecar record sequences are not strictly increasing")
    if records and (parsed_sequences[0] < first_sequence
                    or parsed_sequences[-1] > next_sequence):
        raise DumpSchemaError("sidecar sequence bounds do not match its records")
    section["diagnostic_records"] = records
    section["records"] = []


def decode_messages(section: dict[str, object]) -> None:
    raw_records = section["records"]
    assert isinstance(raw_records, list)
    metadata = section["begin_fields"]
    assert isinstance(metadata, dict)
    if section.get("end_fields") != {} or set(metadata) != {
        "status", "capacity", "first_available_sequence", "first_sequence",
        "next_sequence", "copied_records", "missing_records", "dropped_records",
        "overwritten_records", "truncated",
    } or metadata["status"] != "ok":
        raise DumpSchemaError("messages metadata does not match messages.v1")
    values = {
        name: _hex64(metadata[name], f"messages {name}") for name in (
            "capacity", "first_available_sequence", "first_sequence",
            "next_sequence", "copied_records", "missing_records", "dropped_records",
            "overwritten_records", "truncated",
        )
    }
    if values["capacity"] != 128 or values["truncated"] not in (0, 1) \
            or values["copied_records"] != len(raw_records) \
            or values["dropped_records"] > values["next_sequence"]:
        raise DumpSchemaError("messages metadata exceeds messages.v1")
    available = min(values["next_sequence"], values["capacity"])
    inspected = min(available, 64)
    expected_first_available = (
        values["next_sequence"] - available + 1 if available else 0
    )
    expected_first = values["next_sequence"] - inspected + 1 if inspected else 0
    if values["first_available_sequence"] != expected_first_available \
            or values["first_sequence"] != expected_first \
            or values["overwritten_records"] != max(expected_first_available - 1, 0) \
            or values["copied_records"] + values["missing_records"] != inspected \
            or values["truncated"] != int(inspected < available):
        raise DumpSchemaError("messages sequence or overwrite bounds are inconsistent")

    records: list[dict[str, object]] = []
    expected_fields = (
        "sequence", "message", "source", "flags", "arg0", "arg1", "arg2",
        "arg3", "integrity",
    )
    parsed_sequences: list[int] = []
    catalog_values: list[dict[str, int]] = []
    for raw_record in raw_records:
        tokens = str(raw_record).split()
        if not tokens or tokens[0] != "zero.dump.messages.v1":
            raise DumpSchemaError("message record does not match messages.v1")
        fields = scalar_fields(tokens[1:])
        if set(fields) != set(expected_fields):
            raise DumpSchemaError("message record fields do not match messages.v1")
        record_values = {
            name: _hex64(fields[name], f"messages {name}") for name in expected_fields
        }
        if any(record_values[name] > 0xffffffff
               for name in ("message", "source", "flags")):
            raise DumpSchemaError("message record field exceeds its ABI width")
        integrity = 1469598103934665603
        for value in (
                record_values["sequence"], record_values["message"],
                record_values["source"], record_values["flags"],
                record_values["arg0"], record_values["arg1"],
                record_values["arg2"], record_values["arg3"],
                ):
            integrity = _integrity_mix(integrity, value)
        if integrity != record_values["integrity"]:
            raise DumpSchemaError("message record integrity mismatch")
        memory_summary = record_values["message"] == 0x100 \
            and record_values["arg0"] != 0 and record_values["arg1"] == 4096 \
            and 1 <= record_values["arg2"] <= 64 and record_values["arg3"] == 0
        topology_summary = record_values["message"] == 0x101 \
            and record_values["arg0"] != 0 \
            and record_values["arg1"] <= record_values["arg0"] \
            and record_values["arg2"] <= 0xffffffff \
            and record_values["arg3"] in (0, 1)
        line_bytes = record_values["arg0"]
        writeback_method = record_values["arg1"]
        writeback_available = record_values["arg2"]
        cache_summary = record_values["message"] == 0x102 \
            and record_values["arg3"] == 0 \
            and ((line_bytes == 0 and writeback_method == 0
                  and writeback_available == 0)
                 or (line_bytes != 0 and line_bytes <= 4096
                     and line_bytes & (line_bytes - 1) == 0
                     and writeback_method in (1, 2, 3)
                     and writeback_available == 1))
        pci_total = record_values["arg0"]
        pci_emitted = record_values["arg1"]
        pci_summary = record_values["message"] == 0x103 \
            and record_values["arg2"] == 32 \
            and pci_emitted == min(pci_total, 32) \
            and record_values["arg3"] == int(pci_total > pci_emitted)
        acpi_table_count = record_values["arg0"]
        acpi_present_mask = record_values["arg1"]
        acpi_summary = record_values["message"] == 0x104 \
            and acpi_table_count >= acpi_present_mask.bit_count() \
            and acpi_present_mask & ~0x1f == 0 \
            and record_values["arg2"] == 0x1f \
            and record_values["arg3"] == 0
        dmar_summary = record_values["message"] == 0x105 \
            and 1 <= record_values["arg0"] <= 64 \
            and record_values["arg1"] <= 0xff \
            and record_values["arg2"] <= 16 \
            and record_values["arg3"] & ~(0xff | (1 << 32)) == 0 \
            and (record_values["arg3"] & 0xff) <= 16
        implementation = record_values["arg0"]
        runtime = record_values["arg1"]
        unit_count = record_values["arg2"]
        translation = record_values["arg3"]
        iommu_summary = record_values["message"] == 0x106 \
            and implementation <= 5 and runtime <= 7 and unit_count <= 16 \
            and translation <= 3 \
            and ((implementation == 0 and runtime == 0 and unit_count == 0
                  and translation == 0)
                 or (implementation == 1 and runtime == 0
                     and translation == 1)
                 or (implementation == 2 and runtime == 0 and unit_count == 0
                     and translation == 1)
                 or (implementation == 3 and runtime in (0, 1)
                     and unit_count != 0 and translation == 1)
                 or (implementation == 4 and runtime == 0 and unit_count == 0
                     and translation == 3)
                 or (implementation == 5 and runtime == 5
                     and unit_count != 0 and translation == 2))
        plan_state = record_values["arg0"]
        plan_summary = record_values["message"] == 0x107 \
            and ((plan_state in (1, 2) and 1 <= record_values["arg1"] <= 16
                  and record_values["arg2"] <= 256
                  and record_values["arg3"] == 258)
                 or (plan_state in (3, 4)
                     and record_values["arg1"] == 0
                     and record_values["arg2"] == 0
                     and record_values["arg3"] == 0))
        unit_identity = record_values["message"] == 0x108 \
            and record_values["arg0"] < 16 \
            and record_values["arg1"] <= 0xffff \
            and record_values["arg2"] != 0 \
            and record_values["arg2"] & 0xfff == 0 \
            and record_values["arg3"] <= 0xffffffff
        unit_capabilities = record_values["message"] == 0x109 \
            and record_values["arg0"] < 16 \
            and record_values["arg3"] in (0, 1)
        receipt_root = record_values["message"] == 0x10a \
            and all(record_values[f"arg{index}"] <= 0xffffffff
                    for index in range(4))
        receipt_translation = record_values["message"] == 0x10b \
            and all(record_values[f"arg{index}"] <= 0xffffffff
                    for index in range(3)) \
            and record_values["arg3"] in (0, 1)
        platform_summary = record_values["message"] == 0x10c \
            and record_values["arg0"] == 1 \
            and record_values["arg1"] == 1 \
            and record_values["arg2"] == 4 \
            and record_values["arg3"] in (0, 1)
        if record_values["source"] != 1 or record_values["flags"] != 0 \
                or not (memory_summary or topology_summary or cache_summary
                        or pci_summary or acpi_summary or dmar_summary
                        or iommu_summary or plan_summary or unit_identity
                        or unit_capabilities or receipt_root
                        or receipt_translation or platform_summary):
            raise DumpSchemaError("message record does not match its catalog ABI")
        records.append({
            "sequence": fields["sequence"],
            "message": record_values["message"],
            "source": record_values["source"],
            "flags": record_values["flags"],
            "arg0": fields["arg0"],
            "arg1": fields["arg1"],
            "arg2": fields["arg2"],
            "arg3": fields["arg3"],
            "integrity": fields["integrity"],
        })
        parsed_sequences.append(record_values["sequence"])
        catalog_values.append(record_values)
    if parsed_sequences != sorted(set(parsed_sequences)):
        raise DumpSchemaError("message record sequences are not strictly increasing")
    if records and (parsed_sequences[0] < values["first_sequence"]
                    or parsed_sequences[-1] > values["next_sequence"]):
        raise DumpSchemaError("messages sequence bounds do not match its records")
    vtd_records = [record for record in catalog_values
                   if 0x105 <= record["message"] <= 0x10b]
    if vtd_records:
        summaries = [record for record in vtd_records if record["message"] == 0x106]
        if len(summaries) != 1:
            raise DumpSchemaError("messages require exactly one IOMMU summary")
        summary = summaries[0]
        implementation = summary["arg0"]
        unit_count = summary["arg2"]
        dmars = [record for record in vtd_records if record["message"] == 0x105]
        plans = [record for record in vtd_records if record["message"] == 0x107]
        identities = [record for record in vtd_records if record["message"] == 0x108]
        capabilities = [record for record in vtd_records if record["message"] == 0x109]
        roots = [record for record in vtd_records if record["message"] == 0x10a]
        translations = [record for record in vtd_records if record["message"] == 0x10b]
        has_capabilities = implementation in (3, 5)
        if len(dmars) != int(implementation in (1, 3, 5)) \
                or len(plans) != int(has_capabilities) \
                or len(identities) != (unit_count if has_capabilities else 0) \
                or len(capabilities) != (unit_count if has_capabilities else 0) \
                or len(roots) != int(implementation == 5) \
                or len(translations) != int(implementation == 5):
            raise DumpSchemaError("messages IOMMU record set is inconsistent")
        expected_indices = list(range(unit_count)) if has_capabilities else []
        if sorted(record["arg0"] for record in identities) != expected_indices \
                or sorted(record["arg0"] for record in capabilities) != expected_indices:
            raise DumpSchemaError("messages VT-d unit records are not contiguous pairs")
        if has_capabilities and dmars[0]["arg2"] != unit_count \
                or has_capabilities and plans[0]["arg1"] != unit_count:
            raise DumpSchemaError("messages VT-d counts contradict their summary")
        if implementation == 3:
            if plans[0]["arg0"] not in (1, 3, 4) \
                    or any(record["arg3"] != 0 for record in capabilities):
                raise DumpSchemaError("messages capability-only lane is inconsistent")
        if implementation == 5:
            full_mask = (1 << unit_count) - 1
            if plans[0]["arg0"] != 2 \
                    or any(record["arg3"] != 1 for record in capabilities) \
                    or any(roots[0][f"arg{index}"] != full_mask
                           for index in range(4)) \
                    or any(translations[0][f"arg{index}"] != full_mask
                           for index in range(3)) \
                    or translations[0]["arg3"] != 0:
                raise DumpSchemaError("messages deny-all lane is inconsistent")
    section["message_records"] = records
    section["records"] = []


def decode_root_report(section: dict[str, object]) -> None:
    """root 自述是自由文本：Kernel 原样搬运，这里也只做拼接，不解析语义。"""
    records = section.get("records")
    section["root_report"] = "\n".join(
        str(record) for record in records) if isinstance(records, list) else ""


SECTION_DECODERS: dict[str, SectionDecoder] = {
    "zero.dump.boot.v1": decode_boot,
    "zero.dump.capture.v1": decode_capture,
    "zero.dump.cpus.v1": decode_cpus,
    "zero.dump.diagnostic.v1": decode_diagnostic,
    "zero.dump.messages.v1": decode_messages,

    "zero.dump.root-terminal.experimental": decode_root_terminal,
    "zero.dump.root-report.experimental": decode_root_report,
    "zero.dump.ring.v1": decode_ring,
    "zero.dump.sidecar.v1": decode_sidecar,
    "zero.dump.stack.v1": decode_stack,
    "zero.dump.stop.v1": decode_stop,
    "zero.dump.test.v1": decode_test,
}


def decode_section(section: dict[str, object]) -> None:
    decoder = SECTION_DECODERS.get(str(section["schema"]))
    if decoder is not None:
        decoder(section)
