# Barebox 2023.03.0 — Guide FriendlyARM Mini210s (S5PV210)

*English version: [README.mini210s.en.md](./README.mini210s.en.md)*

Ce dépôt contient le portage **Barebox 2023.03.0** pour la carte **FriendlyARM Mini210s** (SoC Samsung S5PV210, Cortex-A8 1 GHz, 512 Mio DDR2, NAND MLC Samsung 4 Gio `EC D7 94 7A 54 43`, Ethernet DM9000A, SD/MMC0, écran S700).

> **Format ECC NAND** : les partitions hors PEB 0 utilisent un format unifié **BCH40 / 1 Kio (données) + BCH16 (tags OOB)**, compatible avec le pilote Linux `s5pv210_nand` associé, mais **incompatible avec le format propriétaire FriendlyARM/Superboot**. Le PEB 0 reste au format iROM Samsung (BL1 16 Kio ECC8 + BL2 BCH16) pour permettre le boot direct depuis la NAND.

---

## 1. Table de partitions NAND unifiée (4 Gio MLC, PEB = 1 Mio, page = 8 Kio + 640 o OOB)

| Partition | Device Barebox | Offset | Taille | PEB | Usage |
|---|---|---|---|---|---|
| `bootloader` | `/dev/nand0` (PEB 0) | `0x00000000` | 1 Mio | 0 | Barebox (`barebox.s5p`, format iROM) |
| `env` | `/dev/env0` | `0x00100000` | 3 Mio | 1..3 | Environnement persistant Barebox |
| `kernel` | `/dev/nand0.kernel.bb` | `0x00400000` | 10 Mio | 4..13 | Noyau Linux (`zImage`) |
| `dtb` | `/dev/nand0.dtb.bb` | `0x00e00000` | 2 Mio | 14..15 | Device Tree (`s5pv210-mini210s.dtb`) |
| `rootfs` | `/dev/nand0.rootfs` | `0x01000000` | 4 080 Mio | 16..4095 | UBI / UBIFS (ex. BusyBox, Debian 13 `armhf`) |

---

## 2. Prérequis & Compilation

### Toolchain : **soft-float (`arm-linux-gnueabi-`) impératif**

Barebox **doit impérativement être compilé avec une toolchain soft-float** (`arm-linux-gnueabi-gcc`) et **non** hard-float (`arm-linux-gnueabihf-gcc`) :

- Au démarrage du S5PV210, le BL1 s'exécute en iRAM **avant l'activation du coprocesseur VFPv3 / NEON**.
- Même si le code C de Barebox est compilé avec `-msoft-float`, certaines opérations 64 bits (divisions/modulos) lient des routines de `libgcc.a`. Avec une toolchain `gnueabihf`, `libgcc.a` peut contenir des instructions VFP ou une ABI incompatible, ce qui provoque une exception *Undefined Instruction* et empêche le boot.
- *(Le noyau Linux et le userspace Debian 13 `armhf` peuvent eux être compilés normalement en `arm-linux-gnueabihf-`.)*

Sous Debian / Ubuntu / WSL :
```bash
sudo apt install gcc-arm-linux-gnueabi make bison flex bc lzop
```

### Configuration (`defconfig`) et compilation

```bash
git clone https://github.com/MarchaisF/barebox-mini210s.git
cd barebox-mini210s

# Charger la configuration par défaut Mini210s
make ARCH=arm CROSS_COMPILE=arm-linux-gnueabi- friendlyarm_mini210s_defconfig

# (Optionnel) Personnaliser la configuration
make ARCH=arm CROSS_COMPILE=arm-linux-gnueabi- menuconfig

# Compiler (génère barebox.s5p avec en-tête iROM 16 Kio + checksum)
make ARCH=arm CROSS_COMPILE=arm-linux-gnueabi- -j$(nproc)
```

Le binaire prêt à flasher (SD ou NAND) est **`barebox.s5p`** à la racine du répertoire de build (~514 Kio).

---

## 3. Flasher et démarrer Barebox depuis une carte SD

La carte SD est idéale pour les premiers essais et sert toujours de **secours** si le PEB 0 de la NAND est effacé ou endommagé.

### Écrire `barebox.s5p` sur la carte SD (depuis Linux)

L'iROM S5PV210 lit le BL1 à partir du **secteur 1** (offset `512` octets, juste après le MBR — veiller à ce que la première partition FAT commence au moins au secteur `2048` / 1 Mio) :

```bash
# Remplacer /dev/sdX par le périphérique complet de la carte SD (PAS /dev/sdX1 !)
sudo dd if=barebox.s5p of=/dev/sdX bs=512 seek=1 conv=fsync
sync
```

### Démarrer sur la carte SD

1. Insérer la carte SD dans le slot **SD0** (côté alimentation) de la Mini210s.
2. Basculer le sélecteur de boot **S2** en position **SD** (`SDBOOT`).
3. Ouvrir le port série UART0 à **115200 bauds, 8N1, sans contrôle de flux**.
4. Mettre sous tension : Barebox affiche `iROM boot source: mmc/0` et arrive au prompt `barebox:/`.

---

## 4. Déployer / mettre à jour Barebox en NAND (PEB 0)

Le handler `barebox_update -t s5pv210-nand` vérifie l'en-tête S5P (`16 Kio` + checksum), efface le PEB 0 et programme BL1 (pages 0..3 en ECC8 iROM) puis BL2 (en BCH16).

### Depuis une carte SD (FAT avec noms longs activés)

```sh
# La carte SD est détectée automatiquement au boot (CONFIG_MCI_STARTUP=y)
# Sinon : detect mci0
mkdir /sd
mount /dev/disk0.0 /sd
barebox_update -y -t s5pv210-nand /sd/barebox.s5p
```

### Depuis le réseau (TFTP via DM9000A)

```sh
dhcp
# ou IP statique :
# eth0.ipaddr=192.168.1.50; eth0.netmask=255.255.255.0; eth0.serverip=192.168.1.10
tftp barebox.s5p /tmp/barebox.s5p
barebox_update -y -t s5pv210-nand /tmp/barebox.s5p
```

### Par liaison série (YMODEM)

```sh
loady
# Envoyer barebox.s5p en YMODEM (le nom dans le paquet 0 détermine la destination, ex. /tmp/barebox.s5p)
barebox_update -y -t s5pv210-nand /tmp/barebox.s5p
```

Une fois `update succeeded` affiché, basculer le sélecteur **S2** sur **NAND** (`NANDBOOT`) et taper `reset` : Barebox démarre depuis la NAND (`iROM boot source: nand/-1`).

---

## 5. Flasher le Device Tree (`.dtb`), le noyau (`zImage`) et le rootfs (UBIFS)

> **Important** : toujours passer par les périphériques **`.bb`** (`bad-block-aware`) pour `dtb` et `kernel` afin que Barebox gère automatiquement le padding de fin de page (8 Kio) et saute les éventuels bad blocks usine.

### 5.1. Flasher le Device Tree (`/dev/nand0.dtb.bb`)

```sh
nand -a /dev/nand0.dtb
erase /dev/nand0.dtb.bb
cp /sd/s5pv210-mini210s.dtb /dev/nand0.dtb.bb

# Vérification CRC32 (remplacer <TAILLE> par la taille exacte en octets du .dtb)
crc32 -f /dev/nand0.dtb.bb 0+<TAILLE>
```

### 5.2. Flasher le noyau Linux (`/dev/nand0.kernel.bb`)

```sh
erase /dev/nand0.kernel.bb
cp /sd/zImage /dev/nand0.kernel.bb
```

### 5.3. Construire et flasher un rootfs UBIFS (`/dev/nand0.rootfs`)

Sur la machine Linux hôte, construire l'image UBIFS avec la géométrie exacte de la NAND BCH40 (page `8192` o, LEB `1032192` o = 1 008 Kio, `-c` ≤ nombre de LEB du volume UBI) :

```bash
# Exemple pour un volume UBI de 512 LEB (~504 Mio), ou -c 3990 pour utiliser les ~4 Gio :
mkfs.ubifs -r ./mon-rootfs -m 8192 -e 1032192 -c 512 -x lzo -o rootfs.ubifs
```

Depuis Barebox :

```sh
# 1. Attacher la partition UBI (scan des ~4 080 PEB)
ubiattach /dev/nand0.rootfs

# 2. (Uniquement la toute première fois sur une partition vierge) Créer le volume 'rootfs' :
#    Exemple : 512 Mio (-s 512MiB) ou tout l'espace disponible (-s 0)
# ubimkvol /dev/nand0.rootfs.ubi rootfs 0

# 3. Flasher l'image UBIFS dans le volume existant (respecte les bad blocks)
ubiupdatevol /dev/nand0.rootfs.ubi.rootfs /sd/rootfs.ubifs
```

*(Pour reformater complètement la partition `rootfs` au niveau UBI : `ubiformat /dev/nand0.rootfs` puis `ubiattach` et `ubimkvol`.)*

---

## 6. Démarrer Linux (`zImage` + `.dtb` séparés)

### Depuis la NAND

```sh
nand -a /dev/nand0.dtb
global.bootm.boot_atag=0
bootargs="console=tty0 console=ttySAC0,115200 ubi.mtd=4 root=ubi0:rootfs rootfstype=ubifs rw"
bootm -o /dev/nand0.dtb.bb /dev/nand0.kernel.bb
```

### Test rapide en RAM (depuis SD ou TFTP, sans rien écrire en NAND)

```sh
global.bootm.boot_atag=0
bootargs="console=tty0 console=ttySAC0,115200 ubi.mtd=4 root=ubi0:rootfs rootfstype=ubifs ro"
bootm -o /sd/s5pv210-mini210s.dtb /sd/zImage
```

---

## 7. Principales commandes Barebox utiles

| Catégorie | Commandes | Exemple / Usage |
|---|---|---|
| **Système & Mémoire** | `version`, `reset`, `meminfo`, `devinfo`, `drvinfo`, `md`, `mw` | `meminfo` (tas 16 Mio), `devinfo global` |
| **Fichiers & SD (FAT LFN)** | `detect`, `mount`, `umount`, `ls`, `cp`, `rm`, `cat`, `mkdir` | `mount /dev/disk0.0 /sd`, `ls -l /sd` |
| **Empreintes** | `crc32`, `md5sum` | `crc32 -f /sd/zImage`, `md5sum /sd/rootfs.ubifs` |
| **Réseau (DM9000A)** | `dhcp`, `tftp`, `ping`, `devinfo eth0` | `dhcp; ping 192.168.1.1; tftp zImage /tmp/zImage` |
| **Environnement (`/env`)** | `edit`, `printenv`, `saveenv`, `loadenv`, `defaultenv` | `edit /env/config`, puis `saveenv` |
| **Boot** | `bootm`, `oftree`, `of_dump`, `uimage`, `go` | `bootm -v -o /dev/nand0.dtb.bb /dev/nand0.kernel.bb` |
| **NAND & Maintenance** | `nand -i`, `nand -a`, `erase`, `barebox_update` | `nand -i /dev/nand0` (inventaire des bad blocks) |
| **Formatage bas niveau** | `nand_s5pv210_llf`, `nand_s5pv210_markbad` | Qualification / réinitialisation NAND (`--scrub` pour re-tester les bad blocks ; carte SD requise) |
| **UBI / UBIFS** | `ubiattach`, `ubidetach`, `ubimkvol`, `ubirmvol`, `ubiupdatevol`, `ubiformat` | `ubiattach /dev/nand0.rootfs` |
