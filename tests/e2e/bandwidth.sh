#!/bin/bash
# our client/server vs curl on a shared link

source "$(dirname "$0")/network.sh"

SERVER_IP=10.10.3.10
WARM_UP=5
DURATION=20

# mbit, connections of each kind, queue ms
SETUPS=("10 1 50" "10 2 50" "10 4 50" "20 1 50" "20 2 50" "20 4 50" "20 1 20" "50 2 50")

stop() { # PROGRAM
    pkill -x "$1"
    while pgrep -x "$1" >/dev/null; do sleep 0.02; done
}

start_our_servers() {  # COUNT (one connection each)
    local i
    for i in $(seq "$1"); do
        on server /work/server/run-server -p $((8100 + i)) -d /www 2>/tmp/server$i.err &
    done
    for i in $(seq "$1"); do
        until grep -qs Listening /tmp/server$i.err; do sleep 0.02; done
    done
}

total_bytes() { # FILE...
    stat -c %s "$@" | awk '{ sum += $1 } END { print sum + 0 }'
}

measure() { # MBIT COUNT QUEUE_MS
    on r2 tc qdisc replace dev link_d root tbf rate "$1mbit" burst 5000 latency "$3ms"
    rm -f /tmp/ours* /tmp/curl* /tmp/server*
    start_our_servers "$2"

    local i
    for i in $(seq "$2"); do
        on client /work/client/run-client http://$SERVER_IP:$((8100 + i))/huge.bin -o /tmp/ours$i 2>/dev/null &
        on client curl -s -o /tmp/curl$i http://$SERVER_IP:9000/huge.bin &
    done

    sleep $WARM_UP
    local ours curl
    ours=$(total_bytes /tmp/ours*)
    curl=$(total_bytes /tmp/curl*)
    sleep $DURATION
    ours=$(($(total_bytes /tmp/ours*) - ours))
    curl=$(($(total_bytes /tmp/curl*) - curl))

    awk -v mbit="$1" -v count="$2" -v queue="$3" -v ours="$ours" -v curl="$curl" -v s=$DURATION 'BEGIN {
        printf "%2d Mbit/s, %d of each, %d ms queue: ours %5.2f Mbit/s, curl %5.2f Mbit/s, our share %.0f%%\n",
               mbit, count, queue, ours * 8 / s / 1e6, curl * 8 / s / 1e6, 100 * ours / (ours + curl) }'

    stop curl
    stop client_app
    stop server_app
}

build_programs
build_network
mkdir /www && truncate -s 2G /www/huge.bin
on server python3 -m http.server 9000 -d /www >/dev/null 2>&1 &
until on client curl -s -o /dev/null http://$SERVER_IP:9000/; do sleep 0.1; done
on client tc qdisc add dev lan_a root netem delay 10ms limit 10000

for setup in "${SETUPS[@]}"; do measure $setup; done 2>/dev/null
