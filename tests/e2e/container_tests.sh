#!/bin/bash

source "$(dirname "$0")/network.sh"

SERVER_IP=10.10.3.10
PYTHON_FILES=http://$SERVER_IP:9000
PYTHON_SPECIAL=http://$SERVER_IP:9001  # test_server.py
OURS=http://$SERVER_IP:8080
E2E=/work/tests/e2e
OUT=/tmp/download

passed=0
failed=0

check() { # NAME ACTUAL EXPECTED
    if [ "$2" = "$3" ]; then
        passed=$((passed + 1))
        echo "PASS $1"
    else
        failed=$((failed + 1))
        echo "FAIL $1: got '$2', expected '$3'"
    fi
}

our_client() { on client /work/client/run-client "$@" 2>/dev/null; }
run_curl()   { on client curl -s -m 20 --path-as-is "$@"; }
http_status() { run_curl -o /dev/null -w '%{http_code}' "$@"; }
checksum()   { md5sum < "$1"; }

check_download() { # NAME: compares the last download with the original
    check "$1: content" "$(checksum $OUT)" "$(checksum /www/big.bin)"
}

check_our_client() { # NAME URL: expects a complete, intact download of big.bin
    rm -f $OUT
    our_client "$2" -o $OUT
    check "$1: exit code" $? 0
    check_download "$1"
}

create_files() {
    mkdir -p /www/sub
    echo '<h1>hi</h1>' | tee /www/index.html >/www/sub/index.html
    head -c 1000000 /dev/urandom >/www/big.bin
    head -c 50000 /www/big.bin >/www/medium.bin
    : >/www/empty.txt
}

start_servers() {
    on server python3 -m http.server 9000 -d /www >/dev/null 2>&1 &
    on server python3 $E2E/test_server.py 9001 /www/big.bin >/dev/null 2>&1 &
    on server /work/server/run-server -p 8080 -d /www --log /tmp/server.log 2>/tmp/server.err &

    local url
    for url in $PYTHON_FILES $PYTHON_SPECIAL; do
        until run_curl -o /dev/null $url/; do sleep 0.1; done
    done
    until grep -q Listening /tmp/server.err; do sleep 0.05; done
}

hops() { # FROM TO
    on "$1" traceroute -n -q1 -w2 "$2" | awk 'NR > 1 { print $2 }' | xargs
}

test_network() {
    local from to unreachable=""
    for from in client r1 r2 server; do
        for to in 10.10.1.10 10.10.1.1 10.10.2.1 10.10.2.2 10.10.3.1 10.10.3.10; do
            on $from ping -c1 -W2 $to >/dev/null 2>&1 || unreachable+="$from->$to "
        done
    done
    check "network: every machine reaches every address" "$unreachable" ""

    # r2 replies from its link D address
    check "network: client to server goes through r1" \
        "$(hops client $SERVER_IP)" "10.10.1.1 10.10.4.1 10.10.3.10"
    check "network: server to client skips r1" \
        "$(hops server 10.10.1.10)" "10.10.3.1 10.10.1.10"
}

test_client() {
    check_our_client "client: Content-Length" $PYTHON_FILES/big.bin
    check_our_client "client: chunked" $PYTHON_SPECIAL/chunked
    check_our_client "client: body ends at close" $PYTHON_SPECIAL/close
    check_our_client "client: 100 Continue first" $PYTHON_SPECIAL/continue

    # Linux may merge packets before we see them
    on server ethtool -K lan_c tso on gso on >/dev/null 2>&1
    on client ethtool -K link_d gro on >/dev/null 2>&1
    check "client: GRO is on" "$(on client ethtool -k link_d | awk '/^generic-receive-offload/ { print $2 }')" on
    check_our_client "client: merged packets" $PYTHON_FILES/big.bin
    on client ethtool -K link_d gro off >/dev/null 2>&1
    on server ethtool -K lan_c tso off gso off >/dev/null 2>&1

    our_client $PYTHON_FILES/missing -o $OUT
    check "client: 404 exit code" $? 1
    our_client $PYTHON_SPECIAL/truncated -o $OUT
    check "client: truncated body exit code" $? 2
    our_client http://$SERVER_IP:9999/
    check "client: connection refused exit code" $? 2

    our_client $PYTHON_FILES/big.bin -o /dev/full
    check "client: disk full exit code" $? 2
    our_client $PYTHON_FILES/big.bin >/dev/full
    check "client: stdout full exit code" $? 2

    local start=$SECONDS
    our_client http://192.0.2.1/
    check "client: no route exit code" $? 2
    check "client: no route fails at once" $((SECONDS - start < 3)) 1
}

test_server() {
    run_curl -o $OUT $OURS/big.bin
    check_download "server: curl"
    on client wget -q -T 20 -t 1 -O $OUT $OURS/big.bin
    check_download "server: wget"

    check "server: /"               "$(http_status $OURS/)" 200
    check "server: directory"       "$(http_status $OURS/sub)" 200
    check "server: query string"    "$(http_status "$OURS/index.html?a=/../")" 200
    check "server: empty file"      "$(http_status $OURS/empty.txt)" 200
    check "server: missing file"    "$(http_status $OURS/missing)" 404
    check "server: parent path"     "$(http_status $OURS/../etc/passwd)" 403
    check "server: unknown method"  "$(http_status -X DELETE $OURS/)" 501
    check "server: malformed line"  "$(http_status -X 'GET x' $OURS/)" 400

    local head_length
    head_length=$(run_curl -I $OURS/big.bin | tr -d '\r' | awk '/Content-Length/ { print $2 }')
    check "server: HEAD length" "$head_length" 1000000
    check "server: one RST rule" "$(on server iptables -S OUTPUT | grep -c RST)" 1

    local scenario
    for scenario in half_request tiny_window lost_window_update; do
        check "server: $scenario" "$(on client python3 $E2E/awkward_client.py $scenario 2>&1 | tail -1)" ok
    done
    run_curl -o $OUT $OURS/big.bin
    check_download "server: still works afterwards"
}

test_our_client_with_our_server() {
    rm -f $OUT
    our_client $OURS/big.bin -o $OUT --log /tmp/client.log
    check "both: exit code" $? 0
    check_download "both"
}

test_log_format() {
    local address='[0-9.]+:[0-9]+'
    local line="^(SEND|RECV) $address > $address ttl=[0-9]+ id=[0-9]+ seq=[0-9]+ ack=[0-9]+"
    line+=" flags=0x[0-9a-f]{2} win=[0-9]+ len=[0-9]+ mss=([0-9]+|-)$"
    check "log: has lines" "$([ -s /tmp/client.log ] && [ -s /tmp/server.log ] && echo yes)" yes
    check "log: malformed lines" "$(cat /tmp/client.log /tmp/server.log | grep -vcE "$line")" 0
}

test_lossy_network() {
    if ! on r2 tc qdisc add dev link_d root netem delay 5ms loss 2% reorder 10% ||
       ! on client tc qdisc add dev lan_a root netem delay 5ms loss 2%; then
        echo "SKIP lossy network: this kernel does not support netem"
        return
    fi
    local attempt
    for attempt in 1 2 3; do
        check_our_client "lossy: both, attempt $attempt" $OURS/big.bin
    done
    run_curl -o $OUT $OURS/big.bin
    check_download "lossy: curl from our server"
    our_client $PYTHON_FILES/big.bin -o $OUT
    check_download "lossy: our client from Python"
}

build_programs
build_network
create_files
start_servers

test_network
test_client
test_server
test_our_client_with_our_server
test_log_format
test_lossy_network

echo "$passed passed, $failed failed"
[ $failed -eq 0 ]
