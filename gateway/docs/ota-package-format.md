# MCU update 包格式

单次更新的唯一 remote artifact 是 `image.bin`，内容从第一个字节开始就是
MCUboot 签名镜像，不包含额外前缀或内部容器。

SWUpdate 完成 SWU 签名和 artifact hash 校验后，才通过 Remote Handler 的
`INIT:size` / `DATA` 消息把镜像发送给 `mcu-updater`。接收上限为
128 KiB。接收端把当前事务顺序写入匿名 `memfd`，实际字节数与
声明长度完全一致后才启动更新。

网关在开启 UDS 会话前只读取前 32 字节，检查 MCUboot magic 和头长度，不提取版本。
MCUboot header、TLV、签名、安全计数器和 trailer 的最终校验仍由 MCU 完成。

| 事实 | 来源 |
| --- | --- |
| 本次接收长度 | Remote Handler `INIT:size` |
| `RequestDownload` 的 `image_size` | 成功写入 `memfd` 的累计字节数 |
| `TransferData` 的块数据 | 按协商块长度从同一个 `memfd` 读取 |

本项目不启用 SWUpdate `hardware-compatibility`。镜像适配约束由签名发布流程、
MCUboot header 检查和 MCU 侧最终校验共同承担。

传输完成和 MCU 复位不是升级成功凭据。MCU 尚未提供本次升级结果时，
网关记录 `UNCONFIRMED` 并回复最终 `NACK`。
