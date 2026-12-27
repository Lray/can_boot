# iso14229 source provenance

- Upstream: <https://github.com/driftregion/iso14229>
- Release: `0.11.0`
- Source commit: `8a7eb23d6ab9d52f66ce36b07ba456613709c78e`
- License: MIT (`LICENSE`)

`iso14229.h` is byte-identical to the two-file upstream release.

`iso14229.c` carries one local patch: `LinuxSockBind()` flow-control options
(lines 3599-3600) use the product ISO-TP profile BS=8 / STmin=2 ms instead of
upstream's BS=16 / STmin=3 ms, because the kernel rejects `CAN_ISOTP_RECV_FC`
after `bind()`. The patched block is compiled only when `UDS_TP_ISOTP_SOCK`
is enabled; the MCU build uses `UDS_TP_ISOTP_C`. No other changes are applied.
Project transport bindings and UDS business policy belong outside this
directory.
