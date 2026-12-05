# amdgpu 与 Oland 显示

- 平台：QHW-100（Kirin 9000C）+ PCIe1 上的 AMD Oland `[1002:6611]`
- 内核：主线 6.18 + `patches/0001`–`0021`
- 状态：amdgpu 接管显卡，DVI-I 输出可用；GNOME Wayland、X11 GNOME 和
  Weston 均已验证

PCIe1 的 FF-A 放行、BAR0 relocation 和 56 MiB 窗口见
[pcie1_ffa_bar_zh.md](pcie1_ffa_bar_zh.md)；启动期 fbcon / pin 问题见
[scanout_bo_pin_zh.md](scanout_bo_pin_zh.md)。

## 1. 当前状态

| 项目 | 结果 |
|---|---|
| 驱动绑定 | `Kernel driver in use: amdgpu` |
| Radeon 模块 | 不存在（`# CONFIG_DRM_RADEON is not set`，`modprobe radeon` 失败） |
| DRM 节点 | `/dev/dri/card0`、`renderD128` |
| 连接器 | `card0-DVI-I-1`：`connected`、`dpms=On` |
| 显示模式 | 3840x2160@30（合成器）；4K↔1080p 切换正常 |
| 渲染 | radeonsi，GL 4.6 / GLES 3.2 |
| Wayland | `es2gears_wayland` 4K 约 36–55 FPS（随负载变化） |
| 固件 | 无 `Direct firmware load failed`；UVD 固件加载成功 |
| 稳定性 | 无 SError、无 panic、无 GPU reset；`pin failed` / `ttm_bo` 告警为 0 |
| HDMI 音频 | `snd_hda_intel` 绑定 `0000:01:00.1`，`/proc/asound/cards` 可见 |

## 2. 内核配置

```text
CONFIG_DRM_AMDGPU=y
CONFIG_DRM_AMDGPU_SI=y
CONFIG_DRM_AMDGPU_CIK=y
CONFIG_DRM_AMDGPU_USERPTR=y
# CONFIG_DRM_RADEON is not set
# CONFIG_DRM_AMD_DC is not set
CONFIG_EXTRA_FIRMWARE_DIR="firmware"
```

- 不生成 `radeon.ko`。`amdgpu` 在 `CONFIG_DRM_RADEON` 未启用时默认接管
  SI/CIK，因此启动行不再需要 `radeon.si_support=0`；显式写
  `amdgpu.si_support=1` 也可以，但不是必需。
- Oland 属于 SI，使用 legacy DCE 显示路径，所以关闭 `CONFIG_DRM_AMD_DC`。
- amdgpu 是内建驱动，在挂载 rootfs 前 probe，不能依赖 rootfs 的
  `/lib/firmware`；`CONFIG_EXTRA_FIRMWARE` 必须包含目标卡的全部
  `amdgpu/<codename>_*.bin`。

## 3. 板级补丁

| 补丁 | 作用 |
|---|---|
| `0010` | 打开 Bus Master，刷新 SI VRAM aperture |
| `0011` | 报告 56 MiB 可见窗口，GTT 使用 write-combined |
| `0012` | 用户态 VRAM BO 在 mmap/fault 时迁移到 GTT，消除 EL0 SError |
| `0013` | 补上 SI PASID TLB flush |
| `0014` | reset magic / UVD 消息使用 I/O 访问器 |
| `0015` | modeset 后恢复 DCE vblank/pageflip 中断，修复 4K↔1080p 切换 |
| `0016` | legacy set_base 只 unpin 自己 pin 过的旧 FB |
| `0019` | 汇总最终 VRAM/GART/CSB/ring 修复 |
| `0020` | 修正 PCIe1 inbound iATU 窗口和 BAR0 relocation |

## 4. 56 MiB 窗口与 GTT

板子给 PCIe1 的低 4 GiB 窗口只有 56 MiB（`0x3800000`），BAR0 在总线侧
重定位到 `0x90000000`，CPU 通过 `0xea200000` 访问。CPU 可见范围因此
远小于显卡自身的 VRAM：

- GPU 访问 VRAM 不受该窗口限制；
- CPU 侧 mmap/fault 把用户 BO 放到 GTT（系统内存），避免直接映射高处
  VRAM；
- scanout/fbdev BO 仍在 VRAM，用户态 BO 走 GTT。

窗口大小、`aper_base` 和 `visible_vram_size` 是按本板 Oland 调好的，
不是通用值。

### 4.1 用户态 BO 反复迁移的根治方向

`0012` 的 mmap/fault 迁移是 workaround，不是终点。只要同一个 BO 既被
CPU 写、又被 scanout 使用，就可能出现 VRAM→GTT→VRAM 的往返：任务栏
时钟每秒更新一次 tips label，就会让 `gxde-wlcom` 每秒 mmap 一次
2 MiB BO，串口表现为 `amdgpu_gem_bo_move_to_gtt_locked` 每秒一次，
同时伴随 PCIe AER correctable 错误和画面闪烁。要根治，目标是让 CPU
访问的 BO **永久留在 GTT**，不再被 promote 回 VRAM。可选方案：

1. **sticky GTT placement**：对 charlotte（`[1002:6611]`）上非 pinned、
   带 CPU 访问需求的 BO，在 `amdgpu_gem_object_create` /
   `amdgpu_bo_validate` 阶段强制 `AMDGPU_GEM_DOMAIN_GTT`，并在后续
   validate 中禁止加回 `AMDGPU_GEM_DOMAIN_VRAM`。scanout/fbdev 的
   pinned BO 仍单独留在 VRAM。这是最小改动，但如果该 BO 同时被
   scanout 使用，仍会被 pin 回 VRAM。
2. **允许 GTT scanout**：在 `amdgpu_display_supported_domains()` /
   framebuffer 初始化里对 charlotte 增加 `AMDGPU_GEM_DOMAIN_GTT`，
   让 compositor 的 shm BO 可以直接从 GTT 扫描输出。需要实测 SI/DCE
   6.0 的 GPUVM/GTT scanout 是否稳定；如果可用，这是最干净的根本
   方案，代价是 scanout 走系统内存带宽。
3. **GTT staging + GPU blit**：scanout BO 继续放 VRAM；CPU 只写持久的
   GTT staging buffer，再由 GPU blit 到 VRAM scanout buffer。这样 CPU
   永远不 mmap VRAM BO，兼容性最好，但需要在合成器
   （`gxde-wlcom`/wlroots）或 amdgpu 里增加一条 copy 路径。

优先顺序建议：先做 1 的 sticky GTT placement，再做 2 的 GTT scanout
可行性验证；如果 SI/DCE 6.0 不能稳定从 GTT scanout，就用 3 的
GTT staging + GPU blit。三条路线的目标一致：CPU 访问的 BO **永久留在
GTT**，不再被搬回 VRAM。这样 2 MiB 的 dock buffer 不会每秒 VRAM↔GTT
往返，任务栏 1 秒刷新也不会再引起闪屏。

### 4.2 B3：VRAM scanout shadow 实测状态

目标：不改合成器，在内核里给大尺寸 FB 维护一份 VRAM shadow，DCE 只扫
shadow；每次 page flip 前把客户端 BO 拷到 shadow，避免显示引擎在
大面积像素更新时直接扫描正在被写的客户端 BO。

当前实现（`debtest` 测试树，`6.18.0-charlotte-gxde-test1`）：

- `amdgpu_framebuffer` 增加 `shadow_bo`，在 FB 创建时为
  `width >= 640 && height >= 480` 的 FB 分配一份同尺寸的 VRAM BO。
- shadow 用 `amdgpu_bo_create_kernel()` 创建，**不放 visible VRAM**，
  避免占用 56 MiB CPU 可见窗口；DCE 直接按物理地址扫描。
- `amdgpu_display_crtc_page_flip_target()` 在 flip work 里等待客户端
  BO 的写 fence，然后 `amdgpu_copy_buffer()` 把客户端 BO 拷到 shadow，
  成功后把 `work->base` 改成 shadow 的 GPU 地址。
- `dce_v6_0_crtc_do_set_base()` 不再在初始 modeset 时使用 shadow，
  先按原路径直接扫客户端 BO，避免 modeset 阶段持锁等待拷贝。
- flip 拷贝 fence 等待加了 50 ms 超时；超时则保留客户端 BO 地址，
  不把 flip 卡死。

#### 测试记录

| 版本 | 关键改动 | 结果 |
|---|---|---|
| test13 | shadow 在 kernel VM，modeset 时 raw copy | 有信号但全黑；`gxde-wlcom` 活着，DVI enabled |
| test15 | shadow 改为 CPU 可见（visible VRAM），modeset 仍拷贝 | 第一次 page flip 卡在 `amdgpu_bo_reserve(new_abo)`；`gxde-wlcom` 主线程睡眠在 `amdgpu_display_crtc_page_flip_target+0x114` |
| test17 | shadow 改回不可见 VRAM；modeset 不用 shadow；flip 拷贝加超时 | page flip 恢复，画面能出，但大面积移动仍闪；运行一段时间后黑屏 |

test17 启动日志：

```text
[drm] charlotte scanout shadow 1680x1050 size=7520256 tiling=0x680644 gpu=0xf43e800000 visible=0x3800000
[drm] charlotte page flip #1 fb=... shadow=... base=0xf43f000000
[drm] charlotte scanout shadow 1680x1050 size=7520256 tiling=0x680644 gpu=0xf43d800000 visible=0x3800000
[drm] charlotte page flip #2 fb=... shadow=... base=0xf400800000
...
[drm] charlotte page flip #5 fb=... shadow=... base=0xf43f000000
```

`base=` 是进入 flip work 之前的客户端 BO 地址；拷贝成功后 worker 会把
`work->base` 改成 shadow 地址，但当前日志没有打印最终值。

test15 的锁等待栈：

```text
gxde-wlcom 主线程
  wchan: amdgpu_display_crtc_page_flip_target
  amdgpu_display_crtc_page_flip_target+0x114  (ww_mutex_lock_interruptible)
  drm_mode_page_flip_ioctl
  ...
```

结论：visible VRAM 只有 56 MiB，给每个 1680x1050 FB（约 7.5 MiB）再分配
一份 CPU 可见 shadow，会把 visible aperture 挤满，触发 TTM 迁移/锁争用，
把第一次 flip 卡在 BO reservation 上。shadow 必须放不可见 VRAM。

#### 仍未解释的现象

1. **大面积移动仍闪。** 需要确认 flip 最终是否真的扫到 shadow：
   当前只打印了 `work->base` 的初始值（客户端 BO），没有打印拷贝成功
   后的最终地址，也没有打印拷贝返回值。
2. **运行一段时间后黑屏。** 内核日志里没有 amdgpu timeout/reset、
   没有 `gxde-wlcom` coredump，最后的 kernel 消息只有 PCIe AER；
   可能方向：
   - flip 在若干帧后停止（`pflip_status` 卡住 / flip IRQ 丢失）；
   - shadow 拷贝与 DCE 扫描同一块 shadow 发生竞争（需要确认是否
     每个 FB 独立 shadow、flip 是否在 vblank 生效）；
   - 显示带宽/underrun（Oland 为 64-bit DDR3，拷贝 7.5 MiB/帧
     会额外占用带宽）。
3. 现有计数日志只打 `#1..#5` 和每 300 次，桌面静止时约 1 帧/秒，
   不能据此判断“flip 停了”。需要改成每秒/每 60 次打印一次汇总。

#### 下一步诊断

1. 在 `amdgpu_display_shadow_copy()` 里打印：`src`、`dst`、`size`、
   `amdgpu_copy_buffer()` 返回值、拷贝 fence 结果。
2. 在 flip work 拷贝完成后打印 `work->base` 的最终值，确认是否等于
   shadow 地址。
3. 加一个 5 秒周期的 delayed work，读 CRTC0 的
   `GRPH_PRIMARY_SURFACE_ADDRESS(_HIGH)`，同时打印累计 flip 数；
   黑屏时看 DCE 实际扫的是哪个地址、flip 是否还在增加。
4. 若 flip 停止，检查 `dce_v6_0_page_flip()` 后的 vblank/pageflip IRQ、
   `pflip_status` 和 `amdgpu_display_handle_vblank()`。
5. 若 flip 正常但画面仍闪，考虑：
   - shadow 按 vblank 双缓冲（两个 shadow 交替，避免拷贝覆盖正在扫的
     shadow）；
   - 只在 vblank 前后提交拷贝；
   - 降低 shadow 拷贝频率（仅在大面积 damage 时拷）。

### 4.3 追踪优先：先确认 BO 生命周期，再决定改哪条路径

4.2 的 shadow 实验证明“拷贝到 shadow 并让 DCE 扫 shadow”在硬件上能跑通
（test18：`dt=1347us`，`flip final base=0xf43e800000`），但拖动仍闪、
长时间后黑屏。继续加整帧拷贝缺少依据，因此下一版测试内核**只加追踪，
不改放置和翻页行为**，用原版 GXDE 桌面采集静止和拖窗两组数据。

追踪内容（全部只读，日志前缀 `CHARLOTTE-TRACE`）：

- `create`：1.5–2.5 MiB BO 的唯一 `id`、`size`、`flags`、domain、
  `type`、进程名。
- `move`：同一个 `id` 的实际迁移结果，`from`/`to` mem_type、
  旧/新起始地址、`evict`、进程名。
- `fb`：framebuffer BO 的 `id`、尺寸、flags。
- `flip`：每次 page flip 的新/旧 BO `id`（只在 id 变化时打印）。
- `set_base`：初始 modeset 扫描的 BO `id`、地址、mem_type。
- `status`：每 5 秒打印累计 flip 数和 CRTC0 的
  `GRPH_PRIMARY_SURFACE_ADDRESS(_HIGH)`。

采集方法：原版 GXDE 启动后先静止约 60 秒，再连续拖动窗口约 30 秒。
静止段和拖动段用 `status` 的 flip 速率和时间戳区分。

判据：

1. **同一个 2 MiB BO 反复 VRAM↔GTT，且从未出现在 `flip`/`set_base`
   里**：优先改 GTT 放置策略。首次 CPU 映射并成功迁移后，后续普通
   GPU 提交继续优先 GTT；或从创建标志识别 CPU BO，创建时就放 GTT。
   匹配条件必须带 board/GPU 和创建标志，不能只用 `size == 2 MiB`。
2. **每秒都出现新的 2 MiB `id`**：改创建路径，在
   `amdgpu_gem_object_create`/`amdgpu_bo_create` 阶段按标志决定
   GTT 放置。
3. **CPU 写的 BO 同时出现在 `flip`/`set_base`**：才做驱动内双缓冲：
   CPU 写 GTT，GPU 把已提交画面拷到 CPU 不可见的 VRAM scanout buffer；
   等生产者写完、GPU 拷贝完成再翻页；硬件确认翻页完成后才复用旧
   scanout buffer；首次 modeset 要有有效画面，拷贝超时保留上一帧并按
   DRM 语义处理 pending flip。
4. **2 MiB BO 从未参与显示，且它停止迁移后拖窗仍闪**：转查 DCE 翻页
   时序（vblank/pageflip IRQ、`pflip_status`、`GRPH_UPDATE`），不要再
   扩大 GTT 策略或加整帧拷贝。

验收（同一套原版 GXDE）：

- 桌面静止时不再周期性闪烁；
- 连续拖窗时不闪；
- 持续运行后没有黑屏。

目前仓库里还没有通过这三项真机验证的纯内核修复。

### 4.4 第一轮追踪结果（trace1，只读）

测试条件：原版 GXDE，trace1 内核（只加 `CHARLOTTE-TRACE` 日志，
无放置/翻页改动），先静止约 60 秒，再连续拖窗约 30 秒。

统计（journal 中 1771 条 `CHARLOTTE-TRACE`）：

| 阶段 | flip | 2 MiB create | 2 MiB move |
|---|---|---|---|
| 静止（约 1230–1340 s） | 每 10 秒 6–9 次 | 每 10 秒 1–2 个 | 0 |
| 拖窗（约 1350–1382 s） | 32 秒 1616 次（60 fps） | 52 个 | 9 次 |

关键事实：

- 显示翻页始终在 **7.5 MiB FB** 之间切换（`id=53` / `id=73`，
  `size=7520256`），`set_base` 也是这两个；
- **2 MiB BO 从未出现在 `flip` 或 `set_base` 里**；
- 静止时 2 MiB BO **没有反复迁移**（没有 move），只有少量新建；
- 拖窗时 2 MiB BO 是**不断新建**（`Renderer`/`gfxtest`/`firefox-bin`），
  并各迁移一次 VRAM→GTT，不是同一个 BO 来回搬；
- 拖窗时 flip 稳定在 60 fps，说明 pageflip IRQ 通路是通的。

结论：不是“同一个 2 MiB BO 反复迁移且不显示”，也不是“2 MiB BO
参与显示”。按 4.3 的判据，接下来应同时看两件事：

1. **创建路径**：拖窗时新建的 2 MiB CPU BO 能否在创建时就放 GTT，
   避免每次 VRAM 分配 + VRAM→GTT 迁移；
2. **DCE 翻页时序**：拖窗时 60 fps flip 仍闪，需要核对
   - page flip 是否带 `DRM_MODE_PAGE_FLIP_ASYNC`（异步翻页会撕裂）；
   - flip 时客户端 BO 的写 fence 是否还没完成；
   - `GRPH_PRIMARY_SURFACE_ADDRESS` 写入后是否在 vblank 正确 latch；
   - pageflip 完成中断是否按预期到达，以及中断时回读的扫描地址。

已知 trace1 的一个探针缺陷：`status` 只读了 CRTC0，而活动的 DVI-I
输出在 **CRTC1**，所以日志里 `grph=0`。trace3 已改为遍历所有 CRTC，
并增加 `flip flags`、fence 等待、寄存器回读和 pageflip IRQ 探针。

### 4.5 trace3：翻页时序核对结果 + 创建路径实验

trace3 在第一轮追踪上增加了只读探针：flip flags/async、flip 时 fence
是否未完成、`GRPH_PRIMARY_SURFACE_ADDRESS` 写入后回读、pageflip 完成
中断回读、遍历所有 CRTC 的扫描地址。

拖窗段结果：

```text
flip ... flags=0x1 async=0
pageflip_reg n=1 prog=0xf43f000000 rb=000000f43f000000
pageflip_reg n=2 prog=0xf43e800000 rb=000000f43e800000
pflip_irq n=1 grph=000000f43f000000
pflip_irq n=2 grph=000000f43e800000
status flips=1960 crtc1=000000f43f000000
```

结论：

- 翻页是**同步**的（`async=0`），不是 async tearing；
- 写入后回读与写入值一致，地址在 vblank 正常 latch；
- pageflip 完成中断按预期到达，中断里回读的地址也正确；
- CRTC1 始终在两个 7.5 MiB VRAM FB（id 53/73）之间切换；
- 1966 次 flip 中只有 5 次 flip 时 fence 尚未完成。

因此“地址没 latch、IRQ 没来、async 撕裂、fence 没等”都已排除。
另外，**trace4（基线 + 追踪，无 shadow）持续运行 10 分钟没有黑屏**；
之前的黑屏是 shadow 版本（test17）特有的。

剩下的闪烁按追踪结果转到创建路径。拖窗时新建的 2 MiB BO 具有：

- `dom=0x6 pref=0x4`（允许 GTT，VRAM 优先）
- `flags` 里**没有** `AMDGPU_GEM_CREATE_NO_CPU_ACCESS`
- 首次 mmap 后由 sticky GTT 补丁从 VRAM 搬到 GTT

而扫描输出的 7.5 MiB FB 带 `NO_CPU_ACCESS`，不会被搬走。placement1
实验只改创建路径：

- 仅 `1002:6611`；
- 仅 `ttm_bo_type_device`；
- 仅“没有 `NO_CPU_ACCESS` 且允许 GTT”的用户 BO；
- 创建时直接把 `initial_domain` 设为 GTT，避免先分配 VRAM 再搬一次；
- 带 `NO_CPU_ACCESS` 的 scanout BO 继续留 VRAM。

第一版 placement（placement2 实测）条件写窄了：应用请求的是
`initial_domain=VRAM`（0x4），`dom=0x6` 是 `amdgpu_bo_create` 事后
把 GTT 加进 `allowed_domains` 的结果，所以
`(initial_domain & AMDGPU_GEM_DOMAIN_GTT)` 不成立。串口追踪仍看到
`dom=0x6 pref=0x4` 和 `move ... from=2 to=1`，即这一版**没有真正
改变放置**，拖窗仍闪属于基线行为。

placement3 改为只用创建标志判断：

```c
if (adev->pdev->vendor == 0x1002 && adev->pdev->device == 0x6611 &&
    type == ttm_bo_type_device &&
    !(flags & AMDGPU_GEM_CREATE_NO_CPU_ACCESS))
        initial_domain = AMDGPU_GEM_DOMAIN_GTT;
```

带 `NO_CPU_ACCESS` 的 scanout FB 不受影响，仍留 VRAM。

如果 placement3 后拖窗仍闪，说明 2 MiB BO 的首次迁移不是主因，下一步
应查 DCE 显示带宽/underrun（而不是继续扩大 GTT 或加整帧拷贝）。

### 4.6 placement3 实测：首次迁移消失后仍闪 → 查 CRTC1 欠载

placement3 用 `NO_CPU_ACCESS` 作为唯一创建判据，实测结果：

```text
create id=27 flags=0x208 dom=0x2 pref=0x2     # 2 MiB 用户 BO 直接 GTT
create id=29 flags=0x208 dom=0x2 pref=0x2
CHARLOTTE-TRACE move 数量 = 0                  # 没有 VRAM->GTT 迁移
mmap/fault: moving VRAM BO to GTT 数量 = 0
create id=60 flags=0x20a dom=0x6 pref=0x4     # NO_CPU_ACCESS 仍 VRAM
set_base id=53 size=7520256 addr=0xf43f000000 mem=2  # scanout FB 仍 VRAM
flip crtc=1 new_id=53/73 flags=0x1 async=0
```

即三项核对全部通过：

1. 目标 BO 创建时落在 GTT；
2. 首次映射的 VRAM→GTT 迁移消失；
3. CRTC1 的显示 FB 仍在 VRAM。

但拖窗**仍然闪**。因此首次迁移不是主因。按判据不再扩大 GTT 或加整帧
拷贝，转到 CRTC1 显示取数欠载。

trace5 增加每 500 ms（flip 计数变化时；否则每 2 s）的采样，读取：

- `GRPH_PRIMARY_SURFACE_ADDRESS(_HIGH)`、`GRPH_UPDATE`
- `DCP_LB_DATA_GAP_BETWEEN_CHUNK`（显示水位/线缓冲 gap）
- `DCP_DEBUG`、`DCP_DEBUG2`
- `LB_DEBUG`、`LB_DEBUG2`
- `DC_MVP_LB_CONTROL`
- 当前 `mclk` / `sclk`（`amdgpu_dpm_get_mclk/sclk`）

DCE 6.0 头文件里没有公开的“欠载”位定义，`LB_DEBUG` / `DCP_DEBUG`
是不透明的 32 位寄存器，因此先记录原始值和配置/时钟，和拖窗闪烁时段
对齐。如果某个值随闪烁出现，或 MCLK 在负载下掉档，再做固定显存性能档
（`power_dpm_force_performance_level=high`）的对照，判断是否与低频/
频率切换有关。

如果欠载探针也没有相关性，下一步应比较 gxde-wlcom 与 GNOME 在 DRM
使用上的差异（FB tiling/format、partial damage、cursor plane），而不是
继续在 BO 放置或整帧拷贝上试。

### 4.7 四组对照实验与 trace7 元数据

placement3 已经确认首次迁移消失，但拖窗仍闪；trace5 采样里
MCLK/SCLK 全程最高档，`gap`/`mvp` 不变，能读到的 `dbg`/`lb` 为 0。
但 500 ms 采样对 60 Hz 太粗，而且 DCE 6.0 的 debug 寄存器没有公开的
欠载位定义，连续为零不能排除瞬时欠载。

下一轮用同一个持续重绘的程序做四组对照：

| 组 | 状态 | 主要判读 |
|---|---|---|
| 1 | 窗口约 2/3 输出，固定位置，整窗持续重绘 | 若闪，窗口移动不是必要条件 |
| 2 | 拖动同一窗口，程序继续整窗重绘，窗口保持完全可见 | 若只有这组闪，优先查旧/新位置重绘和两个后台缓冲区的复用 |
| 3 | 全屏 + `KYWC_SCENE_OUTPUT_DISABLE_SCANOUT=true`（仍走合成） | 与第 4 组对比，分离“全屏”与“direct scanout” |
| 4 | 全屏默认（若触发 direct scanout） | 若始终走合成，记为“未取得直接扫描对照” |

执行要点：

- 第 1/2 组用静态高对比背景，手机 120/240 fps 拍，区分“旧位置条带/
  隔帧旧内容”和“整屏瞬黑”；
- 第 3 组要确认环境变量进了运行中的 `gxde-wlcom`
  （`/proc/<pid>/environ`），每个会话先记录窗口态的 FB 对，再切全屏；
- 全屏出现新 FB 只说明提交对象变了，要结合 `fb` 的 size/format/
  modifier/tiling/pitch 和合成器的 `Direct scan-out enabled` 日志确认
  是否真的换了输出路径；
- KMS 在两个 FB 之间翻页不能证明合成器渲染目标的 buffer age；若第 1 组
  稳定、第 2 组只在新旧位置边缘闪，再用“强制整屏重绘后症状是否消失”
  验证 damage/缓冲复用假设。

trace7 增加只读元数据：

- FB 创建与 `set_base`/flip 日志带 `format`、`modifier`、驱动内部
  `tiling_flags`、`pitch`、`offset`；
- 欠载采样对每个 debug 寄存器连续读两次，日志写成 `dbg=a/b`，并给
  `clear=1` 标记，先确认读取是否会清掉状态位；
- 若确认无清读，再做 10 ms 高频采样，并按位累计“曾经置位”和
  “发生变化”的掩码，而不是只记录 min/max。

目前状态：2 MiB 首次迁移试验已结束（placement3 迁移计数为 0），
DPM 锁高频优先级后置；四组板端结果待测。若四组显示只有“移动/
旧新位置重绘”才闪，问题更偏合成器 damage/缓冲复用；若“合成路径闪、
确认 direct scanout 不闪”，再查合成引入的输出布局/显存流量。

## 5. 常见 GCN 卡与固件

`CONFIG_EXTRA_FIRMWARE` 已内嵌 253 个文件（约 17 MiB），覆盖：

| 代 | 代号 |
|---|---|
| GCN 1.0 (SI) | `tahiti`、`pitcairn`、`verde`、`hainan`、`oland` |
| GCN 2.0 (CIK) | `bonaire`、`hawaii`、`kaveri`、`kabini`、`mullins` |
| GCN 3.0 (VI) | `tonga`、`fiji`、`topaz`、`carrizo`、`stoney` |
| GCN 4.0 (Polaris) | `polaris10`、`polaris11`、`polaris12` |
| GCN 5.0 (Vega) | `vega10`、`vega12`、`vega20` |

固件按 ASIC 代号加载：`amdgpu/<codename>_*.bin`。换卡时应把该卡的全部
`<codename>_*.bin` 加入 `CONFIG_EXTRA_FIRMWARE`，并让
`scripts/ci/fetch_firmware.sh` 能取到同一组文件。内嵌固件只解决
firmware load，不解决下面这些板级问题。

### 其他 GCN 卡的边界

- **窗口/BAR**：56 MiB 窗口、`0x90000000` BAR0 relocation、GTT 策略和
  Oland 的 `[1002:6611]` quirk 都是本板专用的。换卡要重新确认 BAR0
  大小、256 MiB 对齐、ROM/寄存器窗口和 inbound iATU。
- **显示路径**：`CONFIG_DRM_AMD_DC` 当前关闭。Polaris/Vega 等通常需要
  重新启用 DC（可能还要 `AMD_DC_FP`）才能正常显示；SI/CIK 可以继续走
  legacy DCE。
- **供电/链路**：PCIe1 是 Gen3 x1；大功耗卡、外接供电和链路训练需要
  单独验证。厂商 `power_misc` 打开的 PMIC 轨（`pcieSwitch` LDO16、
  `pcie2sata` LDO41）在 6.18 里尚未实现。
- **固件版本**：构建主机的 `linux-firmware` 必须包含配置列出的所有
  文件，否则构建会在 `firmware/` 阶段失败。

## 6. 已知问题

- 测试启动项关闭 DRM fbdev
  （`drm_kms_helper.fbdev_emulation=0`），因为 4K fbcon BO 无法在
  56 MiB 窗口内连续 pin。合成器仍是 4K，启动时没有显示控制台，
  串口控制台可用。
- GDM greeter 的 PAM 环境会注入板级 SoC 显示兼容库，与 dGPU 的
  EGL/GBM 冲突；去掉该注入后 greeter 以 Wayland 启动，用户会话不受
  影响。
- Weston 开 vsync 时在该 legacy 非 atomic 路径上只有半刷新率；
  `vblank_mode=0` 可解除限制。
- GPU DPM 正常：`low` = 300/300 MHz，`high` = 825/1000 MHz，`auto`
  随负载升降；`amdgpu_pm_info` 的值以 10 kHz 为单位。
- `ttm_bo_release` 的零计数告警在近期的 Wayland/Xwayland 测试中未
  复现，保留为 X11/DDX 观察项。

## 7. 验证

```sh
readlink -f /sys/bus/pci/devices/0000:01:00.0/driver   # .../drivers/amdgpu
ls /dev/dri
cat /sys/class/drm/card0-DVI-I-1/status                # connected
modprobe radeon                                        # should fail: not found
dmesg | grep -iE 'amdgpu|firmware|SError' | tail -30
env XDG_RUNTIME_DIR=/run/user/1000 WAYLAND_DISPLAY=wayland-0 \
    es2gears_wayland
```

## 8. 参考

- [`mariobalanica/arm-pcie-gpu-patches`](https://github.com/mariobalanica/arm-pcie-gpu-patches)：
  arm64 外接 GPU 的 MMIO Device 映射、对齐和 GTT WC 参考
- `linux-firmware`：`amdgpu/<codename>_*.bin`
- 上游 `drivers/gpu/drm/amd/amdgpu/`（SI/DCE 6.0 路径）
