
on() { # MACHINE COMMAND...
    ip netns exec "$@"
}

build_programs() {
    cp -r /src /work && cd /work || exit 1
    make clean >/dev/null
    if ! make -j2 >/tmp/make.log 2>&1; then
        cat /tmp/make.log
        exit 1
    fi
    grep -A3 warning /tmp/make.log
    echo "Built with g++ $(g++ -dumpfullversion)"
}

add_machine() { # NAME
    ip netns add "$1"
    on "$1" sysctl -qw net.ipv4.conf.all.rp_filter=1 net.ipv4.conf.default.rp_filter=1
    on "$1" ip link set lo up
}

prepare_interface() { # MACHINE INTERFACE
    # raw sockets see bad checksums if offloading is on
    on "$1" ethtool -K "$2" tx off tso off gso off gro off >/dev/null 2>&1
    on "$1" sysctl -qw "net.ipv4.conf.$2.rp_filter=1"
}

add_cable() { # MACHINE1 INTERFACE1 MACHINE2 INTERFACE2
    ip link add "$2" netns "$1" type veth peer name "$4" netns "$3"
    prepare_interface "$1" "$2"
    prepare_interface "$3" "$4"
}

build_network() {
    local machine
    for machine in client r1 r2 server; do add_machine $machine; done

    add_cable client lan_a  r1 lan_a
    add_cable r1 lan_b      r2 lan_b
    add_cable r2 lan_c      server lan_c
    add_cable client link_d r2 link_d

    on client netcfg/client.sh lan_a link_d >/dev/null
    on r1 netcfg/r1.sh lan_a lan_b >/dev/null
    on r2 netcfg/r2.sh lan_b lan_c link_d >/dev/null
    on server netcfg/server.sh lan_c >/dev/null
}
