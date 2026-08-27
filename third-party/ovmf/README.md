# OVMF固件测试版本

本目录保存Zero自动测试实际使用的自建OVMF二进制及其来源凭证。固件不是Zero源码，也不适用Zero
项目许可证；每个版本保留EDK II和随附第三方组件的原许可证。

以下内容只描述尚未迁移的旧实现事实，不再是有效升级或发行政策；已确认的平行peer-version模型见`doc/roadmap/distribution.md`：

当前旧实现角色：

- `edk2-stable202502`是baseline。普通Make、Scaffold、release和production smoke默认使用该版本。
- `edk2-stable202608`是forward兼容性lane。它曾暴露Zero按固件leaf size和无关页表位制造虚假mapping
  碎片的问题；当前dirty-tree early projection候选下forward smoke已有支持性PASS观测，但相关paging/PAT closure尚未形成commit，
  运行期large-leaf split的PAT preservation仍是独立未闭合问题。该版本不自动属于release acceptance。

这不是原根目录固件的字节移动。已退役的`OVMF_CODE_4M.fd`哈希为
`3e287862a8731b5a6bb587b0e28b10e69b28554e0bb87e14e9ba8db022222ace`，其精确上游来源、构建闭包和
许可证凭证不足，因此已经删除并仅由Git历史保留，不继续作为正式测试身份。当前202502 artifact虽有较完整来源声明，但尚不能由现有receipt
bit-for-bit重建，行为回归结论不能把两者视为同一artifact，也不能把202502称为release-complete。

新增或更新版本时必须同时提交`receipt.toml`、固件artifact和许可证目录。当前旧receipt记录上游tag、commit、
直接submodule commit、构建命令、若干工具版本字符串、artifact hash、结构化许可证来源/hash和未绑定本地验证观测；`distribution`table另以机器可读方式
固定`binary-origin-unverified`、禁止`source-derived`/reproducible claim，并明确artifact license coverage和NOTICE completeness仍未闭合。这些字段不构成完整
toolchain、runtime或action identity。
`check-third-party-receipts`验证当前working tree内这些事实自洽、每个`licenses/`文件恰有一个receipt owner以及Scaffold角色绑定，但不证明文件已进入未来
Git提交，也不能代替逐文件许可证审查、上游对象复取或证明二进制只包含receipt列出的组件。正式release仍须满足KARCH-012及其source/NOTICE/SBOM闭包。

旧版本提升规则，待peer-version原子迁移时删除：

1. 新stable先进入forward lane，不覆盖baseline。
2. forward失败必须保留证据并归类为Zero缺陷、上游回归或环境问题，禁止静默回退后宣称兼容。
3. 只有定向production和integration Gate通过后才能提升为baseline。
4. 提升时同步更新`scaffold.toml`、`Makefile`、receipt和文档，并至少保留前一个baseline作为回归对照。
5. release只绑定一个明确baseline；forward结果不自动构成release证据。
