# Gateway CAN Bring-Up Checklist

## RAW CAN

- Configure `awlink0` for classic CAN at `500000` bps.
- Verify heartbeat `0x701#05` every `1000 ms`.
- Verify request traffic on `0x601` and MCU response traffic on `0x581`.
- Require `ERROR-ACTIVE`, zero bus-off count, and stable error counters.

## ISO-TP and minimal UDS

- Verify single-frame and multi-frame traffic with `BS=8`, `STmin=2 ms`.
- Verify positive `0x10 02` and `0x3E 00` responses.
- Verify `0x22` reads for `0xF1F0` through `0xF1F4`.
- Verify an unsupported DID such as `0xFFFF` returns the expected negative response.

## OTA integration

```text
SWUpdate -> mcu-updater -> mcu_update_run_image -> ota_executor
```

- Require `mcu-updater.service` to be active.
- Verify EraseMemory start/result, `0x34`, sequential `0x36`, and `0x37`.
- Verify a malformed or wrongly signed image is rejected by MCUboot after reset.
- Verify failed confirmation rolls back to the previous slot.
- Confirm transport code, UDS policy, package parsing, and OTA scheduling remain
  separate modules.
