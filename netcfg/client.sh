#!/bin/bash
# Usage: ./netcfg/client.sh IF_A IF_D

IF_A=$1
IF_D=$2

# 1. Bring interfaces up
ip link set dev $IF_A up
ip link set dev $IF_D up

# 2. Assign IPs (Table 1)
ip addr add 10.10.1.10/24 dev $IF_A
ip addr add 10.10.4.2/30 dev $IF_D

# 3. Host Constraint (A4: Do not forward packets)
sysctl -w net.ipv4.ip_forward=0

# 4. Routing (A1 & A2)
# Route to LAN B via r1
ip route add 10.10.2.0/24 via 10.10.1.1 dev $IF_A

# Route to LAN C (Server) via r1. This forces the forward path: client -> r1 -> r2 -> server
ip route add 10.10.3.0/24 via 10.10.1.1 dev $IF_A

# 5. Security (A7: Reverse-Path Filtering)
# Relax rp_filter from 1 to 2 so the client does not drop server replies arriving on Link D
# sysctl -w net.ipv4.conf.all.rp_filter=2
# sysctl -w net.ipv4.conf.default.rp_filter=2
# sysctl -w net.ipv4.conf.$IF_A.rp_filter=2
sysctl -w net.ipv4.conf.$IF_D.rp_filter=2
