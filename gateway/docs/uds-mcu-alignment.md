# Gateway / MCU UDS alignment

The T527 Gateway is the central controller for one STM32 MCU. UDS performs
diagnostics and firmware update over fixed CAN identifiers.

Both endpoints use driftregion/iso14229 release 0.11.0
(commit 8a7eb23d6ab9d52f66ce36b07ba456613709c78e). The Gateway binds
UDSClient_t to the upstream UDS_TP_ISOTP_SOCK transport, and the MCU binds
UDSServer_t directly to the upstream UDSTpISOTpC_t transport. The Gateway
carries one recorded upstream patch for the shared ISO-TP flow-control profile
(`third_party/iso14229/UPSTREAM.md`). Product callbacks implement DID data,
SecurityAccess token verification, inactive-slot erase/write and reset.

## Transport and addressing

- Classic CAN, 11-bit normal addressing and 500 kbit/s.
- The Gateway sends at `0x601` and receives at `0x581`.
- The Gateway retains its 512-byte UDS buffers. The MCU uses the upstream
  4095-byte ISO-TP and UDS buffers; service-level limits remain unchanged.
  MCU Flow Control uses BS=8 and STmin=2 ms.
- SocketCAN delivers a complete ISO-TP PDU to the upstream UDS client.

## Standard timing and session behavior

- Initial and server timing is P2=50 ms, P2*=5000 ms; P2* is encoded in 10 ms
  units in a 0x10 response.
- The upstream client adopts valid P2/P2* values announced by the server.
- MCU S3Server is the upstream default 5100 ms. Upstream refreshes S3 for
  DiagnosticSessionControl and TesterPresent. Other services do not refresh it.
- The Gateway sends TesterPresent at 2000 ms intervals during long transfers.
- Upstream accepts successive valid 0x78 ResponsePending messages until a
  terminal response or a P2* / operation deadline. There is no project
  response-count limit.

## SecurityAccess

- The upstream server enforces its 1000 ms boot delay and 1000 ms delay after
  a failed key.
- A seed response after the level is already unlocked is the upstream
  two-byte zero seed. The Gateway treats any nonempty all-zero seed as already
  unlocked.
- A nonzero project seed is four bytes and is passed to the OP-TEE token
  provider. Token verification remains a product callback.

## Download behavior

The product sequence is:

1. 31 01 FF 00 starts inactive-slot erase.
2. 31 03 FF 00 polls the result; unavailable results return NRC 0x24, and a
   Flash failure returns 0x72.
3. 34 00 44 00 00 00 00 <size[4]> begins the transfer.
4. The server returns maxNumberOfBlockLength 258, allowing 256 payload bytes.
5. 0x36 transfers strict consecutive BSC values and 0x37 completes.

Per upstream behavior, a BSC mismatch returns NRC 0x24 and resets the upstream
transfer state. The Gateway does not retry a timed-out block. A new
erase/download sequence is required before continuing, which avoids writing a
block twice after an ambiguous timeout.

Standard NRC values are returned directly by the Gateway adapter. Product
code can inspect last_nrc for logging, but it does not translate a standard
NRC into a project-specific negative error.

Host coverage is in tests/test_uds_client.c, tests/test_transfer.c and
can/Tests/uds_server_host_test.c.
