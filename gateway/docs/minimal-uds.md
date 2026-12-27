# Gateway UDS client

The Gateway is the central controller for the MCU. It acts as the UDS client
over the product's fixed ISO-TP CAN identifiers.

The UDS protocol engine is driftregion/iso14229 release 0.11.0,
commit 8a7eb23d6ab9d52f66ce36b07ba456613709c78e. Source provenance and the
single local flow-control patch are recorded in
[third_party/iso14229/UPSTREAM.md](../../third_party/iso14229/UPSTREAM.md).

src/uds/uds_client.c is the product adapter. It binds the upstream
`UDSClient_t` state machine to the upstream `UDS_TP_ISOTP_SOCK` transport and
exposes the services used by the node-update flow:

- 0x10 DiagnosticSessionControl
- 0x11 ECUReset
- 0x22 ReadDataByIdentifier
- 0x27 SecurityAccess
- 0x31 RoutineControl
- 0x34/0x36/0x37 download transfer
- 0x3E TesterPresent

P2/P2* negotiation, response validation, standard NRC values and
0x78 ResponsePending are handled by upstream. The adapter adds the
operation-wide updater deadline, validates project DID/routine payloads and
keeps the update profile outside the vendored files. The only local change to
the vendored library is the ISO-TP flow-control patch recorded in
`third_party/iso14229/UPSTREAM.md`.

Host validation is in tests/test_uds_client.c. It verifies negotiated timing,
exact NRC propagation, multiple 0x78 responses, DID validation,
SecurityAccess, download/transfer/exit and transport failure handling.

Board validation remains:

    cd /opt/can-ota-gateway
    ./scripts/verify_uds.sh awlink0 .

The test must address the selected MCU node, pass the supported DID reads and
leave the CAN link ERROR-ACTIVE with stable error counters.
