#!/bin/sh
# Boots the demo ROM and checks its self-test screen; fuzzes the CPU if Unicorn is installed.
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
./bananads --frames 90 --screenshot "$tmp/s.ppm" demo/banana.nds
python3 -I - "$tmp/s.ppm" <<'PY'
import sys
data = open(sys.argv[1], 'rb').read().split(b'\n', 3)[3][:256 * 192 * 3]
px = [data[i:i + 3] for i in range(0, len(data), 3)]
passes, fails = px.count(bytes((0, 255, 0))), px.count(bytes((255, 0, 0)))
ok = passes > 500 and fails == 0
print("self-test ROM:", "passed" if ok else "FAILED")
sys.exit(0 if ok else 1)
PY
${CXX:-g++} -std=c++17 -O2 -Isrc tests/features.cpp src/cpu.cpp src/nds.cpp src/video.cpp -o "$tmp/features"
# the cartridge read test needs data beyond 0x8000
python3 -I -c "import sys; d = open(sys.argv[1], 'rb').read(); open(sys.argv[2], 'wb').write(d.ljust(0x8000, b'\\0') + bytes(range(256)) * 4)" demo/banana.nds "$tmp/big.nds"
"$tmp/features" "$tmp/big.nds" "$tmp/t.sav"
if python3 -c 'import unicorn' 2>/dev/null; then
    ${CXX:-g++} -std=c++17 -O2 -shared -fPIC -Isrc tests/shim.cpp src/cpu.cpp -o "$tmp/shim.so"
    python3 tests/fuzz_cpu.py "$tmp/shim.so"
else
    echo "unicorn not installed: skipping CPU fuzz test (pip install unicorn)"
fi
