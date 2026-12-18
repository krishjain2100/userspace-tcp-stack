#!/bin/bash
# usage: r2.sh IF_B IF_C IF_D

IF_B=$1
IF_C=$2
IF_D=$3

ip link set dev $IF_B up
ip link set dev $IF_C up
ip link set dev $IF_D up

ip addr add 10.10.2.2/24 dev $IF_B
ip addr add 10.10.3.1/24 dev $IF_C
ip addr add 10.10.4.1/30 dev $IF_D

sysctl -w net.ipv4.ip_forward=1

ip route add 10.10.1.0/24 via 10.10.2.1 dev $IF_B

# replies to the client take link D
ip route add 10.10.1.10/32 via 10.10.4.2 dev $IF_D

# client packets arrive on LAN B but the route back is link D
sysctl -w net.ipv4.conf.$IF_B.rp_filter=2
