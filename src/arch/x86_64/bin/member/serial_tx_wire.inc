; Serial TX wire 布局。
;
; 同一份帧格式由两个成员各自实现：registry 成员按它写帧，com2 成员按它校验/转发。
; 定义只能有一个 —— 否则两份布局会各自漂移，而漂移的失败模式是运行期的帧被拒绝，
; 不是构建期错误。规范 owner 是 ABI 登记里的 experimental wire 身份；这里是汇编侧的唯一副本。
%define SERIAL_TX_MAGIC 0x5854535a
%define SERIAL_TX_VERSION 1
%define SERIAL_TX_OPCODE 1
%define SERIAL_TX_HEADER_SIZE 16
%define SERIAL_TX_MAGIC_OFFSET 0
%define SERIAL_TX_VERSION_OFFSET 4
%define SERIAL_TX_FLAGS_OFFSET 6
%define SERIAL_TX_PAYLOAD_LENGTH_OFFSET 8
%define SERIAL_TX_RESERVED_OFFSET 12
