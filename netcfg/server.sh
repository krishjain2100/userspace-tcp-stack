#!/bin/bash
# Usage: ./netcfg/server.sh IF_C

IF_C=$1

# 1. Interface Initialization and Addressing
ip link set dev $IF_C up
ip addr add 10.10.3.10/24 dev $IF_C

# 2. Host Constraints (A4)
# Ensure the server acts strictly as a host and does not forward packets
sysctl -w net.ipv4.ip_forward=0

# 3. Routing (A1 & A3)
# The server only has one physical connection (LAN C). 
# All traffic destined for LAN A (client) or LAN B must be handed to r2.
ip route add 10.10.1.0/24 via 10.10.3.1 dev $IF_C
ip route add 10.10.2.0/24 via 10.10.3.1 dev $IF_C

# 4. Security / Reverse-Path Filtering (A7)
# The assignment strictly requires rp_filter to stay at 1 on the server
sysctl -w net.ipv4.conf.all.rp_filter=1
sysctl -w net.ipv4.conf.default.rp_filter=1
sysctl -w net.ipv4.conf.$IF_C.rp_filter=1
