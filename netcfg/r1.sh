#!/bin/bash
# Usage: ./netcfg/r1.sh IF_A IF_B

IF_A=$1
IF_B=$2

# 1. Interface Initialization and Addressing
ip link set dev $IF_A up
ip link set dev $IF_B up

ip addr add 10.10.1.1/24 dev $IF_A
ip addr add 10.10.2.1/24 dev $IF_B

# 2. Router Constraints (A4)
# Enable IP forwarding so r1 acts as a router, not a host
sysctl -w net.ipv4.ip_forward=1

# 3. Routing (A5: Single route for unattached networks)
# Use a /16 summary route to cover both LAN C (10.10.3.0) and Link D (10.10.4.0) in one line.
ip route add 10.10.0.0/16 via 10.10.2.2 dev $IF_B

# 4. Security / Reverse-Path Filtering (A7)
# Assignment strictly requires rp_filter to stay at 1 on r1
sysctl -w net.ipv4.conf.all.rp_filter=1
sysctl -w net.ipv4.conf.default.rp_filter=1
sysctl -w net.ipv4.conf.$IF_A.rp_filter=1
sysctl -w net.ipv4.conf.$IF_B.rp_filter=1
