from __future__ import annotations

import ipaddress
import os
import re
from dataclasses import dataclass
from typing import Mapping, Sequence
from urllib.parse import urlsplit


MAX_LOCATOR_BYTES = 4096
MAX_RESOURCE_SIZE = (1 << 63) - 1

_RESOURCE_NAME = re.compile(r"[a-z0-9][a-z0-9._-]{0,63}")
_RESOURCE_IDENTITY = re.compile(
    r"zero\+resource:v1/file/v1\?sha256=([0-9a-f]{64})&size=([1-9][0-9]*)"
)
_ROLE = re.compile(r"[a-z0-9][a-z0-9-]{0,63}")
_DNS_LABEL = re.compile(r"[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?")
_PERCENT_ESCAPE = re.compile(r"%([0-9A-F]{2})")


class PrepareModelError(ValueError):
    pass


@dataclass(frozen=True)
class ResourceIdentity:
    sha256: str
    size: int

    def encode(self) -> str:
        return (
            "zero+resource:v1/file/v1?"
            f"sha256={self.sha256}&size={self.size}"
        )


@dataclass(frozen=True)
class SourceDescriptor:
    origin: str
    kind: str
    locator: str


@dataclass(frozen=True)
class ResourceSpec:
    name: str
    identity: ResourceIdentity
    sources: tuple[SourceDescriptor, ...]
    dynamic_source_kinds: tuple[str, ...]


@dataclass(frozen=True)
class ManualWorkspaceInput:
    path: str
    consumer_role: str
    input_owner: str = "manual-workspace"


@dataclass(frozen=True)
class PreparedResourceInput:
    resource: str
    consumer_role: str
    input_owner: str = "prepared-resource"


@dataclass(frozen=True)
class ReleaseReadonlyPreparedResourceInput:
    resource: str
    consumer_role: str
    input_owner: str = "release-readonly-prepared-resource"


ExecutionInput = (
    ManualWorkspaceInput
    | PreparedResourceInput
    | ReleaseReadonlyPreparedResourceInput
)


def canonical_resource_name(value: object) -> str:
    if not isinstance(value, str) or not _is_ascii(value) \
            or _RESOURCE_NAME.fullmatch(value) is None \
            or value in {".", ".."} \
            or value.encode("ascii").decode("ascii") != value:
        raise PrepareModelError("resource name is not canonical")
    return value


def parse_resource_identity(value: object) -> ResourceIdentity:
    if not isinstance(value, str) or not _is_ascii(value):
        raise PrepareModelError("ResourceIdentity must be canonical ASCII")
    match = _RESOURCE_IDENTITY.fullmatch(value)
    if match is None:
        raise PrepareModelError("ResourceIdentity is not canonical file/v1")
    size = int(match.group(2))
    if size > MAX_RESOURCE_SIZE:
        raise PrepareModelError("ResourceIdentity size is out of range")
    identity = ResourceIdentity(sha256=match.group(1), size=size)
    if identity.encode() != value:
        raise PrepareModelError("ResourceIdentity does not round-trip canonically")
    return identity


def encode_resource_identity(identity: ResourceIdentity) -> str:
    encoded = identity.encode()
    if parse_resource_identity(encoded) != identity:
        raise PrepareModelError("ResourceIdentity fields are invalid")
    return encoded


def parse_source_locator(locator: object, *, allow_https: bool) -> tuple[str, str]:
    if not isinstance(locator, str):
        raise PrepareModelError("source locator must be a string")
    _validate_unicode_locator(locator)
    if locator.startswith("project:"):
        _validate_segment_path(locator.removeprefix("project:"), absolute=False)
        canonical = "project:" + locator.removeprefix("project:")
        kind = "project"
    elif locator.startswith("file:///"):
        path = locator.removeprefix("file:///")
        _validate_segment_path(path, absolute=True)
        canonical = "file:///" + path
        kind = "file"
    elif locator.startswith("https:"):
        if not allow_https:
            raise PrepareModelError("HTTPS is not authorized for a dynamic source")
        canonical = _canonical_https_locator(locator)
        kind = "https"
    else:
        raise PrepareModelError("source locator kind is unsupported")
    if canonical != locator:
        raise PrepareModelError("source locator does not round-trip canonically")
    return kind, canonical


def parse_configured_source(value: object) -> SourceDescriptor:
    if not isinstance(value, dict) or set(value) != {"locator"}:
        raise PrepareModelError("configured source must contain only locator")
    kind, locator = parse_source_locator(value["locator"], allow_https=True)
    return SourceDescriptor(origin="CONFIG", kind=kind, locator=locator)


def parse_dynamic_source(
    locator: object,
    *,
    allowed_kinds: Sequence[str] = ("project", "file"),
) -> SourceDescriptor:
    kind, canonical = parse_source_locator(locator, allow_https=False)
    if any(candidate not in {"project", "file"} for candidate in allowed_kinds) \
            or len(allowed_kinds) != len(set(allowed_kinds)):
        raise PrepareModelError("dynamic source kind ceiling is invalid")
    if kind not in allowed_kinds:
        raise PrepareModelError(f"dynamic source kind is not authorized: {kind}")
    return SourceDescriptor(origin="CLI", kind=kind, locator=canonical)


def parse_resource_spec(name: object, value: object) -> ResourceSpec:
    resource_name = canonical_resource_name(name)
    if not isinstance(value, dict) or set(value) != {
        "identity", "sources", "dynamic_source_kinds",
    }:
        raise PrepareModelError("ResourceSpec has unknown or missing fields")
    raw_sources = value["sources"]
    if not isinstance(raw_sources, list) or not raw_sources:
        raise PrepareModelError("ResourceSpec sources must be a non-empty ordered list")
    if len(raw_sources) > 4:
        raise PrepareModelError("ResourceSpec has more than four configured sources")
    sources = tuple(parse_configured_source(item) for item in raw_sources)
    raw_kinds = value["dynamic_source_kinds"]
    if not isinstance(raw_kinds, list) or any(
        not isinstance(kind, str) or kind not in {"project", "file"}
        for kind in raw_kinds
    ) or len(raw_kinds) != len(set(raw_kinds)):
        raise PrepareModelError(
            "dynamic_source_kinds must be a unique project/file list"
        )
    return ResourceSpec(
        name=resource_name,
        identity=parse_resource_identity(value["identity"]),
        sources=sources,
        dynamic_source_kinds=tuple(raw_kinds),
    )


def validate_execution_inputs(
    value: object,
    resources: Mapping[str, ResourceSpec] | Sequence[str],
    *,
    allow_release_readonly: bool = False,
) -> dict[str, ExecutionInput]:
    if not isinstance(value, dict):
        raise PrepareModelError("execution_inputs must be a table")
    known_resources = _resource_names(resources)
    result: dict[str, ExecutionInput] = {}
    roles: dict[str, str] = {}
    for raw_slot, raw_binding in value.items():
        slot = canonical_resource_name(raw_slot)
        if not isinstance(raw_binding, dict):
            raise PrepareModelError(f"execution_inputs.{slot} must be a table")
        owner = raw_binding.get("input_owner")
        if owner == "manual-workspace":
            _require_fields(raw_binding, {"input_owner", "path", "consumer_role"}, slot)
            binding: ExecutionInput = ManualWorkspaceInput(
                path=canonical_project_relative_path(raw_binding["path"]),
                consumer_role=_consumer_role(raw_binding["consumer_role"]),
            )
        elif owner == "prepared-resource":
            _require_fields(
                raw_binding, {"input_owner", "resource", "consumer_role"}, slot,
            )
            resource = canonical_resource_name(raw_binding["resource"])
            if resource != "ovmf" or resource not in known_resources:
                raise PrepareModelError(
                    f"execution_inputs.{slot}.resource must be the configured ovmf resource"
                )
            binding = PreparedResourceInput(
                resource=resource,
                consumer_role=_consumer_role(raw_binding["consumer_role"]),
            )
        elif owner == "release-readonly-prepared-resource":
            if not allow_release_readonly:
                raise PrepareModelError(
                    "release-readonly-prepared-resource is not valid in Debug configuration"
                )
            _require_fields(
                raw_binding, {"input_owner", "resource", "consumer_role"}, slot,
            )
            resource = canonical_resource_name(raw_binding["resource"])
            if resource not in known_resources:
                raise PrepareModelError(
                    f"execution_inputs.{slot} references an unknown resource"
                )
            binding = ReleaseReadonlyPreparedResourceInput(
                resource=resource,
                consumer_role=_consumer_role(raw_binding["consumer_role"]),
            )
        else:
            raise PrepareModelError(f"execution_inputs.{slot}.input_owner is unsupported")
        previous = roles.get(binding.consumer_role)
        if previous is not None:
            raise PrepareModelError(
                f"consumer role {binding.consumer_role} has multiple owners: {previous}, {slot}"
            )
        roles[binding.consumer_role] = slot
        result[slot] = binding
    return result


def inherit_execution_inputs(
    parent: Mapping[str, object] | None,
    child: Mapping[str, object] | None,
) -> dict[str, object]:
    if parent is not None and not isinstance(parent, Mapping):
        raise PrepareModelError("parent execution_inputs must be a table")
    if child is not None and not isinstance(child, Mapping):
        raise PrepareModelError("child execution_inputs must be a table")
    inherited = dict(parent or {})
    for raw_slot, binding in (child or {}).items():
        slot = canonical_resource_name(raw_slot)
        if not isinstance(binding, dict):
            raise PrepareModelError(f"execution_inputs.{slot} must be a complete table")
        inherited[slot] = dict(binding)
    return inherited


def canonical_project_relative_path(value: object) -> str:
    if not isinstance(value, str):
        raise PrepareModelError("project-relative path must be a string")
    _validate_unicode_locator(value)
    _validate_segment_path(value, absolute=False)
    return value


def _canonical_https_locator(locator: str) -> str:
    if any(character in locator for character in "\\\r\n\t"):
        raise PrepareModelError("HTTPS locator contains forbidden bytes")
    try:
        parsed = urlsplit(locator)
        port = parsed.port
    except ValueError as error:
        raise PrepareModelError("HTTPS locator authority is invalid") from error
    if parsed.scheme != "https" or parsed.username is not None \
            or parsed.password is not None or parsed.fragment or parsed.query \
            or not parsed.hostname or port is None:
        raise PrepareModelError(
            "HTTPS locator requires a host, explicit port, absolute path, and empty query"
        )
    hostname = parsed.hostname
    if not _is_ascii(hostname) or hostname != hostname.lower() \
            or len(hostname) > 253 or hostname.endswith("."):
        raise PrepareModelError("HTTPS hostname is not canonical lowercase IDNA ASCII")
    try:
        encoded_hostname = hostname.encode("idna").decode("ascii")
    except UnicodeError as error:
        raise PrepareModelError("HTTPS hostname is invalid IDNA") from error
    if encoded_hostname != hostname:
        raise PrepareModelError("HTTPS hostname is not canonical IDNA")
    try:
        ipaddress.ip_address(hostname)
    except ValueError:
        pass
    else:
        raise PrepareModelError("HTTPS locator must not use an IP literal")
    labels = hostname.split(".")
    if any(_DNS_LABEL.fullmatch(label) is None for label in labels):
        raise PrepareModelError("HTTPS hostname is invalid")
    if not 1 <= port <= 65535:
        raise PrepareModelError("HTTPS port is out of range")
    authority = parsed.netloc
    expected_authority = f"{hostname}:{port}"
    if authority != expected_authority:
        raise PrepareModelError("HTTPS authority is not canonical")
    path = parsed.path
    if not path.startswith("/") or path.startswith("//") or not path:
        raise PrepareModelError("HTTPS path must be canonical and absolute")
    if any(segment in {".", ".."} for segment in path.split("/")):
        raise PrepareModelError("HTTPS path contains a dot segment")
    index = 0
    while index < len(path):
        if path[index] != "%":
            if ord(path[index]) < 0x21 or ord(path[index]) > 0x7e:
                raise PrepareModelError("HTTPS path contains forbidden bytes")
            index += 1
            continue
        escape = _PERCENT_ESCAPE.match(path, index)
        if escape is None:
            raise PrepareModelError("HTTPS path has a non-canonical percent escape")
        decoded = int(escape.group(1), 16)
        if decoded in {ord("/"), ord("\\"), ord(".")}:
            raise PrepareModelError("HTTPS path contains an encoded separator or dot")
        if chr(decoded) in "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-._~":
            raise PrepareModelError("HTTPS path percent-encodes an unreserved byte")
        index += 3
    return f"https://{expected_authority}{path}"


def _validate_segment_path(path: str, *, absolute: bool) -> None:
    if not path or path.startswith("/") or path.endswith("/") or "//" in path \
            or "\\" in path or "\x00" in path:
        kind = "absolute file" if absolute else "project-relative"
        raise PrepareModelError(f"{kind} locator path is not canonical")
    parts = path.split("/")
    if any(part in {"", ".", ".."} for part in parts):
        raise PrepareModelError("local locator path contains an invalid segment")


def _validate_unicode_locator(value: str) -> None:
    try:
        encoded = value.encode("utf-8", errors="strict")
        if encoded.decode("utf-8", errors="strict") != value:
            raise UnicodeError
        filesystem = os.fsencode(value)
        if os.fsdecode(filesystem) != value:
            raise UnicodeError
    except UnicodeError as error:
        raise PrepareModelError("source locator is not canonical Unicode") from error
    if len(encoded) > MAX_LOCATOR_BYTES or "\x00" in value:
        raise PrepareModelError("source locator must be at most 4096 UTF-8 bytes")


def _resource_names(
    resources: Mapping[str, ResourceSpec] | Sequence[str],
) -> set[str]:
    values = resources.keys() if isinstance(resources, Mapping) else resources
    names = {canonical_resource_name(name) for name in values}
    if len(names) != len(values):
        raise PrepareModelError("resource catalog contains duplicate names")
    return names


def _consumer_role(value: object) -> str:
    if not isinstance(value, str) or _ROLE.fullmatch(value) is None:
        raise PrepareModelError("consumer_role is not canonical")
    return value


def _require_fields(value: dict[object, object], expected: set[str], slot: str) -> None:
    if set(value) != expected:
        raise PrepareModelError(f"execution_inputs.{slot} has unknown or missing fields")


def _is_ascii(value: str) -> bool:
    try:
        value.encode("ascii")
    except UnicodeEncodeError:
        return False
    return True
