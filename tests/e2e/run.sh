#!/bin/bash
# usage: run.sh [container_tests.sh | bandwidth.sh]
set -e
root="$(cd "$(dirname "$0")/../.." && pwd)"
image=raw-tcp-e2e
script="${1:-container_tests.sh}"
docker build -q -t "$image" "$root/tests/e2e" >/dev/null

staging="$(mktemp -d)"
trap 'rm -rf "$staging"' EXIT
cp -R "$root/src" "$root/client" "$root/server" "$root/netcfg" "$root/tests" "$root/Makefile" "$staging"

docker run --rm --cap-add NET_ADMIN --cap-add SYS_ADMIN --security-opt systempaths=unconfined \
    -v "$staging":/src:ro "$image" timeout 600 bash "/src/tests/e2e/$script"
