#!/bin/bash
# usage: client.sh IF_A IF_D

IF_A=$1
IF_D=$2

ip link set dev $IF_A up
ip link set dev $IF_D up

ip addr add 10.10.1.10/24 dev $IF_A
ip addr add 10.10.4.2/30 dev $IF_D

sysctl -w net.ipv4.ip_forward=0

ip route add 10.10.2.0/24 via 10.10.1.1 dev $IF_A

ip route add 10.10.3.0/24 via 10.10.1.1 dev $IF_A

# replies come back on link D
sysctl -w net.ipv4.conf.$IF_D.rp_filter=2
