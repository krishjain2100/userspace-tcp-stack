#!/bin/bash
# usage: server.sh IF_C

IF_C=$1

ip link set dev $IF_C up
ip addr add 10.10.3.10/24 dev $IF_C

sysctl -w net.ipv4.ip_forward=0

ip route add 10.10.1.0/24 via 10.10.3.1 dev $IF_C
ip route add 10.10.2.0/24 via 10.10.3.1 dev $IF_C

sysctl -w net.ipv4.conf.all.rp_filter=1
sysctl -w net.ipv4.conf.default.rp_filter=1
sysctl -w net.ipv4.conf.$IF_C.rp_filter=1
