# graphics_trace — 帧/扫描时序原始数据离线分析器与严格 A/B 门禁

仅 Python 3 标准库；**纯主机离线分析**，不访问硬件、串口、网络或外部 SDK。
工具只解析测量者提供的 `graphics_trace_v1` CSV，不生成硬件数据。
仓库内的测试全部使用**合成数据**（`source=synthetic`），不代表实板结果。

## 文件

- `graphics_trace.py`：分析器 + A/B 门禁 CLI（`analyze` / `gate`）。
- `tests/synth.py`：仅自测用的合成 trace 生成器。
- `tests/test_graphics_trace.py`：正反自测（unittest，临时文件自清）。

## 输入格式 graphics_trace_v1

UTF-8、仅 LF、文件以单个 LF 结尾。行顺序：

1. `#meta key=value` 行（必需，顺序任意，不允许重复键或未知键；键值内不含 `=`）。
2. 固定 CSV 表头（见下）。
3. 数据行。`?` 表示未知/缺失，不得用 0 伪造。空行、前后空格、CR、表头后注释均拒绝。

元数据键（全部强制显式给出）：

| 键 | 含义 |
|---|---|
| `format` | 固定 `graphics_trace_v1` |
| `run_id` | 本次运行唯一标识（门禁要求各 trace 不同），token `[A-Za-z0-9_.:-]+` |
| `side` | `A` 或 `B` |
| `seq` | 门禁内运行顺序，从 1 连续递增；门禁按 `seq` 排序并要求 `A,B,A,B,...` |
| `source` | `board` / `host_sim` / `synthetic`；`gate` 默认只接受全部为 `board` |
| `config_id`, `quality_id`, `log_config_id` | 额定配置 / 画质 / 日志配置标识，跨运行必须一致 |
| `content_sha256`, `input_sha256`, `compile_sha256`, `build_sha256`, `log_sha256` | 64 位小写 hex，跨运行必须一致 |
| `warmup_ms` | 预热时长（ms），>0；门禁要求 >=1000 |
| `time_unit` | 固定 `ms` |
| `counter_bits` | 16/32/64，累计硬件计数器位宽 |
| `cpu_hz` | CPU 频率（Hz），>0 |
| `data_sha256` | 表头及之后全部 CSV 行（LF 连接、末尾加一个 LF）的 SHA-256；不匹配即拒绝 |

可选元数据（显式声明时间语义；缺席按旧版 `dispatch_then_render` 解释）：

| 键 | 含义 |
|---|---|
| `time_semantics` | `dispatch_then_render`（默认）：`submit_done_t_ms` 是**工作分派完成**（不是显示提交），顺序 `submit_done < render_done < first_scan_done`。`render_then_submit`：CPU 先画完再显示提交，顺序 `render_done < submit_done < first_scan_done`。门禁要求全部 trace 语义一致。 |

CSV 列（共 18 列，不允许增删）：

```
epoch,frame_id,scan_index,scan_done_t_ms,
submit_done_t_ms,render_done_t_ms,first_scan_done_t_ms,
draw_us,transfer_us,cache_us,queue_us,wait_us,retire_us,
cpu_busy_cycles,valid_bytes_total,error_count,fallback_count,underrun_count
```

- `epoch, frame_id, scan_index`：非负十进制整数。`epoch` 单调不减；同一 `epoch` 内
  `frame_id` 连续递增（步长 1），`scan_index` 每帧从 1 连续递增。重启/丢帧必须开新 `epoch`。
- 时间戳单位 **ms**，最多 3 位小数（解析为精确整数微秒），非负；`scan_done_t_ms` 必填，
  其余 `submit_done_t_ms / render_done_t_ms / first_scan_done_t_ms` 可 `?`。
  同帧内这些帧级时间戳若出现在多行必须一致；`scan_done_t_ms` 同帧内严格递增且不早于上一帧末次扫描。
- 顺序约束（违反即拒绝）：
  - `dispatch_then_render`（默认，无 `time_semantics` 元数据时）：`submit_done` 为**工作分派
    完成**，`submit_done < render_done < first_scan_done`。
  - `render_then_submit`（显式元数据）：CPU 先画再显示提交，`render_done < submit_done <
    first_scan_done`。
  - 两种模式都要求 `submit_done` 和 `render_done` 均早于首扫且不晚于末次 `scan_done`。
- 独立首扫：`first_scan_done_t_ms` 必须**精确等于该帧第一条扫描行的 `scan_done_t_ms`**
  （例如首扫 10 ms 就填 10 ms）；凭空事件、偏移或与提交/渲染时间混用一律拒绝。
  该字段仍可填 `?` 表示未知（门禁缺证，不回退到 submit/render）。
- 六段耗时 `*_us`：非负整数微秒，**仅允许填在该帧最后一行扫描**（其他行填 `?`）；
  未知用 `?`。分段：`draw` 绘制、`transfer` 搬运、`cache` 缓存、`queue` 排队、
  `wait` 等待、`retire` 退役。六段均为**墙钟时间**，`wait` 可能睡眠；帧分段合计 =
  各扫描行六段之和；任一段未知则整帧分段合计未知。分段合计超过 CPU 忙时仅作提示
  （`frames_seg_over_cpu_advisory`），不是物理错误。
- 五个累计计数器：非负整数，**仅允许填在该帧最后一行扫描**，取值范围 `[0, 2^counter_bits)`；
  未知用 `?`。含义：`cpu_busy_cycles` 实际 CPU 忙周期、`valid_bytes_total` 有效字节、
  `error_count` 错误、`fallback_count` 回退、`underrun_count` 欠载。
  帧增量 = 当前帧末行值 - 同 epoch 内上一帧末行值（含预热帧基线），按 `counter_bits`
  处理一次模回绕；若回绕等价增量 >= 半个模数（即与重启不可区分），**拒绝对该 trace 计算**
  （错误 `ambiguous counter wrap/restart`），而非猜测。重启必须通过新 `epoch` 表达：
  `epoch` 切换后第一帧无区间、无计数器基线，一律不计入测量。

重复扫描：同一帧内紧跟同 `scan_index` 且整行内容（除行号）完全相同的行视为重复上报，
被排除并计数 `duplicate_scans_excluded`；重复但内容冲突或乱序扫描均拒绝。

## 口径、单位与分母

- 统计单位：**帧**（不是扫描行）。`frames_measured` 是预热排除后、同 epoch 且有完整前后
  边界的帧数；`scans_total` 是纳入帧的去重扫描行总数。
- 预热：从每个 `epoch` 首帧首扫描起算，帧区间两端都严格晚于 `warmup_ms` 才纳入测量；
  其余帧计入 `warmup_frames_excluded`。每个 `epoch` 首帧恒被排除（无区间/计数器基线）。
- `frame_interval_ms`（主指标）：同 epoch 内当前帧末次 `scan_done_t_ms` - 上一帧末次
  `scan_done_t_ms`；帧间法，不含跨 epoch 边界。
- `duration_ms_known` / `duration_seconds_known`：纳入测量的 `frame_interval_ms` 之和
  （精确微秒整数累加）。**分母 = 已测量帧 / 已知值**；未知值不按 0 计。
- `submit_to_render_ms` = `render_done - submit_done`（仅 `dispatch_then_render` 有意义）；
  `render_to_submit_ms` = `submit_done - render_done`（仅 `render_then_submit` 有意义）；
  `submit_to_first_scan_ms` = `first_scan_done - submit_done`（两模式均算）；
  `first_scan_latency_ms` = `first_scan_done - render_done`；`scan_residual_ms` =
  末次 `scan_done - first_scan_done`；`scan_interval_ms` = 帧内相邻扫描完成间隔。
- `segment_total_us` = 单帧六段之和（us）；各 `segment_*_us` 单独汇总。
  `cpu_busy_ms` = 帧 `cpu_busy_cycles` 增量 / `cpu_hz` * 1000。
- 计数器总量 = 纳入测量帧的增量之和，附 `unknown_frames`。
- 物理限制：单帧 `cpu_busy_us <= 同帧窗口（frame_interval_us）+ 1 us`（1 us 量化容差），
  超出记入 `busy_check.frames_busy_over_window`，门禁拒绝（严重不符即失败）。
  六段合计 vs CPU 忙时只做提示 `frames_seg_over_cpu_advisory`（等待可睡眠）。
- 内容覆盖：`sequence_sha256` 是去重后完整原始 `(epoch, frame_id)` 有序序列（含预热帧）
  的 SHA-256，`frames_total_unique` 是去重后总帧数；门禁要求各运行两者一致，
  防止 B 少帧/多帧仍通过。不同预热帧数会改变完整序列，故也需一致（明示不做预热数量
  差异豁免）。内容校验依据为五个资产哈希 + `data_sha256`（仅离线文件校验）。
- 分位数：已知值上的 **nearest-rank**（秩 = ceil(p/100 * n)，1 基），输出 `min/mean/max/
  p50/p95/p99` 以及 `count/known/unknown`；全未知时统计量为 `null`，不填 0。
- 所有分析输出带 `source` 与 `note`，明确区分实板 / 主机模拟 / 合成证据。

## 严格 A/B 门禁（`gate`）

默认要求全部 trace `source=board`；`--allow-non-board` 仅用于自测，不是实板证据。
任何一项不满足即 `passed=false`、退出码 1：

1. 至少 **3 对** A/B；`seq` 为连续 `1..2N`、唯一，按 `seq` 排序严格交替 `A,B,A,B...`；
   `run_id`、`data_sha256` 唯一；每对输入位置即按 `seq` 的第 i 对。
2. 等价性：`config_id / quality_id / log_config_id / content/input/compile/build/log
   sha256 / time_semantics / sequence_sha256 / frames_total_unique / counter_bits /
   cpu_hz / warmup_ms` 跨全部运行一致，否则拒绝；`time_semantics` 混用直接拒绝。
3. 每轮测量时长 >= **30 s**（`duration_us_known >= 30_000_000`），`warmup_ms >= 1000`
   且至少排除 1 帧预热；相邻同侧轮次时长偏差 >10%（或 >1 s）拒绝（波动/覆盖不一致）。
4. 缺证：每帧六段、CPU 忙时、有效字节、错误/回退/欠载任一未知 -> 该 trace 缺证，拒绝；
   当前语义下对应关键指标 P95 未知 -> 拒绝。
5. 主指标 = `frame_interval_ms.p95`；逐轮改善 `(A-B)/A*100%` 必须 >= **10%**，且**严格
   大于** 3% 最低波动阈值与各侧 A/B 主指标 P95 跨轮极差（相对最小值百分比）两者中的
   最大值（相等不算超过）。
6. 关键指标按语义取：`first_scan_latency_ms`, `scan_residual_ms`,
   `submit_to_first_scan_ms`, `cpu_busy_ms`, `segment_total_us`, 六段
   `segment_{draw,transfer,cache,queue,wait,retire}_us`，以及当前语义唯一的那一项
   （`dispatch_then_render` 用 `submit_to_render_ms`；`render_then_submit` 用
   `render_to_submit_ms`）。退化率按 **(B-A)/A*100%** 计算；A=0 且 B>0 视为有限极大
   恶化（JSON 无 `inf`/`NaN`）。单轮退化 > **3%** 仅警告；**>=2 对**出现 >3% 即
   “可重复退化”，拒绝（例如至少两对 10000→10305 即 +3.05% 必须拒绝）。
7. 物理限制：任一轮出现单帧 `cpu_busy_us > 窗口 + 1 us` 即拒绝；六段合计 > CPU 忙时
   仅提示不拒绝（等待可睡眠）。
8. `error_count` 在 A 和 B 均必须为 0；`fallback_count`、`underrun_count` 的 B 总量
   不得高于 A（否则拒绝）。`valid_bytes` 变化 >5% 记警告（检查内容/覆盖等价）。
9. 校验失败（`data_sha256` 不符、畸形行、协议时间倒置、首扫不等于首条扫描完成、
   计数器歧义回绕）直接拒绝。
10. 每轮主指标改善严格超过实测波动且通过全部门禁才 `passed=true`；结果内固定写明
    **不是最终验收，仍需单独 10 分钟混合压力测试**。

## 使用

```sh
python3 tools/graphics_trace/graphics_trace.py analyze a.csv b.csv
python3 tools/graphics_trace/graphics_trace.py gate a1.csv b1.csv a2.csv b2.csv a3.csv b3.csv
# 自测（合成数据，--allow-non-board 仅用于验证门禁逻辑）：
python3 tools/graphics_trace/graphics_trace.py gate --allow-non-board <synthetic files...>
```

退出码：`analyze` 成功 0；`gate` 通过 0、不通过 1；畸形/错误 1（stderr 输出 JSON error）；
用法错误 2。

自测命令（在含 `tools/graphics_trace/` 的目录执行；`PYTHONDONTWRITEBYTECODE=1` 防止生成
字节码缓存）：

```sh
PYTHONDONTWRITEBYTECODE=1 python3 -X utf8 -m unittest discover \
  -s tools/graphics_trace/tests -p "test_*.py" -v
```

## 证据限制

- 本工具只做离线样本判读：不采集、不验证测量者身份与设备真实性；`source=board` 仍依赖
  测量流程如实标注与外部校验。输出中所有合成自测均为 `source=synthetic`，不得当作板测。
- `first_scan_done_t_ms` 必须等于该帧第一条扫描实际完成的 `scan_done_t_ms`，不是独立
  凭空事件；缺失时保持未知并使门禁缺证，绝不回退到 `submit_done_t_ms` 或
  `render_done_t_ms`。`dispatch_then_render` 下 `submit_done_t_ms` 是工作分派完成，
  不是显示提交；`render_then_submit` 下 `submit_done_t_ms` 才是显示提交。
- 门禁不做预热帧数差异豁免：各运行需覆盖相同完整原始 `(epoch, frame_id)` 序列，
  且 `warmup_ms` 一致；不同序列/预热数会被 `sequence_sha256` 与
  `frames_total_unique` 拒绝。
- 计数器回绕与重启不可区分时一律拒绝，不推测；丢帧/重启靠测量者正确切分 `epoch`。
- 未实现浮点时间戳下超过 3 位小数、非 ms 单位、多文件流式合并或真实硬件读取。
- 通过本门禁不等于最终验收；10 分钟混合压力测试由主控/硬件侧另行负责。
