# Experimental Native Image

Native Image is an experimental epoch 1, unpromoted production-consumed interface. Its active API is
`include/zero/experimental/native_image.h` with
`ZERO_EXPERIMENTAL_NATIVE_IMAGE_ABI_EPOCH == 1`.

Only the serialized byte format carries `Wire V1` identifiers:

- `ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_MAGIC == 0x56494e5a`
- `ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_VERSION == 1`
- `ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_HEADER_SIZE == 40`
- `ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_SEGMENT_RECORD_SIZE == 40`
- `zero_experimental_native_image_parse_wire_v1()`

The parsed policy, image, segment, status, and protection types are experimental epoch 1 API and
therefore do not use a `V1` suffix. Wire V1 retains the exact prior byte layout, numeric
protection values, field offsets, maximum segment count, and validation behavior. This
migration does not promote either the byte format or parsed API and creates no compatibility commitment.
`V1` means only byte-format version 1; it must not be used to describe Native Image API maturity,
spawn maturity, stable namespace membership or a promotion decision.

Spawn is also an unpromoted service interface. Its headers live under
`include/service/experimental/` so no stable Zero or service header reaches the Native
Image experimental area.
