#!/usr/bin/env python3
"""Bakes Gene's screen agent into a small read-only FAT12 disk image, emitted as agent_fs.h for the firmware's
USB mass-storage drive. Gene presents this as a little USB drive so it carries its own helper - no side install.
Run:  python build_agentfs.py   ->  ../agent_fs.h   (and prints a round-trip validation)
"""
import os, struct, sys

HERE = os.path.dirname(os.path.abspath(__file__))
SECTOR = 512
SPC = 1                      # sectors per cluster
RESERVED = 1
NFATS = 2
ROOT_ENTRIES = 16
TOTAL_SECTORS = 384         # 192 KB disk - room for the agent plus slack
MEDIA = 0xF8
LABEL = b"GENE       "       # 11 bytes

def spf(total):
    # sectors per FAT for FAT12 given the data region size (iterate to a fixed point)
    root_sectors = (ROOT_ENTRIES * 32 + SECTOR - 1) // SECTOR
    s = 1
    while True:
        data_sectors = total - (RESERVED + NFATS * s + root_sectors)
        clusters = data_sectors // SPC
        need = ((clusters + 2) * 3 + 1) // 2        # FAT12: 1.5 bytes per entry
        need_sectors = (need + SECTOR - 1) // SECTOR
        if need_sectors <= s:
            return s, root_sectors, clusters
        s += 1

SPF, ROOT_SECTORS, CLUSTERS = spf(TOTAL_SECTORS)
FAT_START = RESERVED
ROOT_START = RESERVED + NFATS * SPF
DATA_START = ROOT_START + ROOT_SECTORS     # cluster 2 is here

def boot_sector():
    b = bytearray(SECTOR)
    b[0:3] = b"\xEB\x3C\x90"
    b[3:11] = b"MSDOS5.0"
    struct.pack_into("<H", b, 11, SECTOR)
    b[13] = SPC
    struct.pack_into("<H", b, 14, RESERVED)
    b[16] = NFATS
    struct.pack_into("<H", b, 17, ROOT_ENTRIES)
    struct.pack_into("<H", b, 19, TOTAL_SECTORS)
    b[21] = MEDIA
    struct.pack_into("<H", b, 22, SPF)
    struct.pack_into("<H", b, 24, 63)      # sectors per track
    struct.pack_into("<H", b, 26, 255)     # heads
    struct.pack_into("<I", b, 28, 0)       # hidden
    struct.pack_into("<I", b, 32, 0)       # large total (0, using the 16-bit field)
    b[36] = 0x80                            # drive number
    b[38] = 0x29                            # extended boot signature
    struct.pack_into("<I", b, 39, 0x47454E45)   # volume id
    b[43:54] = LABEL
    b[54:62] = b"FAT12   "
    b[510:512] = b"\x55\xAA"
    return bytes(b)

def dir_entry(name83, first_cluster, size, attr=0x01):   # 0x01 = read only
    name, ext = name83
    e = bytearray(32)
    e[0:8] = name.ljust(8).encode()[:8]
    e[8:11] = ext.ljust(3).encode()[:3]
    e[11] = attr
    struct.pack_into("<H", e, 22, 0x0000)    # time
    struct.pack_into("<H", e, 24, 0x5021)    # date 2020-01-01
    struct.pack_into("<H", e, 26, first_cluster)
    struct.pack_into("<I", e, 28, size)
    return bytes(e)

def build(files):
    """files: list of ((name,ext), bytes). Returns the whole image."""
    img = bytearray(TOTAL_SECTORS * SECTOR)
    img[0:SECTOR] = boot_sector()
    fat = [0xFFF, 0xFFF]                      # entries 0,1 reserved
    root = bytearray()
    # volume label entry
    vol = bytearray(32); vol[0:11] = LABEL; vol[11] = 0x08; root += vol
    next_cluster = 2
    for (name, data) in files:
        nclus = max(1, (len(data) + SECTOR * SPC - 1) // (SECTOR * SPC))
        first = next_cluster
        for i in range(nclus):
            cl = next_cluster
            # write data
            off = (DATA_START + (cl - 2) * SPC) * SECTOR
            part = data[i * SECTOR * SPC:(i + 1) * SECTOR * SPC]
            img[off:off + len(part)] = part
            fat.append(0)                    # placeholder; set below
            next_cluster += 1
        # chain
        for i in range(nclus):
            cl = first + i
            fat[cl] = 0xFFF if i == nclus - 1 else (cl + 1)
        root += dir_entry(name, first, len(data))
    if len(root) > ROOT_ENTRIES * 32:
        raise SystemExit("too many root entries")
    img[ROOT_START * SECTOR:ROOT_START * SECTOR + len(root)] = root
    # encode FAT12
    fatbytes = bytearray()
    for i in range(0, len(fat), 2):
        a = fat[i] & 0xFFF
        b = fat[i + 1] & 0xFFF if i + 1 < len(fat) else 0
        fatbytes += bytes([a & 0xFF, ((a >> 8) & 0x0F) | ((b & 0x0F) << 4), (b >> 4) & 0xFF])
    for n in range(NFATS):
        start = (FAT_START + n * SPF) * SECTOR
        img[start:start + len(fatbytes)] = fatbytes
    return bytes(img)

# ---- round-trip read (the same way a host would), to prove the image is well-formed
def read_back(img, name83):
    spc = img[13]
    reserved = struct.unpack_from("<H", img, 14)[0]
    nfats = img[16]; root_entries = struct.unpack_from("<H", img, 17)[0]
    spf = struct.unpack_from("<H", img, 22)[0]
    root_start = reserved + nfats * spf
    root_sectors = (root_entries * 32 + SECTOR - 1) // SECTOR
    data_start = root_start + root_sectors
    fat = img[reserved * SECTOR:(reserved + spf) * SECTOR]
    def fat12(cl):
        o = cl + (cl >> 1)
        v = fat[o] | (fat[o + 1] << 8)
        return (v >> 4) if (cl & 1) else (v & 0xFFF)
    for e in range(root_entries):
        ent = img[root_start * SECTOR + e * 32: root_start * SECTOR + e * 32 + 32]
        if ent[0] in (0, 0xE5) or ent[11] == 0x08: continue
        nm = (ent[0:8].decode().strip(), ent[8:11].decode().strip())
        if nm != name83: continue
        size = struct.unpack_from("<I", ent, 28)[0]
        cl = struct.unpack_from("<H", ent, 26)[0]
        out = bytearray()
        while 2 <= cl < 0xFF0:
            off = (data_start + (cl - 2) * spc) * SECTOR
            out += img[off:off + SECTOR * spc]; cl = fat12(cl)
        return bytes(out[:size])
    return None

def main():
    agent = open(os.path.join(HERE, "gene_agent.py"), "rb").read()
    readme = ("Gene's screen agent. Nothing is installed.\r\n"
              "To let Gene see this screen, run AGENT.PY with Python (Gene can do this itself),\r\n"
              "or double-click START.BAT. It only sends screenshots to Gene over the USB cable.\r\n"
              "Close the Python window any time to stop it.\r\n").encode()
    startbat = (b"@echo off\r\n"
                b"start \"\" /min pythonw \"%~dp0AGENT.PY\"\r\n")
    files = [(("AGENT", "PY"), agent), (("START", "BAT"), startbat), (("READ_ME", "TXT"), readme)]
    img = build(files)

    # validate
    ok = True
    for name, data in files:
        got = read_back(img, name)
        same = got == data
        ok &= same
        print(f"  {name[0]}.{name[1]}: {len(data)} bytes, round-trip {'OK' if same else 'MISMATCH'}")
    print(f"image {len(img)} bytes = {TOTAL_SECTORS} sectors; SPF={SPF} root_sectors={ROOT_SECTORS} data_start={DATA_START} clusters={CLUSTERS}")
    if not ok: raise SystemExit("round-trip failed")

    # emit header
    out = os.path.join(HERE, "..", "agent_fs.h")
    with open(out, "w", newline="\n") as f:
        f.write("// Generated by agent/build_agentfs.py - a read-only FAT12 image holding Gene's screen agent.\n")
        f.write("// Served over USB mass storage so Gene carries its own helper (no side install). Do not edit by hand.\n")
        f.write("#pragma once\n#include <stdint.h>\n")
        f.write(f"static const uint32_t AGENT_FS_SECTORS = {TOTAL_SECTORS};\n")
        f.write(f"static const uint16_t AGENT_FS_SECTOR_SIZE = {SECTOR};\n")
        f.write(f"static const uint32_t AGENT_FS_LEN = {len(img)};\n")
        f.write("static const uint8_t AGENT_FS[] = {\n")
        for i in range(0, len(img), 20):
            f.write("  " + ",".join(str(x) for x in img[i:i + 20]) + ",\n")
        f.write("};\n")
    print("wrote", os.path.normpath(out))

if __name__ == "__main__":
    main()
