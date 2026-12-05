# GXDE OS 9000C 主线内核打包与发布

本方案面向已安装 GXDE OS 的 QHW-100（Kirin 9000C）。用户可以通过 APT 安装基于 Linux 6.18 的板级内核，再从 GRUB 选择启动。首版保留厂商 5.10 作为默认启动项和回退项，沿用现有 9000C 安装镜像。当前仓库的 CI 已能产出内核镜像、DTB 和模块。以下是拟议的打包和入库流程。

当前跑通的构建、启动参数和打包方式见 [已验证的构建、启动参数与打包方式](verified_config_zh.md)。

## 构建 Debian 包

1. 复用现有构建流程，固定上游源码 tag、本仓库的补丁提交和固件来源。在应用补丁后使用 `charlotte_6.18_defconfig` 配置内核。当前基线为 `v6.18.66`（6.18 LTS），补丁已按该版本移植；换到新的 6.18.y 时，从 Linux stable 仓库取对应 tag，重新核对补丁并做真机验证。 [9000C 构建指南](build_guide_ubuntu_zh.md) · [Linux 长期维护版本](https://www.kernel.org/category/releases.html)
2. 在准备好的源码树中使用 `make bindeb-pkg` 生成 arm64 的 image 和 headers 包，沿用 GXDE builder 的打包方式。首包可以由本仓库的 CI 构建。后续如果由 GXDE 的 builder 接管，可以新增独立的 `charlotte` 构建任务，继续使用同一组源码、补丁、固件和配置。发布时只选取 image 和 headers，`linux-libc-dev` 继续由发行版提供。 [GXDE 构建脚本](https://github.com/GXDE-OS/gxde-kernel-builder/blob/linux-6.6.y/build-deb.sh)
3. 首轮测试可以沿用当前内建 `amdgpu` 和嵌入固件的配置。正式发布前应核对固件来源和再分发条款，并随包保留要求的许可文件。 [固件说明](../firmware/README.md)

## 桌面使用说明

内核镜像包随附[麒麟 9000C 主线内核使用说明](gxde_9000c_kernel_guide_zh.pdf)。系统把 PDF 安装到 `/usr/share/gxde-9000c-kernel/`。用户下一次登录图形会话时，XDG 自启动程序以该用户的身份把 PDF 复制到其桌面目录。桌面已有同名文件时，程序会保留原文件。这个过程也适用于桌面目录名为「桌面」的系统。

已生成测试镜像包时，可以用以下命令加入 PDF、自启动程序和串口配置，并提高 Debian 包修订号。这个步骤保留原内核版本、模块 ABI 和 DTB。

```bash
bash packaging/package-with-desktop-guide.sh \
    linux-image-6.18.0-charlotte-gxde-test1_6.18.0-1~charlotte.test1_arm64.deb \
    '6.18.0-1~charlotte.test3' out
```

CI 的 `scripts/ci/build_kernel.sh` 现在支持 `BUILD_DEB=1` 和
`KERNEL_LOCALVERSION=-charlotte-gxde`：在同一个 job 里构建 image/headers
包，并调用上面的脚本叠加 PDF、桌面自启动、串口参数和板级 workaround，
最终 `.deb` 随 `out/` 一起上传。

以下包名供 GXDE 审核时参考，`6.18.N` 代表选定的内核版本。

| 包名                                       | 用途                                            |
| ---------------------------------------- | --------------------------------------------- |
| `linux-image-6.18.N-charlotte-gxde`      | 安装内核、匹配的模块、板级 DTB 和启动所需的文件。                   |
| `linux-headers-6.18.N-charlotte-gxde`    | 提供编译外部模块所需的头文件，按需安装。                          |
| `linux-kernel-gxde-9000c-mainline-arm64` | 依赖当前发布的 `linux-image-*`，用户安装后可以通过 APT 获取后续版本。 |

建议给内核版本使用 `-charlotte-gxde` 后缀。GXDE 已公开的 BSP 会话脚本会检查 `uname -r` 是否含有 `9000c`。如果主线内核沿用这个字样，装有 BSP GPU 兼容包的机器就可能启动依赖 5.10 驱动的会话。后续可以把该判断收紧到兼容包实际支持的 BSP 内核版本或驱动。 [GXDE 9000C GPU 兼容层说明](https://bbs.deepin.org.cn/en/post/300643)

## GRUB 与设备树

GXDE 25.5 的更新日志记录了 GRUB 对 `/boot/dtb-<kernelrelease>` 的支持。上游 `bindeb-pkg` 会把 DTB 装进 `/usr/lib/linux-image-<kernelrelease>/`。建议让 image 包把同一次构建生成的 `hisilicon/charlotte-9000c.dtb` 放到 GRUB 可读的 `/boot/dtb-<kernelrelease>`，并在卸载时清理对应版本的文件。若目标系统使用独立的 `/boot` 分区，应确保设备树实际存放在 GRUB 能访问的分区。 [GXDE 25.5 更新日志](https://www.gxde.top/news/25.5) · [Linux 6.18 打包脚本](https://github.com/torvalds/linux/blob/v6.18.66/scripts/package/builddeb)

先验证目标板上的 GRUB 会用这个路径生成启动项。启动项要使用同一版本的内核、initramfs 和 DTB。镜像包还会在 `/etc/default/grub.d/` 提供 `zz-<kernelrelease>-default.cfg`，设置 `GRUB_DISABLE_SUBMENU=true` 并用 `GRUB_TOP_LEVEL` 把厂商 5.10 固定为默认项；新内核作为顶层条目直接可选，不再依赖版本排序。

镜像包在 `/etc/default/grub.d/` 提供与内核版本对应的串口配置。只要该内核文件已安装，而且当前设备树属于 Charlotte 或正在运行厂商内核 `5.10.97-38-9000c`，GXDE 的 `update-grub` 就会给普通 Linux 菜单项补上 `console=tty0`、`console=ttyHW0,115200n8` 和 `earlycon=uart_v500,0xff894000`。配置保留已有的串口和早期控制台参数，也保留 GRUB 默认项。因为该配置通过 `GRUB_CMDLINE_LINUX_DEFAULT` 生效，所以同一套系统生成的其他普通 Linux 条目也可能带上这些参数。卸载对应的内核后，这份配置就不会再添加参数。

镜像包还会在 `/etc/default/grub.d/` 提供 `zz-<kernelrelease>-board.cfg`，在 Charlotte 设备树或厂商 5.10 内核上补充 `arm64.nopauth`、`pcie_aspm=off`、`pcie_port_pm=off`、`amdgpu.rebar=0`、`amdgpu.si_support=1` 和 `drm_kms_helper.fbdev_emulation=0`。这些是 QHW-100 上实测启动所需的板级参数；脚本只补充缺失项，不覆盖已有值。

`zz-<kernelrelease>-default.cfg` 负责默认项：优先固定当前运行或已安装的 5.10 内核，并关闭 `Advanced options` 子菜单，让所有内核条目都出现在主菜单里。这样新内核可以直接从主菜单选择，而默认启动项仍停在 5.10。没有 5.10 时回退到当前运行的非新内核；固定项对应文件不存在时自动失效，不会把 GRUB 卡在无效条目上。

GXDE 9000c 镜像默认在 `gxde-wlcom` 会话里启用 `gxde-hisi-9000c-gpu-compat` 的 hisi GPU shim。该 shim 依赖厂商 5.10 驱动，不适合主线内核。镜像包在安装时如果检测到 `gxde-wlcom`，会额外注册一个名为 `gxde-without-hisi-shim` 的 Wayland 会话：启动器直接运行 `gxde-wlcom`，并清除 `LD_PRELOAD`、`LD_LIBRARY_PATH`、`WLR_XWAYLAND` 等 shim 环境，让主线内核走正常的 DRM/amdgpu 路径。卸载镜像包时该会话会一并移除。

## 真机验收

在已经安装 GXDE OS 的 QHW-100 上用 `apt install ./<image-deb>` 安装测试包。首版入库前至少完成以下检查。

- 安装后生成对应的 initramfs 和 GRUB 条目。手动选择主线内核后，核对 `uname -r` 与实际加载的设备树。
- 检查 UFS 或 SATA 根盘、网络和 GXDE 登录。桌面测试先用移植项目已验证的 Oland 独显。
- 从 GRUB 选回厂商 5.10 并成功启动。用第二个主线包版本测试升级，确认每个条目加载与该版本匹配的 DTB。卸载测试包后检查 GRUB 菜单并重新启动厂商内核。

## 当前验证进度

- 早期的 `v6.18` 裁剪配置已在 QHW-100 上构建出 arm64 image 和 headers。板端已用 headers 编译出外部模块。
- 已在原 GXDE OS 上通过 APT 安装 `6.18.0-charlotte-gxde-test1`。安装钩子生成了配套的 initramfs，GXDE GRUB 自动生成了包含版本化 DTB 的菜单项。
- 已把 GXDE OS 25.5 fix2 ISO 的 rootfs 解包到原 swap 分区，并用 APT 把测试内核装进新系统。通过单独配置的一次性 GRUB 条目启动后，新系统进入图形登录界面。串口自动检查核对了根分区、内核包、AMDGPU、HDMI 声卡、KVM、USB 网卡枚举和 CPU 调频，返回 `status=0`。当时尚未确认 DHCP 或串口交互登录。定时重启后回到原默认的 `6.18.0-charlotte-parity+`。
- 已在原 swap 分区上的新 GXDE 25.5 fix2 系统内运行 APT，将镜像包从 `6.18.0-1~charlotte.test1` 更新到含 PDF 的 `6.18.0-1~charlotte.test2`。测试账号 `gxde-test` 登录新系统的 Wayland 桌面后，PDF 自动出现在该账号的桌面上，文件归登录用户所有，SHA-256 与审阅稿一致。投放程序也通过了中文桌面目录和保留同名文件的测试。
- 解包后的新系统原先没有 `/boot/grub/grub.cfg`。在新系统内先用 `update-grub` 初始化配置，再安装 `.deb`，APT 钩子就会更新 GRUB 菜单。`test2` 生成的条目包含配套的 DTB 和 initramfs，尚无串口参数。升级到 `6.18.0-1~charlotte.test3` 后，实测普通 6.18 条目增加了 `console=tty0 console=ttyHW0,115200n8 earlycon=uart_v500,0xff894000`。新版条目的根分区 UUID、DTB 和 initramfs 均与新系统匹配，`grub-script-check` 通过。从厂商 5.10 运行 `update-grub` 的识别分支通过了脚本测试，尚未在该内核下上板验证。
- 在原系统上曾用 `grub-reboot` 直接选择其自动生成的普通 6.18 条目。现场黑屏，SSH 未连接，板子经手动重启回到原默认内核。后来用 `grub-reboot` 一次性加载新系统自己的 GRUB 配置，让 GRUB 启动 `test3` 自动生成的默认条目。串口确认实际命令行包含预期的串口参数和新系统的根分区 UUID。CPU4 至 CPU11 报告能力冲突，最终只有 4 个逻辑处理器上线。随后内核报 `Attempted to kill init`，退出码为 `0x0000000b`。
- 第二次测试只在新系统的 GRUB 配置中加入 `arm64.nopauth`，用 `update-grub` 重新生成同一条目，再通过 `grub-reboot` 启动。串口确认 12 个逻辑处理器全部上线。随后 AMD Oland 显卡驱动在 `uvd_v3_1_sw_init` 中触发地址转换异常，内核约在启动后 5.5 秒 panic，未到达自动回退服务。`arm64.nopauth` 当时是本轮对照参数，后来随板级配置加入镜像包。
- 2026-12-05 的最终交付包 `6.18.0-1~charlotte.gxde2` 已把串口参数和板级 workaround 同时放进自动条目。重新从 ISO 解包 rootfs、安装 deb 后，通过 `grub-reboot` 一次性 chainload 到新系统自己的 GRUB 配置启动。串口确认 12 个逻辑 CPU 全部在线，无能力冲突；AMDGPU/UVD 正常初始化，无 `uvd_v3_1_sw_init` panic；系统进入图形桌面，PDF 自动出现在桌面且 SHA-256 与审阅稿一致；验证服务完成后自动重启回原系统。产物和串口日志见板端 `/home/yukarich/9000c/mainline-ci-deb/artifacts/`。
- 2026-12-05 的 gxde6 交付包基于 v6.18.66，并删除了补丁 0023。sdc3 上同一个内核换到 flakewm 会话后，之前 gxde-wlcom 会话里的轻微隔行闪消失。`gxde-wlcom` 的进程环境和 `maps` 都没有 hisi shim，`eglinfo` 报 radeonsi/Oland。由此确认内核显示路径没问题，轻微闪屏来自 gxde-wlcom 合成器。
- 入库验收还包括 5.10 回退、不同主线内核版本之间的升级、卸载后的 GRUB 清理。裁剪版构建与启动已完成。正式的 `6.18.y` 基线、CI 出包和软件源发布仍待完成。

## GXDE 软件源发布

以基于 Debian 13 的 `lizhi` 为目标发布渠道。先提交固定的源码版本、构建记录、arm64 测试包和真机验证记录，由 GXDE 维护者确认内测渠道和上传、签名方式。先让测试渠道提供版本化的 image 和 headers，确认 APT 可以解析目标包，再在 `linux-kernel-gxde` 增加独立的板级元包。每次发布新的 `6.18.y` 内核时，同步更新元包的依赖。通用 arm64 元包和 9000C ISO 继续使用各自现有的默认内核。 [GXDE 软件源说明](https://www.gxde.top/install/install) · [GXDE 内测说明](https://www.gxde.top/install/faq) · [GXDE 元包定义](https://gitee.com/GXDE-OS/linux-kernel-gxde/blob/master/debian/control)

元包发布后，用户可以在已配置对应软件源的 GXDE OS 上执行以下命令，再重启并从 GRUB 选择 6.18。

```bash
sudo apt update
sudo apt install linux-kernel-gxde-9000c-mainline-arm64
```
