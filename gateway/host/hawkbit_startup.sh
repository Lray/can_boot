#!/bin/sh
set -eu

HAWKBIT_CONTAINER=hawkbit
HAWKBIT_UI_CONTAINER=hawkbit-ui

fail()
{
    printf '%s\n' "hawkbit startup: $1" >&2
    exit 1
}

command -v docker >/dev/null 2>&1 || fail 'docker is unavailable'
command -v curl >/dev/null 2>&1 || fail 'curl is unavailable'
docker info >/dev/null 2>&1 || fail 'Docker daemon is unavailable'

for container in "$HAWKBIT_CONTAINER" "$HAWKBIT_UI_CONTAINER"; do
    docker container inspect "$container" >/dev/null 2>&1 ||
        fail "required container does not exist: $container"
    [ "$(docker inspect --format '{{.State.Running}}' "$container")" = true ] ||
        docker start "$container" >/dev/null
done

attempt=0
while [ "$attempt" -lt 60 ]; do
    if curl -fsS -o /dev/null http://127.0.0.1:18080/ &&
       curl -fsS -o /dev/null http://127.0.0.1:8088/login; then
        printf '%s\n' 'hawkbit startup: services are ready'
        printf '%s\n' 'Windows management UI: http://localhost:8088/'
        printf '%s\n' 'Windows API/Swagger:  http://localhost:18080/swagger-ui/index.html'
        exit 0
    fi
    attempt=$((attempt + 1))
    sleep 1
done

docker ps --filter "name=^/${HAWKBIT_CONTAINER}$" --filter "name=^/${HAWKBIT_UI_CONTAINER}$"
fail 'containers started but HTTP endpoints did not become ready'
