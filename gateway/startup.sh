#!/bin/sh
set -eu

BASE_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
RUNTIME_DIR=/run/mcu-update
REMOTE_HANDLER_DIR=$RUNTIME_DIR/remote-handler
CONFIG_FILE=$BASE_DIR/config/hawkbit.conf
TRUST_KEY=$BASE_DIR/trust/swu-public.pem
TA_UUID=724b12aa-6e74-4779-bf3a-1580a076fed3
TA_SOURCE=$BASE_DIR/ta/$TA_UUID.ta
UPDATER=$BASE_DIR/bin/mcu-updater
TEE_SUPPLICANT_SOURCE=$BASE_DIR/bin/tee-supplicant
LIBTEEC_SOURCE=$BASE_DIR/lib/libteec.so.1.0.0
SWUPDATE_LAUNCHER=$BASE_DIR/scripts/swupdate-suricatta
SWUPDATE_RESTART=$BASE_DIR/swupdate-restart.sh
UPDATER_PID=
SWUPDATE_PID=
TEE_PID=
TEE_STARTED=0

fail()
{
    printf '%s\n' "gateway startup: $1" >&2
    exit 1
}

require_file()
{
    [ -f "$1" ] && [ ! -L "$1" ] || fail "required file is missing or unsafe: $1"
}

cleanup()
{
    trap - EXIT INT TERM HUP
    [ -z "$SWUPDATE_PID" ] || kill "$SWUPDATE_PID" 2>/dev/null || true
    [ -z "$UPDATER_PID" ] || kill "$UPDATER_PID" 2>/dev/null || true
    if [ "$TEE_STARTED" -eq 1 ] && [ -n "$TEE_PID" ]; then
        kill "$TEE_PID" 2>/dev/null || true
    fi
    rm -f "$RUNTIME_DIR/swupdate.pid" "$RUNTIME_DIR/mcu-updater.pid"
}

[ "$(id -u)" -eq 0 ] || fail 'must run as root'
command -v install >/dev/null 2>&1 || fail 'install is unavailable'
command -v flock >/dev/null 2>&1 || fail 'flock is unavailable'
command -v wget >/dev/null 2>&1 || fail 'wget is unavailable'
[ -x /sbin/swupdate ] || fail '/sbin/swupdate is unavailable'
[ -x /usr/sbin/fw_printenv ] || fail '/usr/sbin/fw_printenv is unavailable'
[ -e /dev/tee0 ] || fail '/dev/tee0 is unavailable'
[ -e /dev/teepriv0 ] || fail '/dev/teepriv0 is unavailable'

require_file "$CONFIG_FILE"
require_file "$TRUST_KEY"
require_file "$TA_SOURCE"
require_file "$UPDATER"
require_file "$TEE_SUPPLICANT_SOURCE"
require_file "$LIBTEEC_SOURCE"
require_file "$SWUPDATE_LAUNCHER"
require_file "$SWUPDATE_RESTART"

install -d -m 0750 "$RUNTIME_DIR" "$REMOTE_HANDLER_DIR"
exec 9>"$RUNTIME_DIR/startup.lock"
flock -n 9 || fail 'another gateway startup instance is active'
trap cleanup EXIT INT TERM HUP

install -d -m 0755 /lib/optee_armtz /usr/libexec/mcu-update
install -m 0444 "$TA_SOURCE" "/lib/optee_armtz/$TA_UUID.ta"
install -m 0755 "$TEE_SUPPLICANT_SOURCE" /usr/sbin/tee-supplicant
install -m 0644 "$LIBTEEC_SOURCE" /usr/lib/libteec.so.1.0.0
ln -sf libteec.so.1.0.0 /usr/lib/libteec.so.1
install -m 0755 "$SWUPDATE_LAUNCHER" /usr/libexec/mcu-update/swupdate-suricatta
install -m 0755 "$SWUPDATE_RESTART" /usr/libexec/mcu-update/swupdate-restart

set -a
. "$CONFIG_FILE"
set +a
: "${HAWKBIT_SERVER_URL:?HAWKBIT_SERVER_URL is required}"
: "${HAWKBIT_TENANT:?HAWKBIT_TENANT is required}"
: "${HAWKBIT_TARGET_ID:?HAWKBIT_TARGET_ID is required}"
: "${HAWKBIT_TARGET_TOKEN:?HAWKBIT_TARGET_TOKEN is required}"
SWUPDATE_TRUST_KEY=$TRUST_KEY
export SWUPDATE_TRUST_KEY

if tee_pid=$(pidof tee-supplicant 2>/dev/null); then
    TEE_PID=${tee_pid%% *}
else
    /usr/sbin/tee-supplicant >>"$RUNTIME_DIR/tee-supplicant.log" 2>&1 &
    TEE_PID=$!
    TEE_STARTED=1
    sleep 1
    kill -0 "$TEE_PID" 2>/dev/null || fail 'tee-supplicant failed to start'
fi

"$UPDATER" >>"$RUNTIME_DIR/mcu-updater.log" 2>&1 &
UPDATER_PID=$!
printf '%s\n' "$UPDATER_PID" >"$RUNTIME_DIR/mcu-updater.pid"

attempt=0
while [ "$attempt" -lt 30 ]; do
    [ -S "$REMOTE_HANDLER_DIR/image-install" ] && break
    kill -0 "$UPDATER_PID" 2>/dev/null || fail 'mcu-updater exited before opening the Remote Handler endpoint'
    attempt=$((attempt + 1))
    sleep 1
done
[ -S "$REMOTE_HANDLER_DIR/image-install" ] || fail 'Remote Handler endpoint did not become ready'

wget -q -T 10 -O /dev/null "$HAWKBIT_SERVER_URL" ||
    fail "HawkBit is unreachable through the existing network: $HAWKBIT_SERVER_URL"

printf '%s\n' 'gateway startup: OP-TEE and mcu-updater are ready'
printf '%s\n' "gateway startup: HawkBit is reachable at $HAWKBIT_SERVER_URL"

while :; do
    /usr/libexec/mcu-update/swupdate-suricatta &
    SWUPDATE_PID=$!
    printf '%s\n' "$SWUPDATE_PID" >"$RUNTIME_DIR/swupdate.pid"

    while kill -0 "$SWUPDATE_PID" 2>/dev/null; do
        kill -0 "$UPDATER_PID" 2>/dev/null || fail 'mcu-updater terminated'
        sleep 2
    done

    if wait "$SWUPDATE_PID"; then
        swupdate_status=0
    else
        swupdate_status=$?
    fi
    SWUPDATE_PID=
    rm -f "$RUNTIME_DIR/swupdate.pid"
    [ "$swupdate_status" -ne 2 ] || fail 'SWUpdate configuration is invalid'
    sleep 2
done
