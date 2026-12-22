# Mainline Linux for Xiaomi MIX 4 (`odin`, Qualcomm SM8350)

Mainline **Linux 7.3.10 + Ubuntu 26.04.1 ARM64 (GNOME)** bring-up for **Xiaomi MIX 4 (`odin` / `K8`, Snapdragon 888+ / SM8350)**.

> **Boot method**: Stock Qualcomm ABL (`fastboot boot` Android Boot Image, EL1) → custom initramfs → Ubuntu 26.04.1 rootfs on `/dev/sda35`. No bootloader / GPT / `boot_a` modification is required for testing.
>
> **Firmware notice**: This repository contains **zero proprietary vendor firmware blobs**. All required Qualcomm/Xiaomi firmware (`adsp`, `modem`, `slpi`, `cdsp`, `ipa_fws`, `vpu20_4v`, `WCN6855`, `a660_zap`, etc.) must be extracted read-only from your own device's stock partitions.

---

## Hardware Adaptation Status

### Working (Verified on Real Device)

| Subsystem | Hardware / Driver | Status | Notes |
| --- | --- | --- | --- |
| SoC / CPU / Thermal | SM8350 / Kryo 680, 30+ thermal zones | Working | `cpu-thermal` + `lm-sensors` + GNOME Resources CPU temp |
| Storage | UFS (`/dev/sda35`) | Working | Ubuntu 26.04.1 ext4 rootfs |
| Display | Xiaomi K8 AMOLED DSI + DPU (`panel-xiaomi-k8`) | Working | 1080×2400 Wayland GNOME, **120Hz / 90Hz / 60Hz** dynamic refresh, backlight & auto-brightness |
| GPU (3D) | Adreno 660 (Mesa 26.0.8 Turnip Vulkan 1.3 / Freedreno GL 4.6) | Working | Added `gpu_busy_percent`, `mem_info_vram_*`, `adreno` hwmon (temp + freq) |
| Video Decode / Encode | Qualcomm Iris VPU (`qcom-iris`, `/dev/video0`, `/dev/video1`) | Working | Verified H.264 / HEVC / VP9 hardware decode via FFmpeg & GStreamer |
| Touchscreen | FocalTech SPI (`odin-fts-spi`) | Working | Custom mainline SPI driver, GNOME touch works |
| Audio (Playback & Mic) | ADSP + LPASS + CS35L41 dual amp + WCD938x + PipeWire UCM2 | Working | Dual speakers (`S16LE`), earpiece, Type-C analog headphones, bottom/top/headset 3-mic UCM2 & Bluetooth A2DP verified |
| Wi-Fi | Qualcomm WCN6855 (`ath11k_pci`) | Working | `wlp1s0` auto-load, scan & connect |
| Bluetooth | Qualcomm WCN6855 (`hci_qca`) | Working | `hci0` UP RUNNING |
| Cellular 4G/5G Data & IMS | MPSS + IPA (SPI 654 fix) + QMAP (`qmapmux0.0`) + ModemManager + QRTR 770 IMS DCM | Working | 5G NR / 4G IPv4+IPv6 data + full IMS registration (`VoLTE`/`VoNR` `registration=2 pdn=1 voip=2`) verified on `touch26` |
| GNSS / GPS | QMI LOC + `odin-gps-unlock.service` + ModemManager + `gnss-share` + GeoClue | Working | SM8350 GPS engine unlocked (`loc-set-engine-lock=none`); live multi-constellation NMEA (`$GPGSV`/`$GLGSV`/`$GAGSV`) verified via `/var/run/gnss-share.sock` |
| USB-C / OTG / Power | Type-C UCSI / FSA4480 / PMIC GLINK battmgr / `dwc3` OTG dual-role | Working | OTG host/peripheral role switch (`exFAT`/`NTFS3`/`USB_STORAGE`/`RTL8152`/`SND_USB_AUDIO`), USB serial gadget, battery & charging status |
| Keys / RTC / Sleep | `pon_pwrkey`, `pon_resin`, `gpio-keys`, `pmk8350_rtc`, `s2idle` | Working | Power, Volume Up/Down, Hall switch, `s2idle` suspend/resume & power-button wake verified |
| DSP Remoteprocs | ADSP, MPSS, SLPI, CDSP | Working | All 4 remoteprocs running; `Snapdragon Sensor Core` QRTR service active |
| FastRPC | `qcom,fastrpc` | Working | `/dev/fastrpc-{adsp,cdsp,cdsp-secure,sdsp}` |
| NFC | NXP SN1x0 (`nxp-nci_i2c`) + `odin-nfc-scan` | Working | `/sys/class/nfc/nfc0` `DEV_UP` + `START_POLL` verified (MIFARE/FeliCa/ISO14443/ISO15693) |
| Flash LED | PM8350C Flash (`leds-qcom-flash`) | Working | `/sys/class/leds/white:flash` (`max_brightness=255`) |
| Camera PMIC | Qualcomm PM8008 (`qcom-pm8008`) | Working | 7 LDO regulators registered |
| IR Blaster | SPI IR LED (`ir-spi`) | Working | `/dev/lirc0` (`/sys/class/rc/rc0`), 38 kHz raw TX verified on `touch21` |
| Linear Haptics | Awinic AW8697 (`drivers/aw8697.c`) | Working | Custom mainline `input-ff` driver (`chipid=0x97`, `/dev/input/event0`), vibration verified on `touch21` |
| SLPI Sensors (Accel / ALS / Compass) | `hexagonrpcd 0.5.0` + `libssc 0.4.3` + patched `iio-sensor-proxy 3.9` | Working | Auto-rotation (with claim-race fix & mount matrix), GNOME auto-brightness, and compass verified |
| Waydroid (Android 13) | `binderfs` + `PSI` + `FUSE` + `OverlayFS` + `IP_MULTIPLE_TABLES` + `nftables` | Working | Full Android 13 UI, native `netd` policy routing, audio & Bilibili HD verified |

### Not Yet Supported / Known Limitations

| Subsystem | Details |
| --- | --- |
| Cameras (Front UDC + Rear Triple) | `qcom,cam-sensor` / OIS / actuator; mainline `camss` lacks SM8350 support |
| In-Display Fingerprint | Goodix optical sensor (`goodix,fingerprint`), proprietary TEE protocol |
| UWB | NXP SR100 (`nxp,sr100`), no mainline driver |
| VoLTE / IMS SMS (Carrier MBN) | IMS full registration (`voip=2, vt=2, ussd=2`) works and `libodin-ims-sms.so` dynamically injects `sms_on_ims` when `WMS 0x0048` is registered; on PS-only China Unicom without 2G/3G, activating the `VoLTE-CU` MBN (`Pending -> Active`) requires carrier `mcfg_refresh` commit |
| Wireless / 120W Proprietary Fast Charge | Standard USB-C charging works; Xiaomi proprietary fast/wireless charge protocols not adapted |
| Hardware Virtualization (KVM) | ABL boots kernel in `EL1` (`CPU: All CPU(s) started at EL1`); no `/dev/kvm` without bootloader/EL2 changes (containers & QEMU TCG work) |

---

## Repository Structure

- [`kernel-patches/linux-7.3.10-xiaomi-odin.patch`](kernel-patches/linux-7.3.10-xiaomi-odin.patch) — Complete unified patch against vanilla Linux 7.3.10 (38 modified files + 5 new files)
- [`dts/sm8350-xiaomi-odin.dts`](dts/sm8350-xiaomi-odin.dts) — Board Device Tree for Xiaomi MIX 4 (`odin`)
- [`drivers/`](drivers/) — Standalone copies of new mainline drivers (`panel-xiaomi-k8.c`, `odin-fts-spi.c`, `aw8697.c`)
- [`config/odin-bringup.config`](config/odin-bringup.config) — Kernel Kconfig overlay
- [`rootfs-overlay/`](rootfs-overlay/) — ALSA UCM2 (`MIX4-HiFi.conf`), systemd services (`ipa-load`, `iris-load`, `qcom-modem`, `qcom-dsp`, `odin-extra-mods`), and helper scripts (`qcom-sim-provision.py`, `load-iris.sh`, `load-extra-mods.sh`)
- [`scripts/`](scripts/) — Boot image packing (`make_abl_dtb.py`, `pack_odin_boot.py`), rootfs prep, and USB serial helper tools
- [`docs/PROGRESS.md`](docs/PROGRESS.md) — Detailed chronological bring-up log and verification notes

---

## Quick Build Outline

```bash
# 1. Extract vanilla Linux 7.3.10 and apply patch
tar -xf linux-7.3.10.tar.xz
cd linux-7.3.10
patch -p1 < ../kernel-patches/linux-7.3.10-xiaomi-odin.patch

# 2. Configure with defconfig + odin-bringup.config
make ARCH=arm64 LLVM=1 defconfig
./scripts/kconfig/merge_config.sh -m .config ../config/odin-bringup.config
make ARCH=arm64 LLVM=1 olddefconfig

# 3. Build Image, DTB, and modules
make ARCH=arm64 LLVM=1 -j$(nproc) Image qcom/sm8350-xiaomi-odin.dtb modules
```
