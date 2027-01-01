#!/usr/bin/env bash
# Exercises installer logic without changing system repositories.
set -euo pipefail
cd "$(dirname "$0")/.."
source docs/install.sh
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
key=$PWD/docs/packages.asc

for fixture in 'arch::arch' 'cachyos::arch' 'endeavouros::arch' 'garuda::arch' \
               'ubuntu:24.04:apt' 'debian:13:apt' 'fedora:42:dnf'; do
    IFS=: read -r id version expected <<<"$fixture"
    printf 'ID=%s\nVERSION_ID=%s\n' "$id" "$version" >"$work/os-release"
    [[ $(detect_distro "$work/os-release") == "$expected" ]]
done
for fixture in 'ubuntu:22.04' 'debian:12' 'opensuse:16'; do
    IFS=: read -r id version <<<"$fixture"
    printf 'ID=%s\nVERSION_ID=%s\n' "$id" "$version" >"$work/os-release"
    if detect_distro "$work/os-release" >/dev/null; then
        echo "Unexpectedly accepted $fixture" >&2; exit 1
    fi
done
verify_key "$key" "$work/gnupg"
if (verify_key /dev/null "$work/bad-gnupg") 2>/dev/null; then
    echo 'Accepted an invalid key' >&2; exit 1
fi

root_run() { printf '%q ' "$@" >>"$work/commands"; printf '\n' >>"$work/commands"; }
mkdir "$work/config"
printf '[options]\n' >"$work/pacman.conf"
install_arch "$key" "$work/config" "$work/pacman.conf"
grep -Fq 'Server = https://wavemixer.toshta.su/arch/$arch' "$work/config/arch.conf"
cat "$work/config/arch.conf" >>"$work/pacman.conf"
rm "$work/config/arch.conf"
install_arch "$key" "$work/config" "$work/pacman.conf"
[[ ! -e "$work/config/arch.conf" ]]
printf '[wave-mixer]\nSigLevel = Never\nServer = https://example.org\n' >"$work/bad.conf"
if (install_arch "$key" "$work/config" "$work/bad.conf") 2>/dev/null; then
    echo 'Accepted a conflicting repository' >&2; exit 1
fi
install_apt "$key" "$work/config"
grep -Fxq 'deb [signed-by=/etc/apt/keyrings/wave-mixer.asc] https://wavemixer.toshta.su/apt/ ./' "$work/config/wave-mixer.list"
install_dnf "$key" "$work/config"
grep -Fxq 'repo_gpgcheck=1' "$work/config/wave-mixer.repo"
grep -Fxq 'gpgcheck=1' "$work/config/wave-mixer.repo"
grep -q 'pacman -Syu wave-mixer' "$work/commands"
grep -q 'apt-get install wave-mixer' "$work/commands"
grep -q 'dnf install wave-mixer' "$work/commands"
echo 'Installer detection, signature checks and repository configuration passed.'
