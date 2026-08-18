# Native Image实验契约

Native Image（原生映像）是实验API纪元1、尚未建立稳定分叉但已被生产路径使用的接口。有效API位于
`include/zero/experimental/native_image.h`，其唯一API身份owner（规范所有者）是
`ZERO_EXPERIMENTAL_NATIVE_IMAGE_ABI_EPOCH == 1`。

只有序列化字节格式使用`Wire V1`（线格式版本1）标识；它是独立于API纪元的格式身份：

- `ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_MAGIC == 0x56494e5a`
- `ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_VERSION == 1`
- `ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_HEADER_SIZE == 40`
- `ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_SEGMENT_RECORD_SIZE == 40`
- `ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_MAX_SEGMENTS == 8`
- `ZERO_EXPERIMENTAL_NATIVE_IMAGE_WIRE_V1_PROT_R/RW/RX == 1/3/5`
- `zero_experimental_native_image_parse_wire_v1()`

解析策略、映像、段、状态和保护类型属于实验API纪元1，因此不带`V1`后缀。解析器必须把Wire V1保护值显式映射到API保护枚举，并分别
检查Wire V1段数上限和目标API容器容量，不能依赖两组数值相等。Wire V1保留精确字节布局、保护数值、字段偏移、最大段数和校验行为。
该格式身份和API身份均未建立稳定分叉，也不产生兼容承诺。`V1`只表示字节格式版本1，不能用于表示Native Image API、Spawn接口、稳定
命名空间成员资格或稳定分叉决定。
