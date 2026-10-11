#!/bin/zsh
echo "Booting network topology..."
utmctl start "client"
utmctl start "r1"
utmctl start "r2"
utmctl start "server"
echo "All VMs are powering up!"