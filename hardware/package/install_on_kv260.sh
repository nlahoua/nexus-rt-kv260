#!/usr/bin/env bash
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
# Install & load NEXUS-RT 200 MHz PL overlay + Dual Cortex-R5F Split-Mode firmware on Kria KV260.
set -euo pipefail

PKG_DIR="${1:-$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)}"
APP_NAME="nexus-rt-arch"
FW_DIR="/lib/firmware/xilinx/${APP_NAME}"
R5F_OVL="/sys/kernel/config/device-tree/overlays/nexus_r5f"
R5F0_ELF="${NEXUS_R5F0_ELF:-nexus_r5f0_bm.elf}"
R5F1_ELF="${NEXUS_R5F1_ELF:-nexus_r5f1_bm.elf}"

quiesce_r5_irqs() {
    sudo python3 - <<'PY'
import mmap, os, struct
try:
    fd = os.open("/dev/mem", os.O_RDWR | os.O_SYNC)
except OSError:
    raise SystemExit(0)
try:
    p = mmap.mmap(fd, 0x1000, mmap.MAP_SHARED, mmap.PROT_READ | mmap.PROT_WRITE, offset=0xA0010000)
    magic = struct.unpack_from("<I", p, 0x000)[0]
    if magic == 0x4E585052:  # "NXPR"
        for ch in (2, 3, 4, 5):
            base = 0x040 + ch * 0x030
            struct.pack_into("<I", p, base + 0x00, 0)  # CTRL = 0
            struct.pack_into("<I", p, base + 0x08, 1)  # ACK = 1
    p.close()
finally:
    os.close(fd)
PY
    sleep 0.02
}

find_rp() {
    local target="$1"
    for r in /sys/class/remoteproc/remoteproc*; do
        [[ -d "${r}" ]] || continue
        local rname
        rname="$(cat "${r}/name" 2>/dev/null || true)"
        if [[ "${rname}" == *"${target}"* ]]; then
            echo "${r}"
            return 0
        fi
    done
    return 1
}

echo "=== [1/4] Compile DTBOs ==="
dtc -@ -I dts -O dtb -o "${PKG_DIR}/${APP_NAME}.dtbo" "${PKG_DIR}/${APP_NAME}.dtsi"
dtc -@ -I dts -O dtb -o "${PKG_DIR}/nexus-r5f-split2.dtbo" "${PKG_DIR}/nexus-r5f-split2.dtsi"

echo "=== [2/4] Install PL Firmware & R5F ELFs ==="
sudo mkdir -p "${FW_DIR}"
sudo install -m 0644 "${PKG_DIR}/${APP_NAME}.bit.bin" "${FW_DIR}/${APP_NAME}.bit.bin"
sudo install -m 0644 "${PKG_DIR}/${APP_NAME}.dtbo"    "${FW_DIR}/${APP_NAME}.dtbo"
sudo install -m 0644 "${PKG_DIR}/shell.json"          "${FW_DIR}/shell.json"

for elf in "${PKG_DIR}"/nexus_r5f*.elf; do
    [[ -f "${elf}" ]] && sudo install -m 0644 "${elf}" "/lib/firmware/$(basename "${elf}")"
done

echo "=== [3/4] Quiesce R5Fs & Load ${APP_NAME} via xmutil ==="
for r in /sys/class/remoteproc/remoteproc*; do
    [[ -d "${r}" ]] || continue
    if [[ "$(cat "${r}/state" 2>/dev/null || true)" == "running" ]]; then
        quiesce_r5_irqs
        echo stop | sudo tee "${r}/state" >/dev/null || true
    fi
done
sudo modprobe uio_pdrv_genirq of_id=generic-uio
sudo xmutil unloadapp >/dev/null 2>&1 || true
LOAD_OUT="$(sudo xmutil loadapp "${APP_NAME}" 2>&1)"
echo "${LOAD_OUT}"
if [[ "${LOAD_OUT}" == *"Load Error"* ]] || [[ "${LOAD_OUT}" == *"Error"* ]]; then
    echo "FATAL: xmutil loadapp ${APP_NAME} failed! Refusing to touch PL AXI addresses." >&2
    sudo dmesg | tail -n 20 >&2 || true
    exit 1
fi
sleep 0.3
FPGA_STATE="$(cat /sys/class/fpga_manager/fpga0/state 2>/dev/null || echo n/a)"
if [[ "${FPGA_STATE}" != "operating" ]]; then
    echo "FATAL: fpga0/state is '${FPGA_STATE}', expected 'operating'! Refusing to touch PL AXI." >&2
    exit 1
fi
sudo python3 - <<'PY'
import mmap, os, struct, sys
fd = os.open("/dev/mem", os.O_RDWR | os.O_SYNC)
try:
    p = mmap.mmap(fd, 0x1000, mmap.MAP_SHARED, mmap.PROT_READ, offset=0xA0010000)
    magic, ver, clk = struct.unpack_from("<III", p, 0x000)
    p.close()
finally:
    os.close(fd)
print(f"PROBED Profiler @0xA0010000: magic=0x{magic:08x} ver=0x{ver:08x} clk={clk} Hz")
if magic != 0x4E585052:
    print("FATAL: Unexpected profiler magic (expected 0x4e585052 'NXPR')! Refusing to touch BRAM.", file=sys.stderr)
    raise SystemExit(1)
PY
for u in /dev/uio*; do
    [[ -e "${u}" ]] && sudo chmod 0666 "${u}" || true
done

init_openamp_shm() {
    sudo python3 - <<'PY'
import mmap, os, struct

NEXUS_OPENAMP_MAGIC = 0x4E584F41
NEXUS_ABI_VERSION   = 0x00010000
SHM_BYTES           = 0x8000
VRING_OFFSETS       = (0x0800, 0x3000)
NUM_DESC            = 32
BUF_SIZE            = 256
DESC_F_WRITE        = 2

LINKS = (
    (0, 0xA0040000),  # Link 0: A53 <-> R5F_0 (BRAM_CH0)
    (1, 0xA0050000),  # Link 1: A53 <-> R5F_1 (BRAM_CH1)
    (2, 0xFFFE0000),  # Link 2: R5F_0 <-> R5F_1 (Non-Secure OCM)
)

fd = os.open("/dev/mem", os.O_RDWR | os.O_SYNC)
try:
    for link_id, phys in LINKS:
        m = mmap.mmap(fd, SHM_BYTES, mmap.MAP_SHARED, mmap.PROT_READ | mmap.PROT_WRITE, offset=phys)
        try:
            # Strict 32-bit word-wise zeroing (avoid memset/DC ZVA SIGBUS on O_SYNC)
            for off in range(0, SHM_BYTES, 4):
                struct.pack_into("<I", m, off, 0)
            # Initialize VirtIO 1.0 split descriptors for TX (0x0800) and RX (0x3000)
            for base in VRING_OFFSETS:
                for i in range(NUM_DESC):
                    doff = base + i * 16
                    addr = i * BUF_SIZE
                    struct.pack_into("<I", m, doff + 0,  addr & 0xFFFFFFFF)
                    struct.pack_into("<I", m, doff + 4,  0)
                    struct.pack_into("<I", m, doff + 8,  BUF_SIZE)
                    struct.pack_into("<I", m, doff + 12, DESC_F_WRITE | (((i + 1) % NUM_DESC) << 16))
            # Header magic, ABI version, and link_id
            struct.pack_into("<I", m, 0x000, NEXUS_OPENAMP_MAGIC)
            struct.pack_into("<I", m, 0x004, NEXUS_ABI_VERSION)
            struct.pack_into("<I", m, 0x008, link_id)
        finally:
            m.close()
finally:
    os.close(fd)
print("INIT_OPENAMP_SHM: BRAM_CH0=0xA0040000 BRAM_CH1=0xA0050000 OCM_LINK2=0xFFFE0000 OK")
PY
}

echo "=== [4/4] Start Dual Cortex-R5F Split Mode (NEVER rmdir rf5ss overlay!) ==="
sudo modprobe zynqmp_r5_remoteproc
if [[ ! -d "${R5F_OVL}" ]] && [[ ! -d /sys/class/remoteproc/remoteproc0 ]]; then
    sudo mkdir -p "${R5F_OVL}"
    sudo sh -c "cat '${PKG_DIR}/nexus-r5f-split2.dtbo' > '${R5F_OVL}/dtbo'"
    sleep 0.5
fi

RP0="$(find_rp r5f_0 || true)"
RP1="$(find_rp r5f_1 || true)"

# Stop both R5Fs first so shared BRAM/OCM vrings can be reset cleanly
for rp in "${RP0}" "${RP1}"; do
    if [[ -n "${rp}" ]] && [[ "$(cat "${rp}/state" 2>/dev/null || true)" == "running" ]]; then
        quiesce_r5_irqs
        echo stop | sudo tee "${rp}/state" >/dev/null || true
    fi
done

init_openamp_shm

for pair in "${RP0}:${R5F0_ELF}" "${RP1}:${R5F1_ELF}"; do
    rp="${pair%%:*}"; elf="${pair##*:}"
    if [[ -n "${rp}" ]] && [[ -f "/lib/firmware/${elf}" ]]; then
        echo "${elf}" | sudo tee "${rp}/firmware" >/dev/null
        echo start | sudo tee "${rp}/state" >/dev/null
    fi
done
sleep 0.2
echo "DONE: FPGA=$(cat /sys/class/fpga_manager/fpga0/state 2>/dev/null || echo n/a) RP0=${RP0} RP1=${RP1}"
