# 小米 MIX 4（odin / SM8350）主线 Linux 适配进度

> 更新时间：2026-12-22
> 目标：**Ubuntu Desktop ARM64（GNOME/Wayland + Mesa freedreno，带屏幕与触摸）**
> 约束：仅授权格式化/写入 208GB `win` 分区（`/dev/block/sda35`）；不触碰 bootloader/其他分区；修改 `boot_a`/`dtbo_a` 前先备份并保持 TWRP 可恢复；不将序列号、厂商固件/私有镜像提交到公开仓库。

---

## 1. 总体状态一览

| 阶段 | 内容 | 状态 | 说明 |
|---|---|---|---|
| 0 | Windows-on-ARM 成果归档 | ✅ 已完成 | 已保存封存，旧 `woa-odin` / `unixnu-odin` 仅作只读参考 |
| 1 | 主线 Linux 内核真机启动 | ✅ 已真机验证 | 7.3.10 内核通过 `fastboot boot` 启动成功；8 CPU、8GB RAM、UFS 读写、日志分区、USB CDC-ACM 交互 shell 正常 |
| 2 | 显示栈（MDSS / DPU / DSI / 面板） | ✅ 已真机验证 | 面板点亮、fbdev 文本与 8 个测试图案全部正常显示（用户实测确认），无花屏；GNOME Wayland 桌面显示正常 |
| 3 | GPU（Adreno 660 / freedreno） | ✅ 已真机验证 | GMU v3.1.8 加载、`3d00000.gpu` 绑定、`/dev/dri/card0` + `renderD128` 正常；GNOME Shell 使用 Mesa freedreno（`libgallium-26.0.8`）渲染桌面 |
| 4 | 触控（FocalTech FTM5，SPI SE11） | ✅ 已真机验证 | 主线 SPI 驱动 `odin-fts-spi.c` 已识别 `chip id 36 40`、`fw ver 44 00`，注册 `/dev/input/event0`（Odin FTS SPI Touchscreen，MT-B）；用户实测**触摸正常**，GNOME 桌面可正常操作；空闲时 SPI 中断计数稳定无多余轮询 |
| 5 | Ubuntu Desktop ARM64 rootfs | ✅ 已部署并在真机启动 | Ubuntu 26.04.1 LTS rootfs 已写入 `/dev/block/sda35`（204G ext4）；经 `fastboot boot out/odin-ubuntu-boot.img` 启动到 GDM 自动登录 + GNOME Wayland 桌面（用户确认「正常桌面」），串口 root shell 可用 |
| 6 | 持久化启动 | ⏳ 待后续 | 目前仍为 `fastboot boot` RAM 启动；尚未写 `boot_a`/`dtbo_a`（TWRP 仍在 `boot_a` 可恢复） |
| 7 | 静默启动与日志收敛 | ✅ 已完成 | `local-bd-address` 修复 BT；去掉 systemd debug cmdline；`/etc/sysctl.d/99-odin-console-quiet.conf`（`kernel.printk=3 4 1 7`）与 journald volatile 配置；touch9 启动日志约 97KB，systemd `running`、`failed=0` |
| 8 | 蓝牙 WCN6855（UART18 / `hci_qca`） | ✅ 已真机验证 | touch8/9：`hci0` UP RUNNING，`BD Address 02:4F:44:49:4E:01`，`Name 'odin'`；`bluetoothctl show` Powered yes/PowerState on；QCA 固件/NVM 加载完成 |
| 9 | WiFi WCN6855（PCIe0 / `ath11k_pci`） | ✅ 已真机验证 | 根因：stock/HSP c3 AMSS 在 `wmi init` 后 firmware mem-dump `0x16005`/RDDM 崩溃。修复：Surface Duo 2 c5 AMSS（`wlanfw.mbn`，`WLAN.HSP.1.1.c5-00013`）+ 对应 `m3.bin` + Windows `bdwlan.elf` 生成 7 项 `board-2.bin`（`qmi-chip-id=1`）。touch9 冷启动自动加载 `chip_id 0x1`，`wlp1s0` managed、NM 管理、扫描 39 AP，无 RDDM/AER |
| 10 | ADSP/LPASS 音频、扬声器与麦克风 | ✅ 已真机验证（touch17/18） | ADSP + LPASS v9.2 TX/RX macro + SoundWire WCD938x + 双 CS35L41；扬声器播放用户实测有声无破音，CS35L41 IRQ 计数 0；AMIC1→ADC1→`TX SWR_INPUT4`（`SWR_MIC4`）→TX DEC0→MultiMedia3 采集正常；PipeWire 采集 S24_LE 满幅噪声已在 touch18 限制为 S16_LE 修复 |
| 11 | 电量/充电与 UCSI/Type-C | ✅ 已适配（touch10–15） | `qcom-battmgr-bat/usb/wls` 与 `ucsi-source-psy-pmic_glink.ucsi.01` 节点正常；`fsa4480` Type-C mux 适配，USB CDC-ACM 串口保持可用 |
| 12 | WiFi 最终固件同步 | ✅ 已完成 | live sda35、离线 rootfs 与 initramfs 均与 `out/wifi-final/` 哈希一致，旧 uncompressed `amss.bin`/`m3.bin` 已清理 |

---

## 2. 已完成的重要里程碑

### 2.1 WoA 阶段封存
- Windows-on-ARM（Snapdragon 888 / Adreno 660 GPU、触控、显示等）相关成果与驱动已归档保存，转向主线 Linux 适配。
- 旧仓库作为只读参考资料，不再修改。

### 2.2 主线 Linux 首次真机启动（已达成）
- 内核：**Linux 7.3.10**（自建，ARM64，LLVM/clang 交叉构建；macOS 主机需 `out/host-include` 等兼容修补）。
- 方案：Union-symbol 合成 DTB + `fastboot boot out/odin-bringup-boot.img`（RAM 启动，不写分区）。
- 真机验证结果：
  - 8 核 CPU 正常启动，8GB RAM 正常识别；
  - UFS 分区枚举正常，`logfs`（`/dev/sda13`）可读写，bring-up 日志可回传；
  - simple-framebuffer / fbcon 可显示早期日志（当前显示 bring-up 中暂时禁用 simple-framebuffer 让位给 MSM DRM）；
  - USB CDC-ACM（`/dev/ttyGS0`）交互 shell 正常；
  - 启动日志见 `out/logs/kernel-bringup-first.log`、`out/logs/usb-serial-*.log`。

### 2.3 显示栈点亮与花屏修复（已达成，run3 真机验证）

- **面板驱动**：`drivers/gpu/drm/panel/panel-xiaomi-k8.c` + `panel-xiaomi-k8-cmds.h`（102 条初始化命令，由 vendor DTB 生成），1080x2400 60Hz DSC command mode，三路供电、reset GPIO24、DCS 亮度。
- **设备树与配置**：`&mdss`/`&mdss_dsi0`/`&mdss_dsi0_phy`/panel/endpoint/TE 引脚；`refgen` 等显示依赖已转 built-in（`CONFIG_REGULATOR_QCOM_REFGEN=y` 等）；ABL DTBO 覆盖根节点 compatible 的问题通过 `ubwc_config.c` / `qcom_pd_mapper.c` 兼容 `qcom,lahaina` 解决。
- **run2（首次点亮，fbcon 有花屏）**：
  - 屏幕点亮、能显示 dmesg，但「一排文字一排花屏，甚至半排文字就花屏」；
  - `dmesg-full.log` 无 frame timeout / DSI error，fb 内存写入正常，定位为显示管线配置问题；
  - 寄存器 dump 发现三处与厂商行为不一致：
    1. `dce_0_0_enc ENC_DF_CTRL(0x0)=0x257c0001` → DSC `initial_lines=1`，厂商 SM8350 DSC1.2 公式对 1080x12 应为 **2**；
    2. `DSC_RC_MAX_QP_0=0x00b52504` → rc0=4，厂商 quirk `sde_dsc_rc_range_max_qp_nt[0]=8` 应为 **8**；
    3. plane-0 被误拆成 `sspp_8` 540+540 parallel multirect（`MULTIRECT_OPMODE=3`），非厂商行为；原因是 cmd mode vtotal 大 blanking 使 plane clock 460.47MHz 略超 460MHz 上限（仅 0.1% 超限），主线严格比较导致拆 rect / `-E2BIG`。
- **run3 修复（已编译、真机验证通过）**：
  1. `dpu_encoder.c`：按厂商 `_dce_dsc_initial_line_calc` 重写 `dpu_encoder_dsc_initial_line_calc()`（本面板得 `initial_lines=2`），并加 `pr_info_once` 打印 DSC 参数；
  2. `dpu_plane.c`：新增 `_dpu_plane_clk_exceeds_max()`，允许 1% 容差（`plane_clk > max_clk + max_clk/100`），`dpu_plane_atomic_check_pipe()` 与 `dpu_plane_split()` 统一使用，避免 1080x2400 被误拆 540+540 或被 `-E2BIG` 拒绝；
  3. `dsi_host.c` `dsi_populate_dsc_params()`：对 1.1 / bpc10 / bpp8 / 1080x12 slice 设置 `rc_range_params[0].range_max_qp = 8`；
  4. `panel-xiaomi-k8.c`：`enable` 增加 DSC 参数与 PPS 前 16 字节打印（保留 PPS 在 0x11/0x29 前发送的顺序）；
  5. 新增 `scripts/fbpattern.c`（aarch64 静态 syscall 助手，编译至 `out/initramfs-bringup/bin/fbpattern`，9504 B）与 run3 版 `init`：ttyGS0 输出、测试图案期间静默 printk 控制台、8 个图案（white/red/green/blue/vstripe8/hslice12/checker16/quad，每张约 4s，单次全帧 write 触发 damage→atomic commit，写后回读校验），最后清屏显示 dmesg 文本，不再自动重启。
- **run3 真机结果（日志：`out/logs/run3/`、`out/logs/usb-serial-run3.log`）**：
  - 用户实测：**8 个测试图案与最后文本均正常显示，无花屏**；
  - `fb-pattern.log`：`initial-fb: nonzero_rgb=0 colored=0 content_rows=0`；全部 8 个图案 `written=10444800 mismatches=0`；
  - `dmesg-full.log`：`[drm:dpu_encoder_prep_dsc:2110] enc35 dsc: num_dsc=1 mode=0x0 pic=1080x2400 slice=1080x12 count=1 chunk=1080 bpp=8 bpc=10 initial_lines=2`；`panel-xiaomi-k8 ... enable: dsc 1080x12 slice_count=1 bpc=10 bpp=8 chunk=1080 xmit=512 dec=796 linebuf=11 rc_max_qp0=8`；`pps 11 00 00 ab 30 80 09 60 04 38 00 0c 04 38 04 38`；`PPS + sleep-out + display-on succeeded`；无新 error/timeout；
  - `drm-kms.log` 寄存器确认：
    - `dce_0_0_enc 0x0 = 0x257c0002`（`ENC_DF_CTRL`，initial_lines=2，对应 run2 的 `0x257c0001`）；
    - `dce_0_0_enc 0x84 = 0x00b52508`（`DSC_RC_MAX_QP_0`，rc0=8，对应 run2 的 `0x00b52504`）；
    - `plane[43]: plane-0`：`sspp[0]=sspp_8`、`multirect_mode[0]=none`、`multirect_index[0]=solo`、`src[0]=1080x2400+0+0`，已无 `sspp[1]` / parallel multirect；
  - 已知非阻塞项：启动早期仍有 `DSI PLL(0) lock failed, status=0x00000000` 与 `clk.c` WARN（0.64s / 4.84s，随后 `dsi_phy_driver_probe`、MDSS/DSI/panel 正常 probe 并点亮）；`DSI_HS_TIMER_CTRL(0xb8)`/STREAM1 与 tearcheck 参数尚未对齐厂商，后续可清理。

### 2.4 GPT 修复、`sda35` 与 Ubuntu 26.04.1 部署（已完成）

- 事故与恢复：一次写分区表后原厂 GPT 丢失旧 `win` 表项，仅剩 32 分区（part 33 为 0 字节 userdata 占位）。已备份原厂 GPT 至 `.cache/sda_gpt_stock_backup.bin`；新增 `scripts/patch_gpt_sda35.py` 直接补丁主/备 GPT entry 35（其余表项保持不变并重算 CRC），写入后内核与 TWRP 均识别 `/dev/block/sda35` → `/dev/block/by-name/win`，大小 `223443136512` 字节（208.1GiB）。
- 格式化：`mke2fs -t ext4 -L ubuntu -U 11854901-43b6-4d46-9f05-43cb005af7a9 /dev/block/sda35`，204G 可 rw 挂载。
- rootfs 定制（`scripts/prepare_ubuntu_rootfs.py`，host 目录 `/Volumes/ubuntu-cs/rootfs`）：
  - 默认用户 `odin`（1000:1000，密码 `odin`，组含 sudo/video/render/input/audio/plugdev 等）；
  - GDM 自动登录（`/etc/gdm3/custom.conf`：`AutomaticLoginEnable=true` / `AutomaticLogin=odin` / `WaylandEnable=true`）；
  - `serial-getty@ttyGS0` root 自动登录 drop-in、`/etc/fstab` UUID 匹配、`/etc/hostname`、`/etc/machine-id`；
  - 清理 `/boot` 旧内核；屏蔽 cloud-init / snapd；创建 `/var/log/journal` 与 `/home/odin/.config/gnome-initial-setup-done`；
  - 部署 `a660_gmu.bin`、`a660_sqe.fw`、`a660_zap.mbn`、`st_fts_k8.ftb` 到 `/lib/firmware/qcom/`。
- 打包部署：`scripts/pack_ubuntu_rootfs.py` 按 `unsquashfs -lln` 还原 uid/gid/mode（setuid/sticky/setgid）、8 个 `/dev` 字符设备、symlink、hardlink，输出 GNU tar + gzip 流；经 `adb shell -T 'tar -xzf - -C /tmp/win && sync'` 解压成功：`files=134619 dirs=16553 symlinks=28757 devs=8 bytes=6013101738`，`TAR_EXTRACT_OK`；设备校验 `/etc/os-release` 为 Ubuntu 26.04.1 LTS、`/sbin/init -> ../lib/systemd/systemd`、`passwd`/`su`/`sudo` 保持 setuid、`/etc/shadow 0:42 0640`、`/home/odin 1000:1000`、`/dev/console` char 5,1，卸载 clean。
- Ubuntu 启动 initramfs（`out/initramfs-bringup/init`，旧 run3 版备份为 `init.run3-bringup`）：
  - 挂 devtmpfs/proc/sys，写 `/mnt/logfs/ubuntu-initramfs.log` 进度；
  - 等待 `/dev/sda35`（最长 20s）→ `mount -t ext4 -o rw,noatime,errors=remount-ro /dev/sda35 /newroot` → 校验 `/newroot/sbin/init` → umount logfs → `mount --move /dev /proc /sys` → `switch_root /newroot /sbin/init`；失败时在 ttyGS0 提供调试 shell。
  - 打包为 `out/initramfs-bringup.cpio.gz`，重编 `Image` + `sm8350-xiaomi-odin.dtb` → `make_abl_dtb.py` → `pack_odin_boot.py --output out/odin-ubuntu-boot.img`（21,270,528 字节）。
- **真机启动结果（`fastboot boot out/odin-ubuntu-boot.img`）**：
  - initramfs 日志确认 `/dev/sda35` 大小 436412376 扇区、ext4 rw 挂载；serial-getty 自动 root 登录 `Ubuntu 26.04.1 LTS odin ttyGS0`；
  - `gdm3`、`graphical.target`、`systemd-logind` 均 active，`systemctl --failed` 0 failed；`/dev/dri/card0`、`renderD128`、`/dev/input/event0`（gpio-keys）存在；Wayland 会话 `odin`（`tty2`）active；
  - 进程 `gdm-wayland-session`、`gnome-shell --mode=ubuntu`、ding 扩展正常；GNOME 日志 `Created gbm renderer for '/dev/dri/card0'`、`GPU /dev/dri/card0 selected primary from builtin panel presence`，gnome-shell 打开 card0/renderD128 并映射 `libgallium-26.0.8-1ubuntu0.3.so`；GPU 日志 `Loaded GMU firmware v3.1.8`、`bound 3d00000.gpu (ops a3xx_ops)`；
  - 用户实测确认屏幕显示 **「正常桌面」**；
  - 串口调试工具：`scripts/serial_cmd.py`（通过 `/dev/cu.usbmodem*` 发送命令并抓取标记输出，自动剥离 ANSI OSC 3008 序列）；
  - 运行时完整日志已由串口备份到 logfs（`ubuntu1-journal.log`、`ubuntu1-dmesg.log`、`ubuntu1-encoder-status.txt`、`ubuntu1-devices.txt`、`ubuntu1-interrupts.txt`，位于 `/dev/sda13`）；
  - 已知非阻塞日志：启动早期 10 次 `arm-smmu 15000000.iommu Unhandled context fault`（SID 0x820/0xc20，一次性）；启动期 1 次 `[dpu error]enc35 frame done timeout`；`xdg-document-portal` fuse init failed（未启用 `/dev/fuse`）；`gkr-pam couldn't unlock login keyring`；`systemd-modules-load` 找不到 `i2c_dev`；`sync_state() pending due to remoteproc/gmu`；Ubuntu 时间显示 2026-07-27（RTC 未同步）。

### 2.5 音频与麦克风（touch10–touch18）

- **架构与驱动**：ADSP remoteproc + LPASS v9.2（`txmacro` 兼容 `qcom,sm8450-lpass-tx-macro`）+ SoundWire（`swr1`/`swr2`）+ WCD938x（`qcom,wcd9380-codec`，`qcom,tx-port-mapping = <2 2 3 4>`）+ 双 CS35L41（I2C 0x40/0x42，TERT_MI2S_RX 播放）；DTS 音频节点与 UCM2 `MIX4-HiFi.conf` 完成。
- **扬声器/UCM2**：UCM2 新增 `SectionVerb`（`RCV/SPK PCM Source=ASP`、`TERT_MI2S_RX Audio Mixer MultiMedia1=1`）与 `Speaker` 设备（数字 697 / 模拟 8 安全默认，`PlaybackPCM hw:0,0`）。用户实测扬声器播放有声、无破音；PipeWire sink `内置音频 Speaker playback`；`pw-play /tmp/soft.wav` 返回 0，播放期间两个功放 runtime active。
- **CS35L41 IRQ 修复**：`speaker-amp@40` IRQ 为 GPIO31 下降沿、`speaker-amp@42` 为 GPIO116 下降沿；`cs35l41.c` 将 OTP_BOOT_DONE 设为 `IRQ_HANDLED`，将低/高电平触发转为下降/上升沿，并屏蔽 B2 bit16（`CS35L41_IRQ1_MASK1 = DEFAULT | BIT(16)`）。touch17/18 实测空闲及播放期间 `/proc/interrupts` 中 147/148 `Edge cs35l41` 计数均为 0，无 `nobody cared`/中断风暴。
- **麦克风采集链路**：WCD938x AMIC1 → ADC1 → ADC1_MIXER → txmacro `TX SWR_INPUT4`（LPASS v9.2 `SWR_MIC4`，对应 stock `SWRM_TX2_CH1`）→ `TX SMIC MUX0=SWR_MIC4` → `TX DEC0 MUX=SWR_MIC` → `TX_AIF1_CAP Mixer DEC0=1` → `TX_CODEC_DMA_TX_3`（MultiMedia3，`hw:0,2`）。`TX0 MODE=ADC_NORMAL`、`ADC1 Volume=12`（+18 dB）；DEC1/SMIC MUX1 不可用，DEC0 正常。touch18 DTS 清理 ADC 路由为 `ADC1..4 → TX SWR_INPUT4/5/8/9`（与 stock ChMap 一致）。
- **UCM2 Mic**：`SectionDevice."Mic"` 启用上述控件，`CapturePCM hw:0,2`、`CaptureChannels 1`；移除了 `CaptureMixerElem "ADC1"`，避免 WirePlumber 将 ADC1 模拟增益推到最大 +30 dB（现保持 UCM 的 12 / +18 dB；PipeWire source 音量由软件控制）。UCM 文件位于 `out/rootfs-overlay/usr/share/alsa/ucm2/Qualcomm/sm8250/MIX4-HiFi.conf`、离线 rootfs 与 live rootfs 三处一致。
- **采集验证**：直连 `arecord -D hw:0,2 -c1 -r48000 -f S16_LE` 与 `-M`（MMAP）正常，rms ~80–100、真实底噪；PipeWire source `内置音频 Main microphone` 正常。播放 1 kHz 测试音（`pw-play`）同时用 `pw-record` 采集，录得峰值准确在 1000 Hz（band1000=21.5 vs 底噪 ~2），证实 ADC/TX 采样时钟/音高正确；扬声器到麦克风耦合较弱但可清晰检测。
- **PipeWire S24_LE 满幅噪声根因与修复**：PipeWire 默认选择 `S24_LE` + `MMAP_INTERLEAVED`；q6asm 采集在 `bits_per_sample=24` 下实际返回“16 位样本左对齐到 32 位字”（`s16 << 16`，低 16 位为 0），被 PipeWire 当 24 位解释后放大约 256 倍并削波成满幅噪声（原始样本低字节全 0）。touch18 修改 `sound/soc/qcom/qdsp6/q6asm-dai.c`：将 `q6asm_dai_hardware_capture` 与 `Q6ASM_FEDAI_DRIVER` 的 capture 格式限制为 `S16_LE`（playback 保持 S16/S24 不变）。touch18 实测 PipeWire 采集协商为 `S16_LE` + `MMAP_INTERLEAVED`，2 秒/96000 帧输出 min -260 max 253、rms 77、0 削波；端到端 1 kHz 回采测试 144000 帧 min -409 max 358，无 SWR underflow/audio 错误，`pw-play` rc=0、`pw-record` rc=1（仅 `-n` 计数结束行为，文件完整干净）。

---

## 3. 显示栈后续待办（非阻塞）
- 移除/收敛调试用 `pr_info_once` 与 `dev_info` PPS 打印，必要时保留必要的错误日志。
- 对齐厂商 `DSI_HS_TIMER_CTRL=0x3FD08`、STREAM1 同 STREAM0、tearcheck 参数（`sync_cfg_height=0xFFF0`、`INTF_TEAR_WR_PTR_IRQ=1`、`hw_vsync_mode=0`+`connect_external_te(true)`），确认 VSYNC/TE 中断与帧节奏正常。
- 核对 PPS 全 128 字节与厂商 `sde_dsc_create_pps_buf_cmd` 逐字节一致性；后续接入 DRM/KMS 多缓冲、Wayland、freedreno 时做回归。
- 背光反向映射（`bl-inverted-dbv`）在桌面环境进一步确认亮度范围。

---

## 4. GPU（Adreno 660 / freedreno）进度

- 内核：`CONFIG_DRM_MSM=y` 已含 Adreno A6xx 驱动；设备树 `&gpu` 已 `status = "okay"`，`pil_gpu_mem`（0x8e71a000，0x2000）已保留。
- 固件已放入 bring-up initramfs：
  - `out/initramfs-bringup/lib/firmware/qcom/a660_gmu.bin`
  - `out/initramfs-bringup/lib/firmware/qcom/a660_sqe.fw`
  - `out/initramfs-bringup/lib/firmware/qcom/a660_zap.mbn`（设备相关签名版本）
- 最新 run3 日志：`Loaded GMU firmware v3.1.8`、`bound 3d00000.gpu (ops a3xx_ops)`、DRM master 初始化成功。
- 后续：Ubuntu rootfs 部署 GPU 固件到 `/lib/firmware/qcom/`；在 GNOME/Wayland 与 Mesa freedreno 下验证 EGL/GLES 与渲染；必要时查 `dmesg | grep -i adreno`、freedreno 固件加载。

---

## 5. 触摸（FocalTech FTM5，SPI SE11）进度

- 已完成调研与方案梳理（参考 WoA `odintouch` 与 UniXNU `FtsProtocol`/`OdinTouchPipeline`）：
  - 总线：`spi@a8c000`（QUPv3 SE11，GENI SPI，FIFO 模式，7MHz，SPI mode 0）；
  - 引脚/中断：SPI gpio48/49/50/51（function qup11，gpio48-50 pull-down，gpio51 pull-up）；reset GPIO22（低 10ms → 高 30ms）；IRQ GPIO23（低有效，轮询时用 GPIO 读取）；
  - 供电：`avdd` 来自 `touch_avddsource_vreg`（fixed regulator，GPIO132 高有效）；`vdd` 来自 `pm8350c_l2`（PM8350C LDO2 / RPMH `ldoc2`，1.8V）；
  - 固件：`st_fts_k8.ftb`（124,072 B，header 校验签名 `0xAA55AA55`、target `0x36 0x40`）；当前 WoA/主线直接使用芯片内已有固件通信（不烧写 FTB）。
- 主线驱动已编写（`drivers/input/touchscreen/odin-fts-spi.c`，`CONFIG_TOUCHSCREEN_ODIN_FTS_SPI=y`）：
  - SPI 帧：写 HW reg `0xFA + BE32 addr + data`；读 HW reg `0xFB + BE32 addr`（同 spi_message 两个 transfer 保持 CS）+ `len+1` 接收（丢弃首 dummy）；FIFO 读 `0x87` + `len+1`；
  - 初始化顺序（对齐 WoA 真机验证流程）：上电 vdd/avdd → reset 脉冲 → `wait_controller_ready` → `spi4_mode_set`（GPIO_DIR/PULLUP/CFG3/CFG0/ICR 5 个寄存器）→ `read_chip_id`（期望 `0x36 0x40`，3 次重试）→ 读 FW_VER → `scan_mode_set(ACTIVE, ENABLE_SENSING)`；
  - 事件：每 8ms 轮询（IRQ 低有效或仍有手指按下时才读 FIFO，其余仅读 GPIO），`0x10/0x20/0x30` 事件按高 nibble 兼容 0x13/0x23/0x33，解码超分坐标 10800x24000 → 1080x2400，过滤 finger/leave，Linux MT protocol B（`ABS_MT_POSITION_X/Y` 0..1079/0..2399、BTN_TOUCH、最多 10 点）；
  - 单批最多 4 个事件（最大读 25 字节），确保始终走 GENI FIFO 路径（避免触发 SE DMA）；
  - 初始化失败不阻塞 probe，轮询线程每 500ms 自动重试；连续 10 次 SPI 错误后自动重新初始化。
- DTS 已添加（`sm8350-xiaomi-odin.dts`）：`touch_avddsource_vreg`、`touch_avdd_default`、`touch_gpio_default`、`qup_spi11_touch_default`、`&spi11` + `touchscreen@0`（`compatible = "xiaomi,odin-fts-spi"`、7MHz、reset/irq gpios、vdd/avdd supplies）。
- 配置：`scripts/odin-bringup.config` 与 `.config` 增加 `CONFIG_SPI_QCOM_GENI=y`、`CONFIG_TOUCHSCREEN_ODIN_FTS_SPI=y`（此前 GENI SPI 为 `m`，而系统无模块加载）。
- 状态：**真机验证通过**（2026-12-21，镜像 `out/odin-ubuntu-touch1-boot.img`）。
  - 启动日志（`out/logs/touch1-runtime.log`、`out/logs/touch1-dmesg.txt`）：
    - `input: Odin FTS SPI Touchscreen as /devices/platform/soc@0/ac0000.geniqup/a8c000.spi/spi_master/spi1/spi1.0/input/input0`
    - `odin-fts-spi spi1.0: controller ready: 0`
    - `odin-fts-spi spi1.0: chip id 36 40`
    - `odin-fts-spi spi1.0: fw ver 44 00 (ret=0)`
    - `odin-fts-spi spi1.0: probed (vdd=1800000 uV, avdd=3000000 uV)`
  - `/proc/bus/input/devices`：`Bus=001c Vendor=2717 Product=0001`，`N: Name="Odin FTS SPI Touchscreen"`，`H: Handlers=event0`（未被 gpio-keys 占用；gpio-keys 为 event1）；`PROP=2`（INPUT_PROP_DIRECT），`EV=b`，`KEY=400 ...`（BTN_TOUCH），`ABS=260800000000003`（ABS_MT_POSITION_X/Y 等）。
  - 用户实测：**触摸正常**（GNOME 桌面指针/点击可正常操作）。
  - 稳定性检查：空闲时 `a8c000.spi` 中断计数保持不变（无手指时仅每 8ms 读 GPIO，不发起 SPI 传输）；触摸后驱动无 FIFO/SPI 错误日志，手势结束后恢复空闲。
  - 调试工具：新增 `scripts/evmon.py`（设备侧 input event 打印脚本，待后续可选上传）与 `scripts/serial_mon.py`（串口流式输出到主机文件）。
  - 后续可选优化：增加基于 GPIO23 中断的唤醒以减少空闲轮询、多指场景下按实际 FIFO 深度提高单批事件数（当前 4 条/批以确保 GENI FIFO 路径）、长时间稳定性与休眠/唤醒处理。

---

## 6. Ubuntu Desktop ARM64 rootfs 进度

### 6.1 已选定镜像与解压
- 镜像：**Ubuntu 26.04.1 LTS (Resolute Raccoon) ARM64 Desktop**，从 ISO 中提取 `casper/minimal.squashfs`（默认 minimized desktop 层，含 GNOME Shell、Wayland 会话 `ubuntu.desktop`、GDM3、Mesa freedreno `msm_dri.so`/`kgsl_dri.so`/`swrast_dri.so` 等）。
- 重要修复：最初解压在本机默认大小写不敏感 APFS 上导致 246 个仅大小写不同的文件冲突（如 `HEAD`/`head`、内核头文件、perl 文件等）。
- 已在本机大小写敏感 HFSX 稀疏镜像中重新完整解压：
  - 镜像文件：`.cache/ubuntu-cs.sparsebundle`，挂载点 `/Volumes/ubuntu-cs`；
  - 根目录：`/Volumes/ubuntu-cs/rootfs`（约 6.1G）；
  - 统计：134,485 files / 16,550 dirs / 28,792 symlinks / 139 hardlinks；8 个 `/dev` 字符设备节点需在打包 tar 时按元数据重建。

### 6.2 rootfs 定制（已完成）
- 默认用户 `odin`（uid/gid 1000，密码 `odin`，加入 sudo/video/render/input/audio/plugdev/netdev 等组），home 目录由 `/etc/skel` 初始化；
- GDM 自动登录（`/etc/gdm3/custom.conf`: `AutomaticLoginEnable=true`、`AutomaticLogin=odin`、`WaylandEnable=true`）；
- 启用 `serial-getty@ttyGS0.service` 并做 root 自动登录 drop-in，便于 USB 串口调试；
- 写入 `/etc/fstab`（匹配 `sda35` UUID `11854901-43b6-4d46-9f05-43cb005af7a9`）、`/etc/hostname`、`/etc/hosts`、`/etc/machine-id`；
- 清理 rootfs 内原 Ubuntu 内核 `/boot/vmlinuz*`、`initrd.img*`、`System.map*`（约 107MB）；
- 禁用/延后 `cloud-init`、`snapd`/snap mount；
- 恢复 tar 元数据：`scripts/pack_ubuntu_rootfs.py` 按 `unsquashfs -lln` 列表重建 uid/gid/mode/设备节点/硬链接，保证在设备上以 root 解压后权限（含 setuid、`/dev` 节点、属主）正确。

### 6.3 分区与安装（已完成）
- 授权分区：`/dev/block/sda35`（`win` 分区，208.1GiB，原 NTFS），已重建 GPT entry 35、格式化为 ext4（UUID 见上）并写入完整 Ubuntu rootfs（6.0GB，134,619 files）。
- 流程与脚本：`scripts/patch_gpt_sda35.py`（GPT 修复）、`scripts/prepare_ubuntu_rootfs.py`（rootfs 定制）、`scripts/pack_ubuntu_rootfs.py`（按 lln 元数据打包流式 tar.gz）、`adb shell -T 'tar -xzf - ...'` 解压。
- 内核与固件：`a660_*` 与 `st_fts_k8.ftb` 已放入 rootfs `/lib/firmware/qcom/`；`out/initramfs-bringup/` 仅保留 busybox + 启动 init（initramfs 大小很小）。

### 6.4 最终 initramfs / 启动链（已完成并真机验证）
- Ubuntu 启动 initramfs（`out/initramfs-bringup/init`）：
  - 等待 `/dev/sda35`（或超时进入 ttyGS0 调试 shell）；
  - `mount -t ext4 -o rw,noatime,errors=remount-ro /dev/sda35 /newroot`；
  - 迁移 `/dev`、`/proc`、`/sys` 后 `switch_root /newroot /sbin/init`；
  - 启动进度同时写串口与 `/dev/sda13`（logfs）`ubuntu-initramfs.log`。
- 打包：`out/initramfs-bringup.cpio.gz` → 内核内建 initramfs → `Image` + DTB → `out/odin-ubuntu-boot.img`，已用 `fastboot boot` 真机启动验证。
- 验证结果：systemd 0 failed → GDM 自动登录 `odin` → GNOME Wayland（freedreno）正常桌面（用户确认）；USB 串口 `ttyGS0` root shell 可查 `journalctl`、`dmesg`、DRM 状态与输入设备；触摸驱动验证进行中。
- 持久化尚未执行：仍为 `fastboot boot` RAM 启动；后续备份 `boot_a`/`boot_b` 后再写入 `boot_a`，并保留 TWRP 恢复路径。

---

## 7. 后续路线图（按优先级）

1. **触摸驱动真机验证（已完成）**
   - [x] 编写主线 SPI FocalTech 驱动 + DTS 节点（spi11、GPIO22/23、GPIO48-51、GPIO132、pm8350c_l2）
   - [x] 开启 `CONFIG_SPI_QCOM_GENI=y` / `CONFIG_TOUCHSCREEN_ODIN_FTS_SPI=y` 并重建内核
   - [x] `fastboot boot` 新镜像，检查 dmesg 中的 chip id/fw ver/scan mode
   - [x] 验证 `/proc/bus/input/devices`、触摸坐标方向与 GNOME 指针/点击（用户确认「触摸正常」）
2. **持久化启动（下一步）**
   - [ ] 备份 `boot_a`/`boot_b` 与 `dtbo_a`（当前 `boot_a` 为 TWRP 恢复镜像）
   - [ ] 刷入 `out/odin-ubuntu-touch1-boot.img` 到 `boot_a` 并重启验证直接从 `sda35` 启动 GNOME + 触摸
   - [ ] 确认 TWRP 恢复路径可用（保留备份镜像，必要时 `fastboot flash boot_a` 恢复）
3. **稳定性与外围**
   - [ ] 清理显示栈调试打印；对齐 `DSI_HS_TIMER_CTRL`/STREAM1/tearcheck 与厂商一致；确认 Wayland 多缓冲/VSYNC 正常
   - [ ] 调查启动期 SMMU context fault 与 enc35 frame done timeout（非阻塞）
   - [x] WiFi/BT（WCN6855）已打通：BT `hci0` UP RUNNING；WiFi `wlp1s0` 自动加载并扫描正常（touch9 冷启动验证）
   - [x] rootfs 同步最终 `.zst` WiFi 固件并清理旧文件（live sda35、离线 rootfs、initramfs 哈希一致）
   - [ ] 后续可选：`nmcli` 实际连接 WiFi、蓝牙扫描/配对
   - [x] ADSP/LPASS 音频、WCD938x 麦克风、CS35L41 扬声器、UCM2/PipeWire 播放与采集已打通（touch18）；电量/充电与 UCSI/Type-C 已适配
   - [ ] `/dev/fuse`、GNOME 手机竖屏适配/旋转与缩放、性能调优
   - [x] 更新进度文档并清理本轮临时测试脚本/录音（不提交序列号/私有固件）

---

## 8. 关键文件与产物位置

> 工作区：`/Users/zhouzhou/.gemini/antigravity/scratch/linux-odin/`

- 内核配置 overlay：`scripts/odin-bringup.config`
- 内核 DTS：`kernel/linux-7.3.10/arch/arm64/boot/dts/qcom/sm8350-xiaomi-odin.dts`
- 面板驱动：`kernel/linux-7.3.10/drivers/gpu/drm/panel/panel-xiaomi-k8.c`
- 面板命令生成脚本：`scripts/gen_k8_panel_cmds.py`
- 显示修复：`drivers/gpu/drm/msm/disp/dpu1/dpu_encoder.c`、`dpu_plane.c`、`drivers/gpu/drm/msm/dsi/dsi_host.c`
- 内核配置/启动补丁：`drivers/soc/qcom/ubwc_config.c`、`drivers/soc/qcom/qcom_pd_mapper.c`
- 测试图案助手：`scripts/fbpattern.c` → `out/initramfs-bringup/bin/fbpattern`
- 触摸驱动：`drivers/input/touchscreen/odin-fts-spi.c`（`drivers/input/touchscreen/Kconfig`、`Makefile`）
- Ubuntu 启动 initramfs：`out/initramfs-bringup/`、`out/initramfs-bringup.cpio.gz`（旧 run3 版 `init.run3-bringup` 备份在内）
- 音频/UCM：`out/rootfs-overlay/usr/share/alsa/ucm2/Qualcomm/sm8250/MIX4-HiFi.conf`（同步到离线与 live rootfs）；内核相关：`sound/soc/codecs/cs35l41.c`、`lpass-tx-macro.c`、`wcd938x-sdw.c`、`sound/soc/qcom/sdw.c`、`sound/soc/qcom/qdsp6/q6asm-dai.c`、`q6afe.c`、`arch/arm64/boot/dts/qcom/sm8350-xiaomi-odin.dts`
- 启动镜像：最新 **`out/odin-ubuntu-touch22-boot.img`**（37,986,304B，sha256 `320181de823369955400a82797e3101aab08ebc5ceb6abe630903d0796d6e282`；ABL DTB `out/odin-abl-all-touch22.dtb` 129,862B；cmdline `console=tty0 console=ttyMSM0,115200n8 loglevel=3 pcie_aspm=off androidboot.dtbo_idx=17`；新增 Waydroid 所需 `binderfs`、`PSI`、`FUSE`、`OverlayFS`、`veth`/`bridge`、`nftables`）。历史：`touch21`（红外 `IR_SPI`、线性马达 `AW8697`、`NFC`、`FastRPC`、`Flash LED`、`PM8008`）、`touch20`（iris/VPU 硬解、GPU sysfs/hwmon、`cpu-thermal`）、`touch19`（modem/IPA、`sensors`、温度）、`touch18`（音频/UCM 等）
- WiFi 最终固件：`out/wifi-final/`（`amss.bin.zst`、`m3.bin.zst`、`board-2.bin`、`board-2.bin.zst`）；live sda35（`/lib/firmware/ath11k/WCN6855/hw1.1/`）、离线 rootfs、`out/initramfs-bringup/` 哈希已全部一致（`amss 0aec85ea…`、`m3 e06cc4d5…`、`board-2.bin 038128f5…`、`board-2.bin.zst 18d7938f…`、`regdb 76d2d704…`），旧 uncompressed `amss.bin`/`m3.bin` 已清理；备份在 `out/fw-backup-touch8/`
- 串口命令/采集脚本：`scripts/serial_cmd.py`、`scripts/serial_mon.py`、`scripts/usb_serial_capture.py`、`scripts/evmon.py`
- 分区/rootfs 工具：`scripts/patch_gpt_sda35.py`、`scripts/prepare_ubuntu_rootfs.py`、`scripts/pack_ubuntu_rootfs.py`、`scripts/make_abl_dtb.py`、`scripts/pack_odin_boot.py`
- 触摸版日志：`out/logs/touch1-runtime.log`、`out/logs/touch1-dmesg.txt`、`out/build-touch1.log`
- 最新日志（run3）：`out/logs/run3/`（`dmesg-full.log`、`drm-kms.log`、`fb-pattern.log`、`kernel-bringup.log`、`clk-display.log`、`interrupts.log`、`pinctrl.log`、`dri-files.log`）、`out/logs/usb-serial-run3.log`
- 对应上一轮日志（run2）：`out/logs/run2/`
- Ubuntu rootfs（大小写敏感）：`/Volumes/ubuntu-cs/rootfs`（镜像 `.cache/ubuntu-cs.sparsebundle`）
- 原始 squashfs：`.cache/iso-extract/casper/minimal.squashfs`
- Stock GPT 备份：`.cache/sda_gpt_stock_backup.bin`

---

## 9. 说明与风险提示

- 目前所有真机验证均通过 `fastboot boot` RAM 启动，**尚未写入 `boot_a`**；`boot_a` 仍为 TWRP 恢复镜像，`dtbo_a` 未改动。
- `sda35`（`win`，208.1GiB）已重建 GPT 表项、格式化为 ext4（UUID `11854901-43b6-4d46-9f05-43cb005af7a9`）并写入 Ubuntu 26.04.1 rootfs；**其他分区未改动**，原厂 GPT 备份在 `.cache/sda_gpt_stock_backup.bin`。
- 当前设备运行态为 live Ubuntu GNOME 桌面（从 `out/odin-ubuntu-touch18-boot.img` RAM 启动），串口 `/dev/cu.usbmodem21101` 提供 root shell；需要 fastboot 操作时先重启设备（boot_a 会进 TWRP，再从 TWRP `adb reboot bootloader`）。touch18 已验证 PipeWire 扬声器播放、麦克风 S16_LE 采集与 1 kHz 回采、CS35L41 IRQ 计数 0；永久化启动仍需用户明确确认后备份并写入 `boot_a`。
- 旧 `rootfs/ubuntu`（大小写不敏感解压）存在文件名冲突，**不要用于最终安装**；请使用 `/Volumes/ubuntu-cs/rootfs`。
- 不能提交厂商固件/私有镜像到公开仓库；对外文档/回复不写设备序列号。
- 以上均为工程进度记录，真机验证结果以每轮 `out/logs/` 日志和屏幕/触摸实测为准。


---

## 10. 温度 / GPU 检查 / 4G-5G 调制解调器 bring-up（touch19，2026-12-21）

### 10.1 CPU/GPU 温度读取（已解决）
- 内核已暴露 30+ thermal zone 与 34 个 hwmon（`cpu0`、`cpu4/6_top/bottom_thermal`、`gpu_top/bottom_thermal`、modem、video、camera、memory、battery、ath11k、UCSI 等）。
- live sda35 已安装 `lm-sensors`，`sensors` 可直接读取 CPU/GPU/modem 等温度（touch19 实测 `cpu0_thermal`、`gpu_bottom_thermal`、`gpu_top_thermal`、modem 等均正常显示）。离线 rootfs 尚未加入 `lm-sensors`。

### 10.2 GPU 支持情况
- Adreno 660 图形栈已完整工作：`/dev/dri/renderD128`、`msm 1e01000.display-controller`、Turnip Vulkan 1.3.335（Mesa 26.0.8）、freedreno GL 4.6/GLES 3.2、`a660_gmu.bin`/`sqe.fw`/`zap.mbn` 加载、devfreq 315–840 MHz。
- 缺口：硬件视频编解码 VPU `iris`（`video-codec@aa00000`，`qcom,sm8350-iris`）在 DTS 中仍为 `disabled`；内核已有 `CONFIG_VIDEO_QCOM_IRIS=m`，但 Odin 原厂固件是 `vpu20_4v.mbn/elf`（与主线期望的 `vpu20_p4_sm8350.mbn` 命名/格式不同），后续如需硬解可单独适配。用户反馈“GPU 好像没有完整支持”的具体表现尚未明确（图形渲染/视频硬解/其他）。

### 10.3 4G/5G 调制解调器（已打通控制面，等待 SIM 验证数据）
- **关键修复**：`sm8350.dtsi` 中 IPA 中断由主线错误的 `GIC_SPI 655 IRQ_TYPE_EDGE_RISING` 改为 **`GIC_SPI 654 IRQ_TYPE_EDGE_RISING`**（与 Odin 原厂 DTS / 其他 SM8350 平台一致；强制改 SPI 655 为电平触发会导致中断风暴卡死）。修复后 `IPA_IRQ_STTS/EN` 的 UC_0/UC_1 中断正常投递，IPA uC 初始化、IPA QMI 握手全部完成。
- **固件（live sda35 `/lib/firmware/qcom/sm8350/xiaomi/odin/`，共 34 项）**：`ipa_fws.mbn`（原厂提取的合并 ELF，37832B）、`modem.mbn`（原厂 `modem.mdt` 副本，9020B）+ 全部 `modem.b00..b28` 分段、`modem_pr/`（原厂 `modem_a` 的 `modem_pr`，340 文件，含 `so/544_0_0.mbn`、`mcfg`）、`adsp*` 等；全部只读来源提取，未改动其他分区。
- **服务（systemd，已 enable）**：
  - `qrtr-ns.service`、`rmtfs.service`（保持 `rmtfs -r -P -s` 只读 shadow，不写 modemst）、`tqftpserv.service`、`ModemManager.service`。
  - 新增 `/etc/systemd/system/ipa-load.service`：在 rootfs 挂载后 `insmod /lib/modules/7.3.10/ipa.ko`（IPA 固件在 rootfs，不能让 IPA 内置过早在 rootfs 挂载前 probe，否则 firmware -2）。
  - 新增 `/etc/systemd/system/qcom-modem.service`（After/Wants rmtfs/tqftpserv/qrtr-ns/ipa-load，Before ModemManager）：检测 `remoteproc1/state` 为 offline 时写 `start` 启动 MPSS。
  - `/var/lib/tqftpserv` 已创建（tqftpserv RW 目录，缺 `ota_firewall/ruleset`、`mcfg.tmp` 仅告警，不影响启动）。
- **内核配置**：`scripts/odin-bringup.config` 中 modem 相关：`CONFIG_QCOM_IPA=m`（rootfs 固件原因）、`CONFIG_RMNET=y`、`CONFIG_WWAN=y`、`CONFIG_GNSS=y`、`CONFIG_QRTR=y`、`CONFIG_QRTR_SMD=y`、`CONFIG_QRTR_TUN=y`、`CONFIG_QCOM_RMTFS_MEM=y`、`CONFIG_QCOM_BAM_DMUX=y`；`CONFIG_QCOM_Q6V5_PAS/SYSMON/PD_MAPPER/QMI_HELPERS` 等已为 `y`。IPA 驱动所有临时调试打印已清理（仅保留 DTS 中断修复和 QMI 原有的正常日志/无新增调试）。
- **touch19 实机验证（2026-12-21，`out/odin-ubuntu-touch19-boot.img`）**：
  - 开机自动：`rmtfs`、`tqftpserv`、`qrtr-ns`、`ipa-load`、`qcom-modem`、`ModemManager` 全部 active；`lsmod` 仅 `ipa` 模块；`remoteproc1` 状态 `running`。
  - IPA driver initialized → setup completed → received modem starting/running event；`rmnet_ipa0` 创建；无 HWP assert/崩溃。
  - QRTR 服务齐全：IPA control service（node 0 ins 2）、User Identity Module、UIMRMT、DMS/NAS 等；`qmicli -d qrtr://0 --dms-get-ids`、`--uim-get-card-status`、`--nas-get-system-selection-preference` 正常，支持 LTE + NR5G SA/NSA 频段；`mmcli -L` 显示 `Modem/0`（qcom-soc 插件，drivers `ipa, qrtr`，ports `qrtr0 (qmi)`、`rmnet_ipa0 (net)`），支持 `gsm-umts, lte, 5gnr`。
  - **当前唯一阻塞**：UIM 报告 Slot 1/2 均 `Card state: absent`，ModemManager 状态 `failed` reason `sim-missing`，因此尚未验证 SIM 注册和 4G/5G 拨号数据。需用户插入可用 SIM 卡后测试；预期用 `mmcli --simple-connect="apn=..."` 或 `nmcli` 建 4G/5G 连接，`rmnet_ipa0` 承载数据。
  - touch19 上复核 `sensors` CPU/GPU/modem 温度正常、`/dev/dri/renderD128` 存在且 GPU devfreq 工作、WiFi `wlp1s0` UP、`/dev/snd` 正常。
- 约束提醒：仅写 `/dev/sda35`；`rmtfs` 保持 `-r` 只读；不要打印 `/proc/cmdline`（含序列号/cpuid）或原始设备标识；不要提交厂商固件。

---

## 11. 硬件视频解码 / Resources 温度与 GPU 占用 / 虚拟化检查（touch20，2026-12-21）

### 11.1 硬件视频解码（Qualcomm Iris VPU）— 已真机验证通过（H.264 / HEVC / VP9）
- **固件（live sda35 `/lib/firmware/qcom/sm8350/xiaomi/odin/`）**：最初误用从只读 vendor EROFS（`/dev/sda28` offset 5459935232）拆出的 `vpu20_4v.mdt`（8220B）重命名为 `vpu20_4v.mbn`，导致 `mdt_loader` 走分段路径并在 `vpu20_4v.b19` 报 `-40`（ELOOP）/`firmware download failed; core init failed`。已改用同分区原厂**合并镜像** `/firmware/vpu20_4v.mbn`（2,034,052B，大小恰为 MDT 最大段尾 `0x1f0984`，全部段均位于单文件内），`qcom_mdt_bins_are_split()==false` 走非分段加载；热 `rmmod qcom_iris && /usr/local/sbin/load-iris.sh` 后 probe 成功，生成 `/dev/video0`（`qcom-iris-decoder`）与 `/dev/video1`（`qcom-iris-encoder`），无需重启。未嵌入仓库/未写入其他分区。
- **DTS**：`sm8350-xiaomi-odin.dts` 新增 `&iris { firmware-name = "qcom/sm8350/xiaomi/odin/vpu20_4v.mbn"; status = "okay"; };`（主 line 依赖 `pil_video_mem` 0x500000 与 MDT 地址范围 0xf500000–0xfa00000 吻合；`qcom-iris` 使用该合并 `.mbn` 直接加载全部段）。
- **内核配置**：`scripts/odin-bringup.config` 增加 V4L2 核心内置 + iris 模块：`CONFIG_MEDIA_SUPPORT=y`、`CONFIG_VIDEO_DEV=y`、`CONFIG_MEDIA_CONTROLLER=y`、`CONFIG_VIDEO_QCOM_IRIS=m`，关闭未使用的 `VIDEO_QCOM_VENUS/CAMSS`。因 iris=m 的 `select` 约束把 `VIDEOBUF2_*/V4L2_MEM2MEM_DEV` 强制为 `m`，已构建并上传 5 个依赖模块（`videobuf2-common/memops/v4l2/dma-contig.ko`、`v4l2-mem2mem.ko`）与 `qcom-iris.ko` 到 `/lib/modules/7.3.10/`（`KBUILD_MODPOST_WARN=1` 链接，所有未解析符号均已逐一核对由上述 5 个模块/GPL 导出提供），并重新构建上传 `ipa.ko`。
- **自动加载**：新增 `/usr/local/sbin/load-iris.sh` 与 `/etc/systemd/system/iris-load.service`（After=local-fs.target、Before=graphical.target、oneshot，按依赖顺序 insmod 5 个依赖模块后 insmod `qcom-iris.ko`），已 `systemctl enable`。
- **真机硬解实测（touch20 live，已安装 `v4l-utils`、`ffmpeg`、`gstreamer1.0-plugins-bad`）**：
  - `v4l2-ctl --list-devices` 显示 `Iris Decoder`（`/dev/video0`，支持 `H264`/`HEVC`/`VP90` → `NV12`/`Q08C`/`P010`/`Q10C`）与 `Iris Encoder`（`/dev/video1`）。
  - FFmpeg V4L2 M2M 硬解实测全部走 `/dev/video0` 并输出 `nv12`：720p H.264 60 帧 `18.2x`、720p HEVC 60 帧 `19.5x`、360p VP9 60 帧 `24.7x`；`iris` 中断（GICv3 IRQ 206）计数由 `2` 增至 `411`，确认真实硬件解码。
  - GStreamer `v4l2h264dec` / `v4l2h265dec` / `v4l2vp9dec` 管道全部解码通过。

### 11.2 Resources（系统资源监视器）CPU/GPU 温度与 GPU 占用 — 已真机验证 sysfs/hwmon
- **根因**（对照 Nokyan Resources v1.10.2 源码）：
  - CPU 温度：`src/utils/cpu.rs` 只认 hwmon `zenpower/coretemp/k10temp`，或 thermal zone `cpu-thermal/x86_pkg_temp/acpitz`；Odin 原 zone 为 `cpu0..7-top/bottom/cluster0/cluster1-thermal`，全部不匹配。
  - GPU：仅支持 AMD/Intel/NVIDIA/V3D；`OtherGpu` 走通用 DRM 接口读取 `card0/device/gpu_busy_percent`、`mem_info_vram_used/total` 及 `card0/device/hwmon/hwmon?/temp1_input`、`freq1_input`，此前均不存在；且 `hwmon?` glob 只匹配单数字编号（新增 hwmon 编号 32/34 会漏掉）。
- **内核侧改动**：
  - `sm8350.dtsi`：将性能簇温区 `cluster1-thermal` 节点改名为 `cpu-thermal`（thermal zone type 与 hwmon 名随之变为 `cpu-thermal`/`cpu_thermal`，功能/cooling 不受影响），使 Resources 直接读取 CPU 温度。
  - `drivers/gpu/drm/msm/msm_gpu_devfreq.c` / `msm_gpu.h`：在 devfreq `get_dev_status` 采样周期内计算并保存 GPU `busy_percent`（0–100），suspend/resume 清零，新增 `msm_devfreq_get_busy_percent()`。
  - `drivers/gpu/drm/msm/msm_drv.c` / `msm_drv.h`：在 DRM 设备（`card0/device` = `ae01000.display-controller`）注册 sysfs `gpu_busy_percent`、`mem_info_vram_used`（GEM 总分配）、`mem_info_vram_total`（系统内存总量），以及名为 `adreno` 的 hwmon（`temp1_input` 取 `gpu-top-thermal`/`gpu-bottom-thermal` 最大值；extra group `freq1_input` 返回 Adreno 当前频点 Hz）；uninit 时注销。
- **应用侧修补**：设备 `/usr/bin/resources` 仅一处 `hwmon?` glob（offset 3283585），已原子替换为 `hwmon*`（保留原版备份 `/usr/lib/resources.orig`）；CPU 温度无需改应用。
- **touch20 实机接口验证**：
  - `/sys/class/thermal/thermal_zone7`（`cpu-thermal`）= `41300`（41.3°C）；`sensors` 显示 `cpu_thermal-virtual-0` +41.6°C、`adreno-isa-ae01000` +38.7°C。
  - `/sys/class/drm/card0/device/gpu_busy_percent`、`mem_info_vram_used`（~366 MiB）、`mem_info_vram_total`（~7.0 GiB）、`/sys/class/drm/card0/device/hwmon/hwmon32/{name=adreno,temp1_input=38700,freq1_input=676000000}` 全部就绪。

### 11.3 SIM 自动激活、4G/5G 蜂窝数据与短信（touch20 实机打通）
- **SIM 检测不到根因**：卡槽 1 联通 USIM 硬件早已 `present`，但 MPSS 启动后未自动激活 `Primary GW` provisioning session（`Primary GW: session doesn't exist`），导致 ModemManager 报 `GW primary session index unknown` 并判定 `sim-missing`。
- **修复与持久化**：通过 QMI `--uim-change-provisioning-session="session-type=primary-gw-provisioning,activate=yes,slot=1,aid=..."` 激活后立即识别 SIM 并注册到 `CHN-UNICOM`（实测可注册 5G NR / LTE）。已编写 `/usr/local/sbin/qcom-sim-provision.py` 并挂入 `/etc/systemd/system/qcom-modem.service` 的 `ExecStartPost`，后续开机自动激活。
- **蜂窝数据与短信实测**：
  - NetworkManager + ModemManager 自动通过 QMAP 建出 `qmapmux0.0@rmnet_ipa0`，分配运营商 IPv4 + IPv6 地址与 DNS；`ping -I qmapmux0.0 223.5.5.5` 实测联通 21–31 ms 延迟，**蜂窝上网正式打通**。
  - 短信（SMS）：`mmcli -m any --messaging-status` 显示已支持 `sm, me` 存储（默认 `me`），ModemManager 的收发短信接口已就绪（可通过 `mmcli` 或 GNOME/Phosh 短信前端如 `chatty` 收发；传统 CS 语音通话受限于运营商 VoLTE/IMS 音频路由，暂未做 IMS/VoLTE 语音适配）。

### 11.4 虚拟化（KVM）结论
- SM8350/Kryo 680 硬件具备 ARMv8 Arm 虚拟化扩展，但当前启动链（`fastboot boot` 由 ABL 引导）下内核明确报告 `CPU: All CPU(s) started at EL1`（`arch/arm64/kernel/smp.c` 打印），内核运行在 EL1、无法访问 EL2。
- arm64 KVM 需要 EL2（`CONFIG_KVM=y` 且 `is_hyp_mode_available()`）；当前 `.config` 仅 `CONFIG_VIRTUALIZATION=y`、`CONFIG_KVM` 未开，且即使开启也会因无 EL2 无法提供 `/dev/kvm`。不修改 bootloader/引导链的前提下不支持硬件虚拟化；容器/chroot 以及 QEMU TCG 软件模拟仍可使用（QEMU 需另行安装）。
- 未启用 `CONFIG_KVM`（避免引入无效 hypervisor 代码与启动风险）。

### 11.5 touch20 镜像、rootfs 与回归状态
- `out/odin-abl-all-touch20.dtb`：129,606 B，sha256 `ee830928e6d1ca1cd823412e49ecbd23c71379e9c5001c67e6fbd27ec56ca621`。
- `out/odin-ubuntu-touch20-boot.img`：37,416,960 B，sha256 `5094c12220b98df2ea2aaf0b6309da64725c1e349eed538baf9a02a81769b157`；cmdline 同 touch19（`console=tty0 console=ttyMSM0,115200n8 loglevel=3 pcie_aspm=off androidboot.dtbo_idx=17`）。
- 回归确认：`ipa-load`、`qcom-modem`、`rmtfs`（只读 `-r`）、`tqftpserv`、`qrtr-ns`、`ModemManager`、`iris-load` 全部 active；`remoteproc1` running；WiFi `wlp1s0` UP、`/dev/dri/renderD128`、`/dev/video0`、`/dev/video1`、`/dev/snd/controlC0`、触摸均正常；live sda35 已 `sync`，临时测试文件已清理。

---

## 12. 剩余外设补齐与 GitHub 开源仓库（touch21，2026-12-22）

### 12.1 touch21 新增内核内置与真机验证通过项
- **红外遥控（IR-SPI）**：开启 `CONFIG_RC_CORE=y`、`CONFIG_LIRC=y`、`CONFIG_IR_SPI=y`；启动生成 `/dev/lirc0`（`/sys/class/rc/rc0`，`raw IR transmitter`），实测 38kHz 载波写入脉冲成功（`IR_SPI_TX_OK bytes=12`）。
- **线性马达（Awinic AW8697）**：新增主线 `input-ff` 驱动 `drivers/input/misc/aw8697.c`（`CONFIG_INPUT_AW8697=y`）并在 `sm8350-xiaomi-odin.dts` 启用 `&i2c6` 下 `haptics@5a`（GPIO155 复位）；真机读出芯片 ID `0x97`，注册 `/dev/input/event0`（`aw8697-haptics`），实测 `EVIOCSFF` + `EV_FF` 触发 150ms 震动通过（`AW8697_BUZZ_OK`）。
- **SLPI + CDSP 协处理器**：从只读 `modem_a` 提取 `slpi.{mdt,b00..b24,jsn}` 与 `cdsp.{mdt,b00..b15,jsn}`，新增 `/etc/systemd/system/qcom-dsp.service` 开机自动启动；冷启动后 `adsp`、`modem`、`slpi`、`cdsp` 四个 remoteproc 全部 `running`，QRTR 上线 `Snapdragon Sensor Core service`。
- **NFC / FastRPC / Flash LED / PM8008 内置**：
  - NFC（NXP SN1x0，`nxp-nci_i2c`）生成 `/sys/class/nfc/nfc0`。
  - FastRPC 生成 `/dev/fastrpc-{adsp,cdsp,cdsp-secure,sdsp}`。
  - PM8350C 闪光灯生成 `/sys/class/leds/white:flash`（`max_brightness=255`）。
  - PM8008 相机 PMIC 注册 7 路 LDO。
- **冷启动全项回归（touch21）**：`ipa-load`、`qcom-modem`、`qcom-dsp`、`rmtfs`、`tqftpserv`、`qrtr-ns`、`ModemManager`、`iris-load` 全部 `active`；开机自动完成 SIM 激活并连上中国联通 **5G NR**（`qmapmux0.0` 已获 IPv4+IPv6）；WiFi `wlp1s0` UP；`/dev/video0` `/dev/video1` 就绪。
- **桌面应用补充**：设备端已安装 `chatty`（短信前端）与原生 ARM64 `.deb` 版 `chromium` 156（来自 `ppa:xtradeb/apps`）；已禁用 `flash-kernel` 无效平台 hook。

### 12.2 GitHub 仓库
- 已创建公开仓库：`https://github.com/qine233/xiaomi-mix4-mainline-linux`（本地目录 `/Users/zhouzhou/.gemini/antigravity/scratch/linux-odin-repo`），收录完整内核统一补丁、DTS、独立驱动、Kconfig、rootfs-overlay、脚本与本进度文档（无私有固件与敏感标识）。

---

## 13. Waydroid（Android 13 容器）打通与 SLPI 传感器现状（touch22，2026-12-22）

### 13.1 Waydroid 1.6.3 + LineageOS 20（Android 13 ARM64）真机运行通过
- **内核配置（`touch22`）**：在 `scripts/odin-bringup.config` 内置 `CONFIG_ANDROID_BINDER_IPC=y`、`CONFIG_ANDROID_BINDERFS=y`、`CONFIG_PSI=y`、`CONFIG_FUSE_FS=y`、`CONFIG_OVERLAY_FS=y`、`CONFIG_VETH=y`、`CONFIG_BRIDGE=y`、`CONFIG_BRIDGE_NETFILTER=y`、`CONFIG_NF_TABLES=y`、`CONFIG_NF_TABLES_INET=y`；补充编译并持久化了 8 个 `nftables` NAT/conntrack 模块（`nf_defrag_ipv4/6`、`nf_conntrack`、`nf_nat`、`nft_chain_nat`、`nft_ct`、`nft_nat`、`nft_masq`）及开机自动加载服务 `/etc/systemd/system/waydroid-mods.service`（`/usr/local/sbin/load-waydroid-mods.sh`）。
- **网络适配与路由守护**：将 `/usr/lib/waydroid/data/scripts/waydroid-net.sh` 中 `LXC_USE_NFT` 设为 `true`，`waydroid0` 网桥（`192.168.240.1/24`）及 NAT 正常启动；因 `touch22` 尚未内置 `CONFIG_IP_MULTIPLE_TABLES`，新增持久化服务 `/etc/systemd/system/waydroid-route-guard.service` 自动补齐容器默认路由并设置 DNS（同时已在 `scripts/odin-bringup.config` 追加 `CONFIG_IP_ADVANCED_ROUTER=y`、`CONFIG_IP_MULTIPLE_TABLES=y`、`CONFIG_IPV6_MULTIPLE_TABLES=y` 供下次内核编译使用）。
- **安装与实测**：使用 Waydroid `resolute` 源安装 `waydroid 1.6.3` + `python3-gbinder 1.3.1`；从 Mac 端 `aria2c` 下载并校验 LineageOS 20 ARM64（VANILLA system + MAINLINE vendor）镜像后通过局域网导入 `/usr/share/waydroid-extra/images/` 并 `waydroid init -f`；安装官方 **Bilibili HD**（`tv.danmaku.bili`）。
- **验证结果**：`waydroid status` 显示 `Session: RUNNING`、`Container: RUNNING`、`IP address: 192.168.240.112`、`Vendor type: MAINLINE`、`Wayland display: wayland-0`；`sys.boot_completed=1`（Android 13）；用户实测 Bilibili HD 联网、画面与外放全部正常。

### 13.2 PipeWire 外放 S16LE 修复与后台更新清理
- **PipeWire 外放无声修复**：定位 PipeWire 默认将 `hw:0,0` 协商为 `S24_LE`，而 TERT_MI2S + CS35L41 仅在 `S16_LE` 下正常出声。新增 `/etc/wireplumber/wireplumber.conf.d/51-odin-s16.conf` 强制 `~alsa_output.*` 使用 `S16LE` / `48000 Hz`，并加固 `/usr/share/alsa/ucm2/Qualcomm/sm8250/MIX4-HiFi.conf` 默认播放路由与音量（780/14）。用户实测音频恢复正常。
- **后台自动更新禁用**：屏蔽 `unattended-upgrades`、`apt-daily*`、`update-notifier-*` 并关闭 `/etc/apt/apt.conf.d/20auto-upgrades`，消除后台自动更新导致的 170% CPU 发热占用，同时保留手动 `apt` 正常安装软件包。

### 13.3 SLPI 传感器中枢（加速度计 / 光线 / 指南针）真机打通
- **软件栈**：设备端原机编译安装 `libssc 0.4.3`、`iio-sensor-proxy 3.9`（开启 `-Dssc-support=enabled`）与 `hexagonrpc 0.5.0`（支持 `opendir/readdir` RPC，并在 `rpcd_builder.c` 补丁暴露 `/mnt/vendor/persist/sensors/registry/sns_reg_version`），从只读 vendor/persist/dsp_a 提取传感器配置、校准注册表与 `sdsp` 库至 `/usr/share/qcom/sm8350/Xiaomi/odin/`。
- **持久化配置**：
  - `/etc/systemd/system/hexagonrpcd.service.d/override.conf`（`After=qcom-dsp.service`，`-f /dev/fastrpc-sdsp -d sdsp -s -R /usr/share/qcom/sm8350/Xiaomi/odin`）
  - `/etc/udev/rules.d/81-odin-ssc-sensors.rules`（在 `fastrpc-sdsp*` 上启用 `ssc-accel ssc-light ssc-compass`）
  - `/etc/systemd/system/iio-sensor-proxy.service.d/override.conf`（等待 `hexagonrpcd` 就绪后启动）
- **真机验证**：
  - `ssccli --sensor=accelerometer`：`X=8.06 Y=-0.13 Z=5.80 m/s²`（合加速度 9.92 m/s²，真实重力）
  - `ssccli --sensor=light`：`50.000000 Lux`
  - `ssccli --sensor=compass`：`71.5°`
  - `monitor-sensor`（`iio-sensor-proxy` D-Bus）：同时上报 **Accelerometer、Ambient Light（46 lux）与 Compass（73.3°）**，已接入 GNOME 自动旋转/自动亮度接口。

### 13.4 GNSS 与剩余未适配项确认
- **GNSS / GPS**：QRTR `Location service (16)` 在线且 `qmicli --loc-get-operation-mode` 返回 `standalone`，但 ModemManager / `QMI_LOC_START` 启动定位引擎返回 `QMI protocol error (46): GeneralError`（SM8350 MPSS 需高通私有 XTRA/loc 初始化流程）。
- **无线充 / 120W 私有快充**：标准 USB-C 充放电与电量上报（`qcom_battmgr`）正常；小米私有 120W 电荷泵与 50W 无线充由 ADSP 私有协议控制，无主线驱动。
- **其他受限项**：前后摄像头（主线 `camss` 尚不支持 SM8350）、屏下光学指纹（Goodix 私有 TEE）、NXP SR100 UWB（无主线驱动）、VoLTE/IMS 通话与短信（缺少运营商 IMS 协议栈）、KVM 硬件虚拟化（ABL 以 EL1 启动内核）。

### 13.5 `touch23` 新内核冷启动全项回归通过（2026-12-22）
- **内核新增内置项**：`CONFIG_IP_ADVANCED_ROUTER=y`、`CONFIG_IP_MULTIPLE_TABLES=y`、`CONFIG_IPV6_MULTIPLE_TABLES=y`、`CONFIG_NF_CONNTRACK=y`、`CONFIG_NF_NAT=y`、`CONFIG_NF_TABLES_IPV4=y`、`CONFIG_NF_TABLES_IPV6=y`、`CONFIG_NFT_CHAIN_NAT=y`、`CONFIG_NFT_NAT=y`、`CONFIG_NFT_MASQ=y`、`CONFIG_NFT_CT=y`。
- **镜像**：`out/odin-ubuntu-touch23-boot.img`（38,055,936 B，sha256 `340d39c2ffba4dfe51f4fb6b435debff4f2e8409f433e41bf115860fa64f8e40`）。
- **冷启动全项回归结果**：
  - **Waydroid 原生多路由表**：已停用并禁用 `waydroid-route-guard.service` 与 `waydroid-mods.service`，Android `netd` 原生策略路由（`lookup eth0` / `local_network` / `legacy_system`）自动生效，`ping 223.5.5.5`（10.2 ms）与 `ping baidu.com`（36.5 ms）0% 丢包。
  - **10/10 核心服务冷启动全部 `active`**：`ipa-load`、`qcom-modem`、`qcom-dsp`、`rmtfs`、`tqftpserv`、`qrtr-ns`、`ModemManager`、`iris-load`、`hexagonrpcd`、`iio-sensor-proxy`。
  - **4/4 协处理器全部 `running`**：`adsp`、`modem`、`slpi`、`cdsp`。
  - **SLPI 传感器冷启动即用**：`monitor-sensor` 自动上报加速度计朝向（`left-up` / `tilted-up`）、环境光（`65 Lux`）与指南针（`74.4°`）。
  - **网络 / 音频 / 外设**：WiFi `wlp1s0` 与 5G `qmapmux0.0`（IPv4+IPv6）冷启动自动就绪；`TERT_MI2S_RX Audio Mixer MultiMedia1` 默认 `[on]`、PipeWire `Speaker playback` + `Main microphone` 就绪；`/dev/video0` `/dev/video1` `/dev/dri/renderD128` `/dev/lirc0` `/sys/class/nfc/nfc0` `/sys/class/leds/white:flash` 全部就绪。

### 13.6 `touch24`：电源键 / 音量下、休眠唤醒、自动旋转修复（2026-12-22）
- **电源键与音量下失效根因**：`CONFIG_POWER_RESET_QCOM_PON=m`（PMK8350 PON 父驱动未加载），导致子节点 `pwrkey`/`resin` 从未被创建，休眠后无法唤醒。改为 `=y`（同时 `CONFIG_RTC_DRV_PM8XXX=y`），`touch24` 上 `pmic_pwrkey`（KEY_POWER，wakeup enabled）与 `pmic_resin`（KEY_VOLUMEDOWN）均已注册。
- **休眠**：新增 `/etc/systemd/sleep.conf.d/10-odin-s2idle.conf`（`MemorySleepMode=s2idle`）；`rtcwake -m mem` 实测 s2idle 进入并恢复正常，恢复后 GDM、hexagonrpcd、ModemManager、WiFi、5G 均正常。
- **自动旋转**：修补 `iio-sensor-proxy 3.9` 竞态（GNOME 在 SSC 加速度计异步初始化完成前 Claim，导致从未开启轮询），并在 `81-odin-ssc-sensors.rules` 设置 `ACCEL_MOUNT_MATRIX="-1, 0, 0; 0, -1, 0; 0, 0, 1"`（Android 坐标系 → iio-sensor-proxy 坐标系），方向已校正。
- 镜像：`out/odin-ubuntu-touch24-boot.img`（sha256 `fc9f3919250c8f027e0cad83ebc3251786b3eea6541293956df8f6ebc1ea768f`）。

### 13.7 `touch25`：120Hz / 90Hz / 60Hz 多档刷新率实装（2026-12-22）
- **驱动改动（`drivers/gpu/drm/panel/panel-xiaomi-k8.c`）**：
  - 按原厂 `qcom,mdss_dsi_k8_42_02_0a_dsc_cmd` 的 `timing@2`（120Hz，`vtotal=3554`，`clock=490452 kHz`）、`timing@1`（90Hz，`vtotal=4738`，`clock=490383 kHz`）、`timing@0`（60Hz，`vtotal=7106`，`clock=490314 kHz`）添加三档模式，默认优选 **120Hz**；三档共享同一 1.1GHz DSI 时钟与 1080×12 DSC 参数。
  - 在 `k8_send_init_cmds()` 中按当前 CRTC `adjusted_mode` 动态写入对应刷新率寄存器（120Hz：`bf=0x03, 2f=0x03`；90Hz：`bf=0x05, 2f=0x02`；60Hz：`bf=0x02, 2f=0x01`）。
- **真机验证**：`touch25`（`Linux odin 7.3.10 #47`）冷启动与热切换 60Hz ↔ 120Hz 均零 DPU/frame timeout 错误；GNOME Mutter `GetCurrentState` 列出 `1080x2400@120.000`（`is-current`/`is-preferred`）、`90.000`、`60.000`，并在 `monitors.xml` 持久化默认 120Hz。
- 镜像：`out/odin-ubuntu-touch25-boot.img`（sha256 `bf349f35f19a12244db49905ffb3d110902b411372e982e7649d8aecf581af78`）。

### 13.8 `touch26`：Type-C OTG 主机模式与外设驱动（2026-12-22）
- **原厂硬件核查**：`dtbo_entry17.dts` 中 `sde_dp`、`usb_qmp_dp_phy`、`usb_qmp_phy` 均为 `disabled`，`usb0` `maximum-speed = "high-speed"`，确认小米 MIX 4 物理仅引出 USB 2.0，不支持 USB 3.0 与 Type-C 有线 DP Alt Mode 视频输出。
- **DTS & 内核改动**：
  - `sm8350-xiaomi-odin.dts`：`&usb_1_dwc3` 启用 `dr_mode = "otg"`、`usb-role-switch`、`role-switch-default-mode = "peripheral"`，恢复 `&usb_1_dwc3_hs` 指向 `&pmic_glink_hs_in`（同时消除 dtc 非双向端点警告）。
  - `scripts/odin-bringup.config`：内置 `CONFIG_EXFAT_FS=y`、`CONFIG_NTFS3_FS=y`、`CONFIG_USB_RTL8152=y`、`CONFIG_USB_ACM=y`、`CONFIG_HID_MULTITOUCH=y`（连同原有 `USB_STORAGE`/`VFAT`/`USB_HID`/`SND_USB_AUDIO`）。
- **真机验证**：`touch26`（`Linux odin 7.3.10 #48`）注册 `/sys/class/usb_role/a600000.usb-role-switch`（接入电脑时为 `device`，USB 串口正常，120Hz 冷启动直入）。
- 镜像：`out/odin-ubuntu-touch26-boot.img`（sha256 `0c8fab814d60511261caf5b0b045699ee79433be483edbf79316c318b32fb1a1`）。

### 13.9 休眠与待机功耗调优（2026-12-22）
- **CPU / WiFi / 存储现状确认**：三簇 CPU 均为 `schedutil` 且正常进入 `cpu-sleep-0-0`（PSCI 掉电深睡）；WiFi `wlp1s0` `Power save: on`；UFS `1d84000.ufshc` runtime PM `auto`。
- **持久化省电配置**：
  - `/etc/sysctl.d/99-odin-power.conf`：`vm.dirty_writeback_centisecs=1500`、`vm.dirty_expire_centisecs=3000`、`vm.laptop_mode=5`（降低 UFS 周期唤醒频率）。
  - `/etc/tmpfiles.d/10-odin-s2idle.conf` + `/etc/systemd/sleep.conf.d/10-odin-s2idle.conf`：开机即锁定 `/sys/power/mem_sleep` 为 `[s2idle]`。
  - 禁用并屏蔽无用桌面后台服务：`fwupd.service`（此前占 13% CPU）、`fwupd-refresh.timer`、`cups*`、`apport`、`whoopsie`、`kerneloops`。
  - GNOME 手机化电源策略：2 分钟自动变暗息屏（`idle-delay=120`、`idle-dim=true`）、电池下 5 分钟自动 `s2idle` 休眠（`sleep-inactive-battery-timeout=300`）、插电不休眠、短按电源键休眠/唤醒。
  - 加固 `serial-getty@ttyGS0`（`Restart=always`，`RestartSec=1`），避免 OTG 拔插后串口失联。
- **调优后状态**：待机电池温度 29.0°C，`gnome-shell` 空闲占用 ~7%，已 `sync`。

---

## 2026-12-22 — GNSS/GPS Live NMEA, Full IMS Registration (`VoLTE`/`VoNR`) & `ModemManager` IMS SMS Shim (`touch26`)

- **GNSS / GPS (`odin-gps-unlock.service` + `ModemManager` + `gnss-share` + GeoClue)**:
  - Root-caused `QMI_LOC_START` `GeneralError (46)`: SM8350 MPSS locks the GNSS engine by default until `qmicli -p -d qrtr://0 --loc-set-engine-lock=none` and `--loc-set-nmea-types=all` are applied (and session 0 must not be double-started).
  - Hardened `odin-gps-unlock.service` with a boot-time retry loop before `ModemManager`/`gnss-share`.
  - Verified `mmcli -m 0 --location-enable-gps-nmea`, `mmcli -m 0 --location-get`, and `/var/run/gnss-share.sock` streaming live multi-constellation NMEA (`$GPGSV`, `$GLGSV`, `$GAGSV`) with on-demand start/stop.
- **IMS Full Registration & 5G NR Coexistence**:
  - Verified QRTR service `770` (QMI IMS DCM) activating IMS PDN on QMAP `mux=2` alongside `ModemManager`'s 5G NR internet bearer (`qmapmux0.0`, `mux=1`, IPv4+IPv6) with zero conflict.
  - Confirmed full IMS registration (`enabled=1 registration=2 pdn=1 voip=2 rat=1`; `IMSA 0x0021` `VOIP=2`, `VT=2`, `USSD=2`).
- **`ModemManager` IMS SMS Preload Shim (`scripts/odin_ims_sms_shim.c`)**:
  - Built `/usr/local/lib/libodin-ims-sms.so` (loaded via `ModemManager.service.d/10-odin-ims-sms.conf`) to dynamically query `QMI_WMS 0x0048` (`GET_TRANSPORT_LAYER_INFO`) over QRTR and automatically set `sms_on_ims = 1` (TLV `0x13`) on `qmi_client_wms_raw_send` and `qmi_client_wms_send_ack` whenever SMS-over-IMS is registered.
  - Diagnosed China Unicom PS-only SMS limitation: without 2G/3G coverage, `SMS-over-IMS` requires the carrier `VoLTE-CU` MBN (`SMSoIP_UsagePolicy`); verified chunked `QMI_PDC 0x0026` loading into an isolated local EFS copy (`Status: Pending`), while `Pending -> Active` commit requires carrier `mcfg_refresh`. Restored read-only `rmtfs -r -P -s` for clean next boot.
