#pragma once

#include <zero/abi.h>

/*
 * Kernel bootstrap 与 root 映像之间的关联值。
 *
 * 这里只剩 audit cookie —— 它是 Kernel 传给 root 的关联值，只用于对账，不建立
 * authority。root 映像的固定 prelinked 布局（入口/加载地址/保护/保留区间）**不再是
 * Kernel 输入**：Kernel 既不嵌入 root 字节，也不读 root 派生布局头。装载事实由
 * 外部描述生产者（scripts/pack-root-bundle.py + production_init.ld）拥有，Kernel 只
 * 独立校验实际 sealed source（见 doc/implementation/root-bundle-index.md）。
 */

/* 传给该映像的审计 cookie。它只用于对账，不建立 authority。 */
#define ROOT_IMAGE_AUDIT_COOKIE 0x5048494e49543031ULL
