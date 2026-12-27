# Canonical OTA execution

`ota_executor` is the Gateway's only OTA lifecycle owner:

```text
SWUpdate -> mcu-updater (complete memfd + byte count) -> ota_executor -> typed UDS
```

The updater receives one MCUboot image and opens ISO-TP with the fixed
`CAN_ID_UDS_REQUEST` and `CAN_ID_UDS_RESPONSE` macros. Before opening the session,
the update job checks the basic header format without extracting a version.
The transfer uses the received byte count and reads each block from the same memfd;
MCUboot remains the final authority for
signature, security counter, trailer, and boot decisions.

The executor owns programming-session entry, SecurityAccess, EraseMemory,
`0x34/0x36/0x37` transfer and the hard-reset request. It does not query the
active slot or running version. Until a per-update MCU result is available,
completion of transfer followed by a reset acknowledgement or timeout is logged
as `UNCONFIRMED`; the remote handler sends a final `NACK`, not a success `ACK`.

An ambiguous TransferData timeout is never retried as an individual block.
Recovery starts a new erase/download sequence from block sequence counter `0x01`.
