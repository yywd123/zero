# Semantic手动工具环境候选

状态：`PROPOSED; MANUAL PROVISIONING ONLY, TARGETED CONTRACT REVIEW COMPLETE, PREPARE INTEGRATION DEFERRED`

本文记录Semantic Verification首个可运行环境的手动取得、验证和消费边界。首包不扩展Scaffold Prepare，不增加tool dependency catalog、自动下载、
自动materialization或现有command/profile依赖；环境能够稳定运行并积累真实证据后，再以独立`PROPOSED`候选审查是否纳入Prepare职责。

本文不修改已确认的OVMF Prepare契约，也不把手动环境描述为release、provenance、distribution或required Gate evidence。

## 初版边界

首包固定：

- 当前顶层`scaffold` launcher、host Python基线、现有Build/Image/Check/Debug profile和29项`check repository` condition保持不变。
- `./scaffold check repository`的parse、plan、test discovery和run closure不得解析、创建、修复或消费Semantic环境。
- 普通Make不得下载LLVM、创建venv或从ambient PATH选择semantic tool。
- Semantic只通过显式手动命令或后续独立Semantic profile消费operator提供的exact路径。
- 手动取得和解包只写入已忽略的`output/`或operator选择的仓库外临时目录，不创建tracked source/generated input。
- 当前只允许SHADOW/feasibility observation；required Build和Release aggregate等待canonical Semantic result及统一transaction result契约确认。

Semantic/manual tool测试在独立Gate promotion前不得进入`check-scaffold`自动发现目录，也不得由任何现有Repository condition启动Semantic tool。当前只能由显式人工测试命令
运行；repository-wide inventory/license按staged或tracked view、retired spelling按现有worktree view观察适用path。Fixture仍须
stdlib-only、network-deny和hermetic，只使用`TemporaryDirectory`、合成小archive或预置本地bytes，不读取项目真实manual tool root，不启动HTTPS worker，也不下载或
解包官方LLVM archive。真实LLVM审计同样只使用显式人工命令。

## 未稳定身份

全部Zero-owned工具schema、IR、rule、annotation和result保持单一`experimental`身份；上下文清楚时可以写`v0`，但本文默认写完整`experimental`。
未稳定期不滚动`v1/v2`、rule revision、helper protocol revision或schema revision。破坏性变化同步迁移全部生产方/消费方并删除旧output/parser/cache，
不建立双版本分派。

不同实验快照只使用以下内容身份区分：

```text
source closure identity
contract content identity
tool binary/content identity
exact action request identity
result content identity
```

外部LLVM `20.1.8`和CPython `3.11+`是真实第三方版本，不受Zero内部实验命名规则影响。未来建立stable身份时创建独立stable contract，不重命名历史
experimental snapshot。

## 手动目录

推荐但不授权为canonical owner的本地布局为：

```text
output/manual-semantic-tools/
    llvm-20.1.8/
        archive/
        tree/
        audit/
    zero-tools-experimental/
        venv/
        audit/
```

目录名只是operator convenience，不参与tool identity。Consumer必须使用显式resolved path并重新观察实际bytes；不得通过`latest`、`current` symlink、PATH或目录名
猜测identity。该root不得与`output/scaffold-workspace/prepare-v1/`共享lock、result、CAS或cleanup owner。

## Python环境

Scaffold core继续使用当前已确认host trust boundary和stdlib-only实现，不改成新的phase-zero loader，也不要求现有command切换到fixed `/usr/bin/python3`。
Semantic Python driver作为独立child process运行；手动环境当前要求operator明确选择ordinary CPython 3.11或更高版本。

首包Python package集合为空，不创建tracked `requirements.txt`，也不执行pip、index解析、`ensurepip`、editable install、sdist build或联网安装。Operator可以手动执行：

```sh
python3 -m venv --copies --without-pip output/manual-semantic-tools/zero-tools-experimental/venv
```

Venv是operator convenience，不要求不同absolute root产生byte-identical tree，也不把`pyvenv.cfg`、activation script、mtime、inode或root path纳入canonical tool identity。
Consumer不执行shell activation，只使用explicit `<venv>/bin/python`。每次manual audit和SHADOW Action Request在effect前绑定interpreter executable content、Python ABI/platform、
driver允许import的exact stdlib/extension/project module closure、cwd/stdin/fd policy及closed environment。Closed environment只允许`LANG=C`、`LC_ALL=C`、`TZ=UTC`、
`PYTHONNOUSERSITE=1`、`PYTHONDONTWRITEBYTECODE=1`和由request绑定的空临时`HOME`；必须删除`PATH`、`PYTHONPATH`、`PYTHONHOME`、`VIRTUAL_ENV`、ambient pip配置、
`LD_PRELOAD`、`LD_AUDIT`、`LD_LIBRARY_PATH`及其他未列变量。Executable和library全部由exact absolute fd/path显式选择，不依赖PATH。

Post-effect observation必须绑定实际loaded ELF interpreter/DSO及实际import module file/content集合，并与request允许闭包精确相等；import hook、cwd shadow module、user site、
新增DSO或观察窗口内bytes变化均为`ERROR`。Venv tree不能代替该执行闭包。Import closure变化只改变action/contract content identity，不推进数字版本。

第一个真实PyPI consumer出现时，wheel resource、transitive closure、offline install、license和platform tag必须另行提案；空package集合不预先授权package manager。

## LLVM环境

首个手动输入固定为LLVM 20.1.8官方Linux X64 archive：

```text
name: LLVM-20.1.8-Linux-X64.tar.xz
size: 2021269412
sha256: 1ead36b3dfcb774b57be530df42bec70ab2d239fbce9889447c7a29a4ddc1ae6
source: https://github.com/llvm/llvm-project/releases/download/llvmorg-20.1.8/LLVM-20.1.8-Linux-X64.tar.xz
```

Operator手动取得后，必须先独立验证exact size/SHA-256，再以只读bounded archive parser完成全部member inventory；在path、type、link target、member count、单文件及expanded
bytes预算确认前禁止任何filesystem extraction effect。普通`tar`成功退出不构成证据。允许解包后，extractor必须使用anchored root fd、no-follow、no-overwrite和checked
arithmetic，先创建ordinary file/dir，再在target已验证位于root内时创建link；任一竞态、unsupported member或预算超限立即停止且结果为`ERROR`。审计至少记录并检查：

- absolute path、`..`、重复normalized path、symlink/hardlink escape和unsupported member type。
- member count、单文件大小、expanded size及top-level layout。
- Clang C23 compiler、resource directory、required headers、Clang libraries和helper link所需member。
- ELF interpreter、`DT_NEEDED`、symbol-version、CPU feature及host libc/libstdc++边界。
- exact license/NOTICE member path、metadata和content identity。

Manual extractor的destination parent必须由当前euid拥有、mode精确为`0700`并由本次调用持有nonblocking exclusive `flock`；全部path component逐项no-follow。该首包明确假定同UID
进程协作遵守private parent与lock，不声称抵抗忽略advisory lock的恶意同UID mutation；若该威胁进入范围，必须先提案独立mount/user namespace或等价强制隔离，不能扩大当前
diagnostic的安全claim。Extractor先把固定archive复制到parent内anonymous `O_TMPFILE`并验证exact size/hash，再对该snapshot执行inventory与extraction；snapshot本身不称为sealed
或immutable，authority仍来自重复raw hash、member/content identity及fd metadata检查。Output先写入不可预测exclusive staging，ordinary member全部完成后从canonical root-relative
target生成symlink bytes，执行一次`syncfs`，最终以`renameat2(RENAME_NOREPLACE)`发布并fsync parent。可捕获的进程内失败在durable commit前必须清理anchored staging；无法完成
cleanup时返回包含secondary cleanup failure的`ERROR`，不得发布`PASS`。Parent fsync及binding复验完成后采用commit-wins，随后到达的signal不得回滚tree。`SIGKILL`、host crash或断电
无法运行cleanup，可能留下随机命名staging；它不构成发布结果，人工清理前必须重新建立private parent和fd-safe binding，不能只按名称递归删除。

2026-08-30已对上述固定archive执行首轮非权威只读inventory：同一`O_NOFOLLOW` ordinary-file fd两遍读取均匹配固定size/SHA-256；bounded USTAR/XZ reader未产生
filesystem member，接受10570个archive member（9747 file、780 directory、43 symlink），补全1个缺失顶层directory后candidate tree为10571项。普通文件expanded bytes为
11585544520，单文件最大314928816 bytes，archive member/tree path bytes分别为658382/658403，单一top-level为`LLVM-20.1.8-Linux-X64`；candidate
`llvm_tree_content_identity`为`f6ead99455558f75214c000920e37ac6d69bfc81088615c1b4b11f04f6eb86d6`。该结果只关闭首轮archive identity、path/type/link、member及
size budget观察，不授权extraction，也不建立最终tool member authority。

Inventory观察到`bin/clang -> bin/clang-20`、`bin/clang++ -> bin/clang`、`lib/clang/20/include/stddef.h`、`libclang-cpp.so.20.1`及`libclang.so.20.1.8`
候选；license候选仅为`include/llvm/Support/LICENSE.TXT`，content identity为
`54cbc326a78b9400065bfc5830a57fdcdaf808286d4ac35d8a9e324aa77b7241`。Safe extraction、完整required member role选择、ELF/runtime及最终license/NOTICE admission仍为
OPEN evidence；关闭前不得确认最终tool member schema，也不得把GitHub release metadata或本次diagnostic JSON当作tree closure。

Semantic stdlib suite已通过52项合成测试，其中extractor定向测试20项，覆盖archive mutation、parent/root binding和lock、destination race、symlink-component加`..`逃逸、
signal commit窗口、writeback失败及rollback fd offset。固定archive真实调用分别在1800秒和3600秒host预算耗尽，均未发布`tree`；timeout后残留staging由同一anchored cleanup
实现清除。因此真实safe extraction、tree复验及后继runtime evidence继续为`INCOMPLETE`，不能从合成测试推断PASS。

## Consumer身份

取得方式与消费身份严格分离。下载source、redirect、manual command、deadline、operator path和“首次取得/复用”只属于非权威audit，不进入Semantic Build cache
identity。`ResolvedSemanticToolchainIdentity`只绑定：

```text
Python interpreter and exact allowed/observed import closure identity
normalized LLVM tree content identity
role-indexed compiler/library/resource member identities
host runtime admission identity
license/NOTICE observation identity
execution environment policy identity
```

Project-owned driver、rule、annotation decoder和C++ helper source只在BuildTransaction建立immutable source snapshot后进入`SemanticToolRequestIdentity`。Helper binary及
自身runtime observation只进入post-build verified helper result，不能反向参与产生它的Build identity。

手动SHADOW调用必须显式传入Python/LLVM root，验证上述实际成员，并发布
`zero.manual-semantic-tool-observation.experimental`非权威record。该record拒绝unknown field，使用canonical JSON和内容identity，但不进入BuildResult、Release
aggregate、Repository Check或production artifact。它使用`static-semantic-analysis.md`附录的canonical JSON和record identity等式，字段闭集固定为：

<!-- ZERO_MANUAL_SEMANTIC_TOOL_CONTRACT_BEGIN -->

该record的`contract_content_identity`为
`SHA-256("Zero manual semantic tool contract experimental\0" || exact UTF-8/LF bytes strictly between this BEGIN marker and the matching END marker)`；marker不进入hash，
实现只编译绑定exact hash，不在运行时解析Markdown。

```text
schema, contract_content_identity, identity, authoritative,
semantic_contract_content_identity,
observer_identity, audit_action_request_identity, audit_action_result_identity,
python_interpreter_identity, python_abi_platform_identity,
allowed_import_closure_identity, observed_import_closure_identity,
python_runtime_dso_identity, observed_llvm_archive_size,
observed_llvm_archive_content_identity,
llvm_tree_content_identity, llvm_member_set_identity,
compiler_identity, resource_directory_identity, clang_library_set_identity,
host_runtime_admission_identity, license_notice_observation_identity,
execution_environment_policy_identity, completeness, reasons,
budget_observations, started_monotonic_ns, finished_monotonic_ns
```

`schema`固定为`zero.manual-semantic-tool-observation.experimental`，`authoritative`必须为`false`。`semantic_contract_content_identity`必须等于
`static-semantic-analysis.md` canonical appendix按其marker公式计算的exact contract identity，从而同时绑定canonical JSON、record/set identity、BudgetObservation及时间规则。
除下表按状态允许null外，全部identity字段为64个小写hex字符。`observer_identity`绑定执行审计的
tracked source closure；audit request/result单向绑定closed environment、cwd/stdin/fd、budget、输入archive/root fd、实际exit/cleanup及observer identity。
`observed_llvm_archive_size`为0..`2^63-1` integer或下表授权的null；observed content identity为64个小写hex字符或授权的null。`COMPLETE|INCOMPLETE`要求二者分别等于
`2021269412`及本文固定SHA-256；`ERROR`保留实际观察值。`completeness`只允许
`COMPLETE|INCOMPLETE|ERROR`；inventory、runtime或license证据未闭合只能为
`INCOMPLETE`，hash/size、path safety、schema、identity或执行协议错误为`ERROR`。`reasons`按ASCII排序且不重复，有限枚举为：

```text
archive-inventory-open
budget-evidence-open
host-runtime-open
license-evidence-open
archive-identity-mismatch
unsafe-archive-member
runtime-incompatible
schema-error
identity-error
budget-exceeded
```

Nullable/status矩阵固定为：

| 字段组 | `COMPLETE` | `INCOMPLETE` | `ERROR` |
|---|---|---|---|
| contract/semantic contract、observer、audit request | nonnull | nonnull | nonnull |
| audit result、Python interpreter/ABI、allowed import closure、execution environment policy | nonnull | nonnull | nonnull；无法建立request/result时不发布本record，由manual command自身报告pre-record `ERROR` |
| observed import/DSO closure | nonnull且等于allowed | 审计成功时nonnull；Python runtime evidence仍OPEN可null并要求`host-runtime-open` | audit/import失败可null且要求`runtime-incompatible|identity-error` |
| observed archive size/content identity | nonnull且匹配 | nonnull且匹配 | size/hash读取失败时对应字段可null；不匹配时保留observed值并要求`archive-identity-mismatch` |
| LLVM tree/member/compiler/resource/library | nonnull | inventory或budget未闭合可null并分别要求`archive-inventory-open|budget-evidence-open` | unsafe/budget/runtime失败后未建立的后继字段可null并要求对应error reason |
| host runtime admission | nonnull | 可null且要求`host-runtime-open` | 可null且要求`runtime-incompatible|identity-error` |
| license/NOTICE observation | nonnull | 可null且要求`license-evidence-open` | malformed/identity失败可null且要求`identity-error` |

`COMPLETE`要求reasons为空、allowed/observed import closure相等且audit result成功。`INCOMPLETE`只允许open reason。`ERROR`保留已取得identity并至少包含一个error reason；表中
“对应error reason”只允许`archive-identity-mismatch|unsafe-archive-member|runtime-incompatible|schema-error|identity-error|budget-exceeded`。未知字段、错误null组合或reason不匹配本身为
`schema-error`。
`budget_observations`最多256项，`reasons`最多16项；时间和budget遵循Semantic附录。

Import/runtime attachment由audit Action Result引用并允许consumer独立重算identity。Import entry字段固定为
`module_name,kind,relative_path,content_identity,owner_interpreter_identity,entry_identity`；kind为`BUILTIN|FROZEN|SOURCE|BYTECODE|EXTENSION`。Builtin/frozen的path/content为null并由
`owner_interpreter_identity`绑定其table；其他kind必须使用Python root-relative normalized path及exact file content identity。Entry identity为
`SHA-256("Zero Python import experimental\0" || canonical_json(entry without entry_identity))`，entry按`(module_name,kind,relative_path canonical null-first)`排序，最多4096项。
Allowed和observed closure都使用
`set_identity("zero.semantic.python-import-set.experimental", ordered entry identities)`；两个identity相等只在完整entry attachment逐项相等并重验content后成立。

Runtime DSO entry字段固定为
`role,soname,file_content_identity,elf_metadata_identity,loader_namespace_identity,mapping_observation_identity,file_snapshot_attachment_identity,entry_identity`；role为
`ELF_INTERPRETER|PYTHON_RUNTIME|PYTHON_EXTENSION|LLVM_RUNTIME|SYSTEM_RUNTIME`，soname为nullable 1..256 bytes ASCII，其他identity非null。Entry identity为
`SHA-256("Zero runtime DSO experimental\0" || canonical_json(entry without entry_identity))`，按`(role,soname null-first,file_content_identity)`排序，最多4096项。
`python_runtime_dso_identity = set_identity("zero.semantic.runtime-dso-set.experimental", ordered entry identities)`。

每个mapping observation attachment字段固定为
`schema,contract_content_identity,process_execution_identity,pidfd_target_identity,loader_namespace_identity,mapping_start,mapping_end,file_offset,permissions,file_snapshot_attachment_identity,
observation_action_result_identity,identity`。Address/offset为非负64-bit integer且`start < end`；permissions必须匹配`[r-][w-][x-][ps]`。Observer必须在child暂停且pidfd target
identity仍匹配时，通过该mapping对应的stable fd读取bytes，复制到只读sealed attachment并计算
`file_snapshot_attachment_identity = SHA-256("Zero mapped file snapshot experimental\0" || exact attachment bytes)`；DSO `file_content_identity`必须等于同bytes普通SHA-256。
`schema`固定为`zero.manual-runtime-mapping.experimental`，contract identity固定为本manual marker hash；Mapping identity按Semantic附录的record identity公式计算。
Resume/exit前完成全部snapshot；无法建立stable fd或映射在观察窗口变化为
`runtime-incompatible`，不能只信任`/proc` path、SONAME、loader cache或producer填写的hash。

Host runtime admission attachment字段固定为
`schema,contract_content_identity,policy_identity,expected_dso_set_identity,actual_dso_set_identity,mapping_observation_set_identity,sets_equal,audit_action_result_identity,identity`，
其中`schema=zero.manual-host-runtime-admission.experimental`，contract identity固定为本manual marker hash，sets equal为boolean且
`COMPLETE`只允许true；mapping set使用
`set_identity("zero.semantic.runtime-mapping-set.experimental", sorted mapping observation identities)`。其identity按Semantic附录的record identity公式计算，并必须等于manual
record的`host_runtime_admission_identity`。
Mapping record identity使用本manual marker计算的`contract_content_identity`，不是可由operator替换的外部值。Admission还必须验证：

```text
actual_dso_set_identity == manual record python_runtime_dso_identity
expected_dso_set_identity == audit Action Request allowed DSO set identity
mapping_observation_set_identity == set of all and only actual DSO entry mapping_observation_identity
audit_action_result_identity == manual record audit_action_result_identity
sets_equal == (expected_dso_set_identity == actual_dso_set_identity)
```

每个actual DSO entry必须恰有一个mapping observation和一个sealed file snapshot；missing、extra、duplicate、同mapping被两个entry冒充或任一cross-identity不等均为
`runtime-incompatible` `ERROR`。

LLVM tree/member identity由canonical tree manifest计算：元素字段固定为`path,kind,mode,size,content_identity,link_target`，kind为`FILE|DIRECTORY|SYMLINK`；path使用normalized
POSIX relative grammar。Directory的mode固定`0555`且size/content/link为null；file按archive任一execute bit规范化为`0555`，否则为`0444`，link为null；symlink的
mode/size/content为null且target必须为root-relative normalized path。元素按path排序且不得重复：

```text
llvm_tree_content_identity = SHA-256(
    "Zero LLVM tree experimental\0" || canonical_json(tree_entries)
)
member_identity = SHA-256(
    "Zero LLVM member experimental\0" || UTF8(role) || "\0" ||
    UTF8(path) || "\0" || canonical_json(tree_entry)
)
llvm_member_set_identity = set_identity(
    "zero.semantic.llvm-member-set.experimental", sorted(member_identities)
)
```

Role为`compiler|resource-directory|clang-library|runtime-library|license|notice`闭集，同role/path重复拒绝。Hardlink及其他member type拒绝。

Root absolute path、download URL/redirect、operator command、网络时间及首次取得/复用状态不得写入record。字段闭集变化只替换全部experimental producer/consumer和
contract content identity，不通过数字version区分实验快照。

<!-- ZERO_MANUAL_SEMANTIC_TOOL_CONTRACT_END -->

## Repository Check零影响

初版实现必须以反例证明：

- `[check.repository].checks`的29个ID、顺序、owner和claim不变。
- `./scaffold plan check repository`包含零Semantic tool node、零manual environment observation和零Prepare edge。
- manual root缺失、损坏或包含错误LLVM时，现有29项condition仍按原contract运行。
- Semantic/manual fixture不进入`check-scaffold` discovery；现有`check-scaffold`测试集合和run closure不引用manual root、网络或项目Prepare root。
- 新tracked source/test/doc与`compliance/license-inventory.toml`在同一staged index原子同步；managed/manual output继续被inventory排除。
- 不修改现有CheckResult schema、terminal、profile identity或condition verdict解释。

未来若要把Semantic schema/rule登记加入repository profile，必须作为独立Gate promotion明确接受condition集合和profile identity变化，不能塞入已有condition扩大其
claim。

## 并入Prepare的后续条件

以下条件同时满足前，manual environment不得进入Prepare范围：

1. Semantic driver/helper在手动环境中稳定运行并形成至少一个真实SHADOW consumer。
2. LLVM archive inventory、预算、runtime和license evidence关闭。
3. Python actual import/DSO closure fixture稳定。
4. Canonical Semantic action/result及统一transaction result契约确认，不需要临时双terminal。
5. Fresh-context审查证明自动取得不会影响现有Scaffold command、Repository Check、OVMF Prepare或direct Make。
6. 维护者另行确认新的Prepare kind、store、lock、manual-to-managed迁移和CI offline policy。

确认前不新增Prepare action/profile/catalog，不修改现有Scaffold launcher，不自动下载LLVM，不把手动audit冒充canonical Prepared result。
