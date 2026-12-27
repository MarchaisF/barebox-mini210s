# Barebox 2023.03.0 — FriendlyARM Mini210s (S5PV210) Guide

*Version française : [README.mini210s.md](./README.mini210s.md)*

This repository contains the **Barebox 2023.03.0** port for the **FriendlyARM Mini210s** board (Samsung S5PV210 SoC, Cortex-A8 1 GHz, 512 MiB DDR2, 4 GiB Samsung MLC NAND `EC D7 94 7A 54 43`, DM9000A Ethernet, SD/MMC0, S700 LCD).

> **NAND ECC Format**: all partitions outside PEB 0 use a unified **BCH40 / 1 KiB (data) + BCH16 (OOB tags)** layout, compatible with the companion Linux `s5pv210_nand` driver, and **incompatible with FriendlyARM's proprietary Superboot format**. PEB 0 keeps the Samsung iROM format (16 KiB BL1 ECC8 + BL2 BCH16) to allow direct NAND boot.

---

## 1. Unified NAND Partition Table (4 GiB MLC, PEB = 1 MiB, page = 8 KiB + 640 B OOB)

| Partition | Barebox Device | Offset | Size | PEBs | Purpose |
|---|---|---|---|---|---|
| `bootloader` | `/dev/nand0` (PEB 0) | `0x00000000` | 1 MiB | 0 | Barebox (`barebox.s5p`, iROM format) |
| `env` | `/dev/env0` | `0x00100000` | 3 MiB | 1..3 | Persistent Barebox environment |
| `kernel` | `/dev/nand0.kernel.bb` | `0x00400000` | 10 MiB | 4..13 | Linux kernel (`zImage`) |
| `dtb` | `/dev/nand0.dtb.bb` | `0x00e00000` | 2 MiB | 14..15 | Device Tree (`s5pv210-mini210s.dtb`) |
| `rootfs` | `/dev/nand0.rootfs` | `0x01000000` | 4 080 MiB | 16..4095 | UBI / UBIFS (e.g. BusyBox, Debian 13 `armhf`) |

---

## 2. Prerequisites & Building

### Toolchain: **soft-float (`arm-linux-gnueabi-`) is mandatory**

Barebox **must be built with a soft-float toolchain** (`arm-linux-gnueabi-gcc`) and **not** a hard-float toolchain (`arm-linux-gnueabihf-gcc`):

- At S5PV210 reset, BL1 runs in iRAM **before the VFPv3 / NEON coprocessor is enabled**.
- Even though Barebox C code is compiled with `-msoft-float`, 64-bit integer helpers (divisions/modulos) are linked from `libgcc.a`. A `gnueabihf` toolchain's `libgcc.a` may emit VFP instructions or incompatible ABI code, triggering an *Undefined Instruction* exception and preventing boot.
- *(The Linux kernel and Debian 13 `armhf` userspace can be built normally with `arm-linux-gnueabihf-`.)*

On Debian / Ubuntu / WSL:
```bash
sudo apt install gcc-arm-linux-gnueabi make bison flex bc lzop
```

### Configuration (`defconfig`) and Build

```bash
git clone https://github.com/MarchaisF/barebox-mini210s.git
cd barebox-mini210s

# Load the Mini210s default configuration
make ARCH=arm CROSS_COMPILE=arm-linux-gnueabi- friendlyarm_mini210s_defconfig

# (Optional) Customize the configuration
make ARCH=arm CROSS_COMPILE=arm-linux-gnueabi- menuconfig

# Build (produces barebox.s5p with 16 KiB iROM header + checksum)
make ARCH=arm CROSS_COMPILE=arm-linux-gnueabi- -j$(nproc)
```

The ready-to-flash binary (for SD or NAND) is **`barebox.s5p`** in the build root directory (~514 KiB).

---

## 3. Flashing and Booting Barebox from an SD Card

An SD card is ideal for initial bring-up and always serves as a **recovery boot medium** if NAND PEB 0 is erased or corrupted.

### Write `barebox.s5p` to the SD Card (from Linux)

The S5PV210 iROM reads BL1 starting at **sector 1** (offset `512` bytes, right after the MBR — make sure the first FAT partition starts at least at sector `2048` / 1 MiB):

```bash
# Replace /dev/sdX with the whole SD card block device (NOT /dev/sdX1!)
sudo dd if=barebox.s5p of=/dev/sdX bs=512 seek=1 conv=fsync
sync
```

### Boot from SD Card

1. Insert the SD card into slot **SD0** (power-connector side) on the Mini210s.
2. Set boot switch **S2** to **SD** (`SDBOOT`).
3. Open UART0 serial console at **115200 baud, 8N1, no flow control**.
4. Power on: Barebox prints `iROM boot source: mmc/0` and drops to the `barebox:/` prompt.

---

## 4. Deploying / Updating Barebox in NAND (PEB 0)

The `barebox_update -t s5pv210-nand` handler validates the 16 KiB S5P header and checksum, erases PEB 0, and programs BL1 (pages 0..3 in iROM ECC8) followed by BL2 (in BCH16).

### From an SD Card (FAT with long filenames enabled)

```sh
# SD card is auto-detected at startup (CONFIG_MCI_STARTUP=y)
# Otherwise run: detect mci0
mkdir /sd
mount /dev/disk0.0 /sd
barebox_update -y -t s5pv210-nand /sd/barebox.s5p
```

### Over Network (TFTP via DM9000A)

```sh
dhcp
# Or static IP:
# eth0.ipaddr=192.168.1.50; eth0.netmask=255.255.255.0; eth0.serverip=192.168.1.10
tftp barebox.s5p /tmp/barebox.s5p
barebox_update -y -t s5pv210-nand /tmp/barebox.s5p
```

### Over Serial (YMODEM)

```sh
loady
# Send barebox.s5p via YMODEM (the filename in packet 0 sets the destination, e.g. /tmp/barebox.s5p)
barebox_update -y -t s5pv210-nand /tmp/barebox.s5p
```

Once `update succeeded` is printed, flip switch **S2** to **NAND** (`NANDBOOT`) and run `reset`: Barebox now boots directly from NAND (`iROM boot source: nand/-1`).

---

## 5. Flashing the Device Tree (`.dtb`), Kernel (`zImage`), and Rootfs (UBIFS)

> **Important**: always use the **`.bb`** (*bad-block-aware*) devices for `dtb` and `kernel` so Barebox automatically pads the last partial 8 KiB page and skips factory bad blocks.

### 5.1. Flash the Device Tree (`/dev/nand0.dtb.bb`)

```sh
nand -a /dev/nand0.dtb
erase /dev/nand0.dtb.bb
cp /sd/s5pv210-mini210s.dtb /dev/nand0.dtb.bb

# CRC32 verification (replace <SIZE> with the exact .dtb size in bytes)
crc32 -f /dev/nand0.dtb.bb 0+<SIZE>
```

### 5.2. Flash the Linux Kernel (`/dev/nand0.kernel.bb`)

```sh
erase /dev/nand0.kernel.bb
cp /sd/zImage /dev/nand0.kernel.bb
```

### 5.3. Build and Flash a UBIFS Rootfs (`/dev/nand0.rootfs`)

On the Linux host, build the UBIFS image using the exact BCH40 NAND geometry (page `8192` B, LEB `1032192` B = 1 008 KiB, `-c` ≤ UBI volume LEB count):

```bash
# Example for a 512-LEB (~504 MiB) UBI volume, or -c 3990 to use up to ~4 GiB:
mkfs.ubifs -r ./my-rootfs -m 8192 -e 1032192 -c 512 -x lzo -o rootfs.ubifs
```

From Barebox:

```sh
# 1. Attach the UBI partition (scans ~4 080 PEBs)
ubiattach /dev/nand0.rootfs

# 2. (First time only on a blank partition) Create the 'rootfs' volume:
#    Example: 512 MiB or all remaining space (0)
# ubimkvol /dev/nand0.rootfs.ubi rootfs 0

# 3. Update the existing volume with the UBIFS image (bad-block-aware)
ubiupdatevol /dev/nand0.rootfs.ubi.rootfs /sd/rootfs.ubifs
```

*(To completely reformat the `rootfs` partition at the UBI level: `ubiformat /dev/nand0.rootfs`, then `ubiattach` and `ubimkvol`.)*

---

## 6. Booting Linux (Separate `zImage` + `.dtb`)

### From NAND

```sh
nand -a /dev/nand0.dtb
global.bootm.boot_atag=0
bootargs="console=tty0 console=ttySAC0,115200 ubi.mtd=4 root=ubi0:rootfs rootfstype=ubifs rw"
bootm -o /dev/nand0.dtb.bb /dev/nand0.kernel.bb
```

### Quick RAM Test (from SD or TFTP, without writing to NAND)

```sh
global.bootm.boot_atag=0
bootargs="console=tty0 console=ttySAC0,115200 ubi.mtd=4 root=ubi0:rootfs rootfstype=ubifs ro"
bootm -o /sd/s5pv210-mini210s.dtb /sd/zImage
```

---

## 7. Common Barebox Commands

| Category | Commands | Example / Usage |
|---|---|---|
| **System & Memory** | `version`, `reset`, `meminfo`, `devinfo`, `drvinfo`, `md`, `mw` | `meminfo` (16 MiB heap), `devinfo global` |
| **Files & SD (FAT LFN)** | `detect`, `mount`, `umount`, `ls`, `cp`, `rm`, `cat`, `mkdir` | `mount /dev/disk0.0 /sd`, `ls -l /sd` |
| **Checksums** | `crc32`, `md5sum` | `crc32 -f /sd/zImage`, `md5sum /sd/rootfs.ubifs` |
| **Network (DM9000A)** | `dhcp`, `tftp`, `ping`, `devinfo eth0` | `dhcp; ping 192.168.1.1; tftp zImage /tmp/zImage` |
| **Environment (`/env`)** | `edit`, `printenv`, `saveenv`, `loadenv`, `defaultenv` | `edit /env/config`, then `saveenv` |
| **Boot** | `bootm`, `oftree`, `of_dump`, `uimage`, `go` | `bootm -v -o /dev/nand0.dtb.bb /dev/nand0.kernel.bb` |
| **NAND & Maintenance** | `nand -i`, `nand -a`, `erase`, `barebox_update` | `nand -i /dev/nand0` (bad block inventory) |
| **Low-Level Format** | `nand_s5pv210_llf`, `nand_s5pv210_markbad` | NAND qualification/reset (`--scrub` re-tests bad blocks; SD card required) |
| **UBI / UBIFS** | `ubiattach`, `ubidetach`, `ubimkvol`, `ubirmvol`, `ubiupdatevol`, `ubiformat` | `ubiattach /dev/nand0.rootfs` |
