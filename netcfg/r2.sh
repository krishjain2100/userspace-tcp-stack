#!/bin/bash
# Usage: ./netcfg/r2.sh IF_B IF_C IF_D

IF_B=$1
IF_C=$2
IF_D=$3

# 1. Bring interfaces up
ip link set dev $IF_B up
ip link set dev $IF_C up
ip link set dev $IF_D up

# 2. Assign IPs (Table 1)
ip addr add 10.10.2.2/24 dev $IF_B
ip addr add 10.10.3.1/24 dev $IF_C
ip addr add 10.10.4.1/30 dev $IF_D

# 3. Router Constraints (A4)
# Enable IP forwarding so r2 acts as a router
sysctl -w net.ipv4.ip_forward=1

# 4. Routing (A6: No default route, A1, A3)
# Route general LAN A traffic back through r1
ip route add 10.10.1.0/24 via 10.10.2.1 dev $IF_B

# Asymmetric Return Path (A3): Server to Client goes over Link D.
# We use a /32 exact match for the client's IP so it specifically takes the shortcut.
ip route add 10.10.1.10/32 via 10.10.4.2 dev $IF_D

# 5. Security / Reverse-Path Filtering (A7)
# Forward packets from the client arrive on LAN B, but the route back points out Link D.
# Strict filtering would drop these. We must relax it to 2.
# sysctl -w net.ipv4.conf.all.rp_filter=2
# sysctl -w net.ipv4.conf.default.rp_filter=2
sysctl -w net.ipv4.conf.$IF_B.rp_filter=2
# sysctl -w net.ipv4.conf.$IF_C.rp_filter=2
# sysctl -w net.ipv4.conf.$IF_D.rp_filter=2
