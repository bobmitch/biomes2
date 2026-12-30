#!/bin/bash
# Builds the server from this checkout and installs it as a service, on Ubuntu 22.04 or later.
# Run again to update: it pulls, builds, backs the worlds up and starts the new one.
# docs/server.md says what each step is for.
#
#   bash tools/package/install_server.sh [jobs]     # jobs: 2; 1 on a machine with under 2 GB
set -euo pipefail

# In a function, so that a pull that changes this file does not change what is running.
main() {
    local jobs="${1:-2}" home=/var/lib/biomes2 app=/opt/biomes2
    if [ "$(id -u)" = 0 ]; then
        echo "Run this as the user you log in with, not as root: it asks for sudo where it needs it." >&2
        exit 1
    fi
    cd "$(dirname "${BASH_SOURCE[0]}")/../.."

    sudo apt-get update
    sudo apt-get install -y git cmake g++ make python3 libssl-dev
    git pull --ff-only
    git submodule update --init --depth 1 third_party/JoltPhysics third_party/lua \
        third_party/recastnavigation third_party/GameNetworkingSockets third_party/protobuf

    cmake -S . -B build/cmake -DCMAKE_BUILD_TYPE=Release
    cmake --build build/cmake --target server -j "$jobs"
    ./build/server --self-test same     # stops here if the ground is not the ground on Windows
    rm -rf build/package
    python3 -I tools/package/package.py server

    # Nothing that is running has been touched before this line.
    id biomes >/dev/null 2>&1 ||
        sudo useradd --system --home-dir "$home" --shell /usr/sbin/nologin biomes
    sudo systemctl stop biomes2 2>/dev/null || true
    if sudo test -d "$home"; then
        local backup
        backup="$HOME/biomes2-backup-$(date +%Y%m%d-%H%M%S).tar.gz"
        sudo tar -czf "$backup" -C "$home" .
        echo "The worlds are backed up in $backup"
    fi
    sudo rm -rf "$app"
    sudo mkdir -p "$app"
    sudo tar -xzf build/package/biomes2-*-server.tar.gz -C "$app" --strip-components=1
    sudo cp "$app/tools/package/biomes2.service" /etc/systemd/system/
    sudo systemctl daemon-reload
    sudo systemctl enable --now biomes2
    sleep 5
    sudo journalctl -u biomes2 -n 10 --no-pager
    echo
    echo "Its settings and password: sudo cat $home/server.cfg"
    echo "The port to open: UDP 7636 (docs/server.md, step 4)"
}

main "$@"
exit
