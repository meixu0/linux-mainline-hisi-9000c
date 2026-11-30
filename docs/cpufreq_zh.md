[English](../README.md) | 中文

# CPU 调频（cpufreq / hw_vote）

- 日期：2026-11-30
- 平台：QHW-100（Kirin 9000C，8c12t / 12 个逻辑 CPU）
- 内核：`6.18.0-charlotte-parity+`（与板端实测一致；`patches/0001`–`0021`）

## 1. 结论

- 三个 CPU 簇的调频已可用，驱动名为 `charlotte-hv`（补丁 0017）。
- little（cpu0-3）：335–1550 MHz，13 档。
- middle（cpu4-9）：335–2180 MHz，18 档。
- big（cpu10-11）：1120–2300 MHz，11 档。
- 默认 governor 为 `schedutil`；`userspace` 可用于手动钉频。
- `scaling_cur_freq` 与硬件结果寄存器回读（`cpuinfo_cur_freq`）一致。

## 2. 为什么用 hw_vote

6.18 没有这些簇的 mainline clock provider，`clk_summary` 为空，因此不能
直接套用 `cpufreq-dt` + `clk_set_rate()`。厂商固件通过 `hw_vote` 块
（`0xff340000`）调频：向每个簇的 vote 寄存器写入目标 MHz，硬件状态机
输出频率，结果可从 result 寄存器读回。

## 3. 硬件接口

| 簇 | vote 寄存器 | result 寄存器 | top result | top 限制 |
|---|---|---|---|---|
| little | `0xff340e08` | `0xff340ee0` | `0xff340edc` | 1550 MHz |
| middle | `0xff340e18` | `0xff340ee8` | `0xff340ee4` | 2180 MHz |
| big | `0xff340e30` | `0xff340ef0` | `0xff340eec` | 2300 MHz |

编码（与厂商 `hw_vote.c` 一致）：

- 写 vote：`writel(0x8000 | (MHz & 0x7fff), base + offset)`；
- 读 result：`readl(base + offset) & 0xfffff` 即当前 MHz。

DT 中用 `vote_reg = <offset 0x7fff 0x8000>` 和
`result_reg = <offset 0xfffff 0xfffff>` 描述。

## 4. OPP 表和 DT

OPP 表放在 `/cpus` 下，均带 `opp-shared`：

- `opp_table0`：little，13 档。
- `opp_table1`：middle，18 档。
- `opp_table2`：big，11 档。

每个 CPU 节点增加：

```dts
operating-points-v2 = <&opp_table0>;
freq-vote-channel = "little-freq", "vote-src-1";
```

middle / big 分别用 `opp_table1` + `"middle-freq"`、`opp_table2` +
`"big-freq"`。

`hw-vote@ff340000` 节点只映射第一个 reg（`0xff340000`，大小 `0x1000`），
包含 `little-freq` / `middle-freq` / `big-freq` 三个 channel 和各自的
`vote-src-1`。

频点列表（MHz）：

- little：335, 418, 482, 550, 668, 770, 864, 1018, 1149, 1239, 1330,
  1400, 1550
- middle：335, 418, 470, 576, 682, 778, 869, 999, 1114, 1247, 1346,
  1431, 1620, 1757, 1880, 1959, 2050, 2180
- big：1120, 1247, 1364, 1480, 1613, 1728, 1850, 1959, 2060, 2189,
  2300

## 5. 驱动

源码：`drivers/cpufreq/charlotte-cpufreq.c`（补丁 0017），Kconfig 项
`ARM_CHARLOTTE_CPUFREQ`。

- `.init`：`dev_pm_opp_of_get_sharing_cpus()` 拿到同簇 CPU，加 OPP 表，
  `dev_pm_opp_init_cpufreq_table()`，再从 CPU 节点解析
  `freq-vote-channel` 并注册 hvdev。
- `.target_index`：`hv_set_freq()` 写 vote 寄存器。
- `.get`：读 result 寄存器，返回 kHz；失败时回退 `policy->cur`。
- flags：`CPUFREQ_NEED_INITIAL_FREQ_CHECK | CPUFREQ_IS_COOLING_DEV |
  CPUFREQ_HAVE_GOVERNOR_PER_POLICY`。
- `.online` / `.offline` 为空，避免 CPU 热插拔时重复 init。

6.18 移植注意：

- cpufreq core 在 `policy->freq_table` 存在时会自动创建
  `scaling_available_frequencies`，驱动 `.attr` 不要再注册同名文件，
  否则 policy 初始化失败（注册返回 `-19`）。
- `.exit` 返回 void。
- `dev_pm_opp_set_supported_hw()` 现在是返回 token 的接口；本驱动不使用
  `opp-supported-hw`，因此直接跳过。
- `policy_has_boost_freq` / `CPUFREQ_STICKY` 在 6.18 已移除，未使用。

## 6. 配置

defconfig 中的相关项：

```text
CONFIG_NAMESPACES=y
CONFIG_UTS_NS=y
CONFIG_TIME_NS=y
CONFIG_USER_NS=y
CONFIG_PID_NS=y
CONFIG_NET_NS=y
CONFIG_SYSVIPC=y
CONFIG_IPC_NS=y
CONFIG_CPU_FREQ=y
CONFIG_CPU_FREQ_DEFAULT_GOV_SCHEDUTIL=y
CONFIG_CPU_FREQ_GOV_PERFORMANCE=y
CONFIG_CPU_FREQ_GOV_POWERSAVE=y
CONFIG_CPU_FREQ_GOV_ONDEMAND=y
CONFIG_CPU_FREQ_GOV_CONSERVATIVE=y
CONFIG_CPU_FREQ_GOV_SCHEDUTIL=y
CONFIG_CPU_FREQ_GOV_USERSPACE=y
CONFIG_ARM_CHARLOTTE_CPUFREQ=y
```

`USER_NS` / `SYSVIPC` / `IPC_NS` 是 flatpak/docker 所需，和调频一起在
本次 defconfig 中启用。

## 7. 使用

```sh
# 查看策略和可用频点
cat /sys/devices/system/cpu/cpufreq/policy0/scaling_driver
cat /sys/devices/system/cpu/cpufreq/policy0/scaling_available_frequencies
cat /sys/devices/system/cpu/cpufreq/policy4/scaling_available_frequencies
cat /sys/devices/system/cpu/cpufreq/policy10/scaling_available_frequencies

# schedutil（默认）
cat /sys/devices/system/cpu/cpufreq/policy0/scaling_governor
cat /sys/devices/system/cpu/cpufreq/policy0/scaling_cur_freq

# userspace 钉频（需要 root）
echo userspace > /sys/devices/system/cpu/cpufreq/policy0/scaling_governor
echo 1330000 > /sys/devices/system/cpu/cpufreq/policy0/scaling_setspeed
cat /sys/devices/system/cpu/cpufreq/policy0/cpuinfo_cur_freq

# 恢复
echo schedutil > /sys/devices/system/cpu/cpufreq/policy0/scaling_governor
```

`policy4`、`policy10` 同理。`cpuinfo_cur_freq` 走 `.get`，读的是硬件
result 寄存器；`scaling_cur_freq` 是 core 记录的当前值，二者应一致。

## 8. 实测

| 簇 | policy | CPU | 钉频（MHz） | `scaling_cur` / `cpuinfo_cur` |
|---|---|---|---|---|
| little | policy0 | 0-3 | 1550 / 864 / 335 | 一致 |
| middle | policy4 | 4-9 | 2180 / 1620 / 335 | 一致 |
| big | policy10 | 10-11 | 2300 / 1850 / 1120 | 一致 |

- 默认 `schedutil` 下 `scaling_cur_freq` 会动态变化（例如 little
  482/668/864/1149 MHz）。
- 测试后已恢复 `schedutil` 和原始 min/max。
- `unshare -Ur true` 成功，说明 `USER_NS` 可用。

## 9. 参考

- 厂商 `hw_vote.c`：`platform_source/cee/drivers/hw_vote/hw_vote.c`
- 厂商 `lpcpu_cpufreq_hv.c`：
  `platform_source/cee/drivers/cpufreq/lpcpu/lpcpu_cpufreq_hv.c`
- 厂商 DTS：`hw_vote@FF340000`、`opp_table0/1/2`
- 补丁：
  `patches/0017-cpufreq-charlotte-add-hw_vote-based-cpufreq-support.patch`
- PCIe1 窗口拆分：`patches/0018-arm64-dts-charlotte-split-the-PCIe1-windows.patch`
