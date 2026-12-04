#!/usr/bin/env bash
# Builds ram1mb.so and the Linux package: dist/ram1mb-rvm-linux-<version>.tar.gz
#   linux/build-linux.sh
# Needs gcc. The package holds install.sh, the README and the lua/ tree with the library.
set -euo pipefail
top=$(cd "$(dirname "$0")/.." && pwd)
ver=$(sed -n 's/^VERSION=//p' "$top/linux/install.sh")
name=ram1mb-rvm-linux-$ver
build=$top/build/linux
stage=$build/$name
mem=lua/rvm/machine/amstradcpc/devices/mem

rm -rf "$stage"
mkdir -p "$stage/$mem/ram1mb" "$top/dist"
gcc -O2 -Wall -Wextra -shared -fPIC -fvisibility=hidden -o "$build/ram1mb.so" "$top/src/ram1mb.c"
cp -r "$top/lua/rvm" "$stage/lua/"
cp "$build/ram1mb.so" "$stage/$mem/ram1mb/ram1mb.so"
cp "$top/linux/install.sh" "$stage/install.sh"
cp "$top/README.md" "$stage/README.md"
# Lua and shell files may have been edited on Windows
find "$stage" -type f \( -name '*.lua' -o -name '*.sh' -o -name '*.md' \) -exec sed -i 's/\r$//' {} +
chmod 755 "$stage/install.sh"
tar -C "$build" -czf "$top/dist/$name.tar.gz" "$name"
echo "Built $top/dist/$name.tar.gz"
