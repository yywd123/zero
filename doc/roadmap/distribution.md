# 发行版、第三方兼容组件与许可证边界

本文记录Zero内核、原生服务、外部ABI兼容组件、专有应用和最终发行版之间的源码、进程、package与
许可证边界。本文是工程政策，不是法律意见；正式公开分发前仍需按实际组件、版本和司法辖区审查。

## 总体政策

状态：`CONFIRMED`

外部ABI兼容层独立于Zero内核开发，作为可选ring 3组件由发行版组合。独立仓库、独立process、公开
IPC协议和独立package可以显著降低第三方代码混入、许可证义务不清和安全责任耦合，但不能让复制、
翻译或近似改写的上游代码自动失去其原许可证要求。

推荐交付边界：

```text
zero
    kernel and native services

zero-compat-protocol
    personality/interception/service protocol, schema and conformance SDK

zero-linux-compat
    Linux x86-64 ABI server and ELF runtime

zero-windows-compat
    PE/runtime/Windows semantic server; may contain clearly marked Wine-derived code

zero-distribution
    image recipes, package manifests, policies, licenses and SBOM
```

初期可以在同一工作区开发，但package、进程协议、来源和license domain必须保持可拆分；不得依靠
共享私有结构形成事实上的单体。

## Zero Core 与兼容组件边界

状态：`CONFIRMED`

Zero原创且不依赖Wine内部实现的范围包括：

- process personality、syscall interception、native hostcall和capability sandbox。
- versioned compatibility protocol和guest memory marshalling schema。
- VFS、socket、GUI、audio、registry等Zero原生服务协议。
- ABI server supervision、prefix policy、resource account、trace和audit。

允许在独立许可证域实现的Windows兼容范围包括：

- PE loader、`ntdll`、`kernelbase`、`kernel32`及后续Win32/NT runtime行为。
- Windows object、registry、COM、USER/GDI、应用quirk和其他成熟兼容逻辑。
- 对Wine等上游组件的适配和修改。

内核与原生服务不得：

- 编译或静态链接Wine/Linux/ReactOS等兼容实现代码。
- include其私有头文件或将其内部struct固化为Zero ABI。
- 识别Wine object、Linux fd或Windows HANDLE的内部编码。
- 因某个兼容provider要求而开放绕过capability policy的特殊入口。

兼容provider只能通过公开、版本化的Zero protocol访问原生服务。协议应使用固定宽度字段、
`size/version/flags`、显式deadline/cancel和capability attachment，不复制Wine server或其他项目的
私有wire layout。协议必须允许第三方在不依赖Wine的情况下实现替代provider。

## 使用 Wine 的两条路线

状态：`CONFIRMED`

### 明确维护 Wine 衍生组件

为尽可能提高专有Windows应用兼容率，默认允许在独立用户态package中采用Wine衍生实现，并按所选
上游版本和逐文件许可证履行义务。不能只根据项目首页概括许可证；必须检查实际commit、文件头、
SPDX、附带第三方代码和本地patch。

Wine衍生package至少应：

- 保留上游版权、许可证和NOTICE。
- 记录上游仓库、commit、文件来源和本地修改。
- 明确哪些目录/文件属于Wine衍生许可证域，不能重新标记为Zero的MIT许可证。
- 分发二进制时提供准确匹配的修改源码、构建脚本和许可证要求的替换/重新构建能力。
- 不附加禁止修改、禁止逆向或其他与上游许可证冲突的限制。
- 将Zero adapter尽可能建立在公开compat protocol上，不让Zero服务include Wine私有头文件。

独立process和package用于建立清楚的组合、升级和责任边界，不是规避LGPL/GPL义务的手段。

### 独立行为兼容实现

如果某个组件要求保持与Wine代码表达完全独立，则实现人员不能通过阅读后改名、翻译、逐行重写、
复制测试或数据表来规避许可证。输入应限制为公开规范、合法黑盒行为、自己编写的probe和许可兼容的
测试。

需要较强clean-room边界时采用：

```text
行为研究
    -> 只输出输入、可观察结果、错误、状态和版本差异规范
    -> 不输出上游源码、伪代码、内部命名或可识别控制流
独立实现
    -> 仅根据行为规范和自有测试编码
```

每项功能记录specification source、behavior probe、test provenance、implementation author和reviewed
source restrictions。无法证明独立表达时停止使用该参考细节，回到公开规范重新推导。

两条路线不能在来源不清的同一文件中混合。项目应明确选择“合规维护衍生实现”或“独立行为实现”，
不能既大量参考Wine源码又声称实现不受其许可证约束。

## 发行版 Package 与镜像

状态：`CONFIRMED`

发行版按可选package聚合：

```text
zero-base
zero-init
zero-vfs
zero-gui
zero-compat-protocol
zero-linux-compat
zero-windows-compat-wine
zero-windows-graphics
zero-compat-application-profiles
```

建议镜像profile：

```text
minimal     不包含外部ABI兼容层
developer   包含Linux compatibility
desktop     包含Linux和Windows x64 compatibility
gaming      增加图形、音频和per-title profile
```

组合进同一镜像不代表所有文件改用Zero主许可证。每个package必须保留自己的许可证、source offer、
attribution和redistribution policy。最终发行版自动生成：

- package/version/upstream URL/upstream commit/license expression清单。
- 本地patch、构建脚本、source archive和binary/source hash对应关系。
- `LICENSES/`、NOTICE和机器可读SPDX SBOM。
- 无法合法再分发组件的明确外部获取或用户导入说明。

Git仓库、CI artifact或Release可以发布自有和允许再分发的兼容组件；不能因为技术上可加载就提交无
再分发权的Windows DLL、字体、codec、firmware、游戏数据或专有应用。

## 专有应用

状态：`CONFIRMED`

Zero兼容runtime由发行版提供，专有应用由用户合法取得并导入per-app prefix。仓库可以保存：

- executable/version/hash识别规则。
- runtime/DLL选择、environment、namespace和quirk配置。
- 不包含专有表达的测试步骤和结果元数据。

仓库不得保存无授权的应用二进制、系统DLL、游戏资源或测试样本。应用profile的存在不代表Zero项目
背书、授权或重新分发该应用。

## 第三方组件审查

Wine不是唯一边界。Mesa、DXVK、vkd3d、FAudio、SDL、FFmpeg、ReactOS、QEMU、字体、shader、codec和
测试数据可能使用不同或逐文件许可证。不得用“都是开源”代替组合审查，也不得把GPL、LGPL、MIT、
BSD和专有数据统一标为Zero的MIT许可证。

新增或升级第三方package时必须：

1. 固定上游版本/commit并保存来源。
2. 扫描逐文件许可证和bundled dependency。
3. 确认源码、二进制、数据和测试的分发条件。
4. 记录本地修改并验证对应源码可重建发布二进制。
5. 检查与其他链接或组合组件的许可证兼容性。
6. 更新SBOM、NOTICE、source archive和自动合规检查。

## 实现不变量

- Zero kernel不包含Wine、ReactOS或Linux用户兼容实现代码。
- 外部ABI语义默认运行在非特权ring 3 process中。
- 兼容层许可证不能改变Zero capability安全模型或原生ABI。
- 原创与衍生实现必须有清楚的文件、目录、package和provenance边界。
- 独立仓库/process/package不消除复制或衍生代码的原许可证义务。
- 专有应用和无再分发权的系统文件不进入发行版。
- 发行版必须能够回答每个文件来自哪里、以何种许可证分发、对应源码在哪里以及如何重建。
