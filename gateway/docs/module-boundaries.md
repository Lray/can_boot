# Gateway Module Boundaries

This workspace follows the architecture constraints in:

- `E:\T527\docs\2026-06-22-dual-thread-mcu-linux-workplan.md`

The gateway code must stay high-cohesion and low-coupling. Do not merge CAN,
ISO-TP, UDS, package parsing, transfer scheduling, and reporting into one large
implementation file.

## Shared Constants

Owner:

- `src/profile.h`

Responsibility:

- CAN IDs and bitrate
- ISO-TP defaults
- UDS timing
- UDS routine IDs
- transfer block sizes
- diagnostic DID IDs

Rules:

- Other modules read shared values from this header.
- Do not copy these constants into unrelated `.c` files.
- Shared protocol changes must be made in `E:\T527\docs` first.

## Byte-order Codec

Owner:

- `src/codec/byte_order.h`
- `src/codec/byte_order.c`

Responsibility:

- Encode and decode fixed-width unsigned integers in protocol byte order.

Rules:

- Protocol modules use this API instead of defining local byte-order helpers.
- This module contains no UDS, OTA, transport, or package policy.

## Shared Utility Primitives

Owner:

- `src/util/util.h`
- `src/util/util.c`

Responsibility:

- compiler-safe memory clearing for secrets and monotonic timing primitives.

Rules:

- This module is pure C with zero project dependencies.
- Other modules use these functions instead of defining local copies.

## SocketCAN Device Access

Owner:

- `src/transport/socketcan_raw.h`
- `src/transport/socketcan_raw.c`

Responsibility:

- Linux RAW SocketCAN open/bind/send/receive
- explicit classic CAN filter installation

Rules:

- This layer may include Linux SocketCAN headers.
- ISO-TP, UDS, package, and scheduler modules must not depend on RAW CAN frame
  structures unless they are explicitly implementing a RAW CAN tool.
- Hardware-specific device access stays here or in a future dedicated platform
  adapter file.

Current command-line user:

- `tools/smoke/raw_can_smoke.c` owns its own hex argument parsing and supplies
  explicit filters to this transport.

## ISO-TP Transport

Current owner:

- `../third_party/iso14229/iso14229.c` (`UDS_TP_ISOTP_SOCK`)
- `src/uds/uds_client.c` (open, reconnect, and failure cleanup)

Responsibility:

- Linux ISO-TP socket lifecycle for the product's physical link
- request/response CAN ID binding from `CAN_ID_UDS_REQUEST` /
  `CAN_ID_UDS_RESPONSE`
- flow-control options fixed by `shared/can_network.h` (BS=8, STmin=2 ms)
- transport send/receive primitives for UDS

Rules:

- UDS client code uses the upstream `UDSTp_t` boundary and must not open Linux
  sockets directly.
- The upstream flow-control values are patched to the product profile; the
  patch is recorded in `third_party/iso14229/UPSTREAM.md` and must be
  re-applied on upstream upgrades.
- The vendored patch mirrors the numeric profile because third-party sources
  must not include project headers; `shared/can_network.h` remains the
  authority.
- SocketCAN details stay below this layer.

## UDS Client

Owner:

- `src/uds/uds_client.h`
- `src/uds/uds_client.c`
- `../third_party/iso14229/iso14229.c`
- `../third_party/iso14229/iso14229.h`

Responsibility:

- bind the upstream `UDSClient_t` to the upstream `UDS_TP_ISOTP_SOCK` transport
- expose the typed services required by diagnosis and OTA
- enforce the updater-wide deadline and product response payload checks

Rules:

- UDS client binds the upstream `UDSTp_t` transport; it does not implement its
  own socket layer.
- P2/P2*, standard NRC, `0x78` and request state belong to upstream.
- OTA policy stays outside the vendored library and adapter.
- Vendored files carry only the recorded flow-control patch; gateway retry,
  package, and progress behavior stay outside.

## Security Access

Current owner:

- `src/security/security_access.h`
- `src/security/security_access.c`

Responsibility:

- request the MCU seed through the UDS client
- pass only the seed challenge to the dedicated token TA
- send the resulting token and report the unlock result

Rules:

- SecurityAccess orchestration must use `UdsClient`; it must not open CAN or
  ISO-TP sockets directly.
- Token construction and private-key handling stay in the dedicated TA;
  `src/security/security_token_tee.*` owns only the direct libteec session.
- This layer owns gateway-side client sequencing, not MCU-side SecurityAccess
  state or cryptographic policy.

## OTA Execution

The only OTA owner is:

- `src/ota/ota_executor.h`
- `src/ota/ota_executor.c`

Its transfer collaborator is:

- `src/ota/transfer.h`
- `src/ota/transfer.c`

`ota_executor` owns the complete OTA lifecycle and receives its UDS client and
SecurityAccess token issuer through `OtaExecutorConfig_t`.

Responsibility:

- `ota_executor` owns the complete OTA lifecycle: session entry, OTA-entry
  authorization, download preparation routine, `RequestDownload`, transfer,
  and reset. It does not infer update success from slots or versions.
- `transfer` starts and polls the MCU download-preparation routine, validates the
  subsequent `RequestDownload` response, and drives the already-authorized
  `0x36/0x37` transfer, enforcing byte count, block sequence, and the terminal
  state of one transfer session.

`transfer` owns the full image transfer and does not duplicate the executor
lifecycle.

Rules:

- Transfer borrows the completed `memfd` and received length. It reads one
  negotiated block at a time and neither copies the whole image nor closes the fd.
- Session entry, authorization, transfer and reset must not be exposed as
  a second flow.
- These modules depend on typed UDS operations and must not include SocketCAN
  or Linux ISO-TP headers.
- The retained host test is limited to sequential transfer behavior and typed
  UDS/transfer codec boundaries. Lifecycle acceptance is board/HIL evidence.

## Applications and Adapters

Linux process entry points and external-system adapters are kept outside the
protocol and domain library:

- `apps/mcu_updater/`: production image receiver and update-job service for
  `hawkBit -> SWUpdate Remote Handler -> ZeroMQ -> mcu-updater`. It uses libzmq
  directly for the REP endpoint and owns the bounded two-frame INIT/DATA
  transaction composed with the single `mcu_update_run_image()` application
  service.
- `src/security/security_token_tee.*`: direct libteec client for the dedicated
  SecurityAccess token TA; it verifies the provisioned public key and requests
  only the protocol-bound token command.

Applications and adapters may compose the lower layers, but the lower layers
must not depend on process-specific IPC, external services, or application
lifecycle details.

## Tool Boundary

Tools under `tools/` are typed transport/diagnostic probes. They must not
construct an OTA lifecycle or bypass `ota_executor`.

Current tools:

- `tools/smoke/raw_can_smoke.c`: RAW CAN send smoke.
- `tools/smoke/uds_smoke.c`: minimal UDS/DID smoke.

The MCU updater has no package descriptor; the signed MCUboot image is the only
package member, and the SecurityAccess token contract (seed-challenge
claims) lives in `shared/security_token_profile.h`.

## Production MCU Updater

Owner:

- `apps/mcu_updater/mcu_updater.c`

Application-service owner:

- `apps/mcu_updater/update_job.h`
- `apps/mcu_updater/update_job.c`

Responsibility:

- `mcu_updater.c` receives one SWUpdate-verified image through the
  SWUpdate 2019.11 Remote Handler wire contract and buffers only the current
  transaction in an anonymous file.
- Product-local paths, `awlink0`, and the Remote Handler endpoint are constants;
  the production process has no generic runtime option parser.
- `mcu_updater.c` receives the MCUboot image and invokes the update service.
- `mcu_update_run_image()` reads the first 32 bytes to check MCUboot magic and
  header length before opening ISO-TP. It passes the borrowed fd, received length
  and existing TA client to `ota_executor`. Authenticity and boot decisions
  remain with the MCU.
- The production process does not fork or execute a second OTA updater.
- The updater must not implement DDI, HTTP, SWU parsing/signature checking, or
  MCUboot boot policy; those belong to SWUpdate and MCUboot.

Rules:

- `mcu_updater.c` owns the ZeroMQ REP socket, two-frame INIT/DATA sequencing,
  announced-size bound, and transaction-local `memfd`. SWUpdate still verifies
  the signed SWU and MCUboot remains the final MCU authority.
- Lower layers must not depend on ZeroMQ or SWUpdate headers.
- The final installation ACK requires a result for this update from the MCU.
  Until that interface exists, the reset path logs `UNCONFIRMED` and replies
  `NACK`. Intermediate receive acknowledgements are unchanged.
