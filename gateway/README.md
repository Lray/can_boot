# MCU Secure Updater

面向 T527 Linux 与单个 STM32U5 MCU 的安全升级组件。生产链路由
hawkBit/SWUpdate 验证发布包，`mcu-updater` 接收原始 MCUboot 签名镜像，
通过 SocketCAN/ISO-TP/UDS 完成升级；MCUboot 负责签名、安全计数器、A/B
启动和回滚裁决。

通信使用 `shared/can_network.h` 中无参数的固定宏：

| 用途 | CAN ID |
| --- | --- |
| Gateway UDS request | `CAN_ID_UDS_REQUEST` (`0x601`) |
| MCU UDS response | `CAN_ID_UDS_RESPONSE` (`0x581`) |
| MCU heartbeat | `CAN_ID_HEARTBEAT` (`0x701`) |

## 架构边界

- `src/transport/`：RAW SocketCAN 传输；ISO-TP 由上游 `UDS_TP_ISOTP_SOCK` 承担。
- `src/uds/`：上游 `driftregion/iso14229` client 的产品适配。
- `src/security/`：SecurityAccess 编排与 OP-TEE token 交互。
- `src/ota/`：按协商块长度从 `memfd` 读取并发送镜像，传输结束后请求复位；复位不等于本次升级成功。
- `apps/mcu_updater/`：收齐 SWUpdate Remote Handler 镜像，检查基本头格式，将 `memfd` 和实收长度交给 OTA 流程。
- `tools/smoke/`：板端传输与诊断探针，不复制生产 OTA 流程。

## 构建

Host 构建：

```bash
cmake -S . -B build-host -DBUILD_TESTING=OFF -DENABLE_SWUPDATE_BRIDGE=OFF
cmake --build build-host -j
```

T527 AArch64 构建：

```bash
SDK_BUILDROOT=/home/lirui/work/t527/MYD-LT527/out/t527/myd_lt527_emmc/buildroot/buildroot
LINUX_UAPI=/home/lirui/work/t527/MYD-LT527/out/t527/kernel/build/usr/include
TEE_DEVKIT=/home/lirui/work/t527/MYD-LT527/platform/allwinner/security/optee/plat/arm-plat-sun55iw3p1/export-ca
cmake -S . -B build-target \
  -DCMAKE_C_COMPILER="${SDK_BUILDROOT}/host/bin/aarch64-none-linux-gnu-gcc" \
  -DCMAKE_SYSROOT="${SDK_BUILDROOT}/staging" \
  -DLINUX_UAPI_INCLUDE_DIR="${LINUX_UAPI}" \
  -DENABLE_SWUPDATE_BRIDGE=ON \
  -DZMQ_INCLUDE_DIR="${SDK_BUILDROOT}/staging/usr/include" \
  -DZMQ_LIBRARY="${SDK_BUILDROOT}/staging/usr/lib/libzmq.so" \
  -DTEE_INCLUDE_DIR="${TEE_DEVKIT}/include" \
  -DTEE_LIBRARY="${TEE_DEVKIT}/exportlib/libteec.so.1"
cmake --build build-target -j --target mcu-updater
```

## 部署与运行

生产系统仅部署 `mcu-updater.service` 作为 MCU 升级常驻进程。它依赖
`tee-supplicant`，通过 `libteec` 请求专用 TA 签发 SecurityAccess token。

```powershell
.\scripts\deploy_mcu_update_systemd_adb.ps1 <release arguments>
```

Remote Handler endpoint 为 `image-install`。每次事务仅存在于匿名 `memfd`，
不会在 Linux 文件系统中创建内部升级包目录。

真实 OTA 的 COSE/CWT token 只能由 OP-TEE TA 根据当前 MCU seed 即时生成。
禁止把 token、seed、private key 或原始 SecurityAccess 帧写入日志、证据包或仓库。

## 固定协议参数

| 参数 | 值 |
| --- | --- |
| Classic CAN bitrate | `500000` |
| Heartbeat payload | DLC=`1`，`DATA[0]=0x05`，周期 `1000 ms` |
| MCU offline 判定 | 超过 `3000 ms` 未收到有效 heartbeat |
| ISO-TP | `BS=8`，`STmin=2 ms` |
| TransferData payload | `256 bytes` |
| maxNumberOfBlockLength | `258` |
| RequestDownload | `34 00 44 <offset[4]> <size[4]>` |

共享常量以 `shared/can_network.h`、`shared/uds_protocol.h` 和
`src/profile.h` 为准。
