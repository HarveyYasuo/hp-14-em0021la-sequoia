"""Extract the APU's VBIOS from a copy of the ACPI VFCT table and write two romfiles:
  roms/<name>.rom         - as-is (680M: PCI device id 0x1681, 610M: 0x1506)
  roms/<name>-73ff.rom    - PCIR device id patched to 0x73FF (Navi 23) with the ATOM checksum fixed
<name> is 680m or 610m, taken from the device id of the first AMD image in the table.
Usage: python3 -I scripts/vfct-rom.py roms/VFCT.bin [--device 0x1506] [--name 610m] [--outdir roms]
  --device  take the image with this PCI device id instead of the first known one
  --name    file name stem (default: 680m / 610m, or the device id in hex)"""
import argparse, os, struct, sys

KNOWN = {0x1681: "680m", 0x1506: "610m"}  # Rembrandt Radeon 680M, Mendocino Radeon 610M

ap = argparse.ArgumentParser()
ap.add_argument("vfct")
ap.add_argument("--device", type=lambda s: int(s, 0))
ap.add_argument("--name")
ap.add_argument("--outdir", default="roms")
a = ap.parse_args()

data = open(a.vfct, "rb").read()
sig, length = struct.unpack_from("<4sI", data, 0)
assert sig == b"VFCT", sig
vbios_off, = struct.unpack_from("<I", data, 36 + 16)
off = vbios_off
while off + 28 <= length:
    bus, dev, fn, ven, did, ssv, ssid, rev, ilen = struct.unpack_from("<IIIHHHHII", data, off)
    print("VFCT image: %02x:%02x.%x %04x:%04x subsys %04x:%04x len %d" % (bus, dev, fn, ven, did, ssv, ssid, ilen))
    img = bytearray(data[off + 28:off + 28 + ilen])
    off += 28 + ilen
    if ven != 0x1002 or not ilen or (did != a.device if a.device is not None else did not in KNOWN):
        continue
    assert len(img) == ilen, "VFCT image is truncated"
    assert img[:2] == b"\x55\xaa", "no option-ROM signature"
    name = a.name or KNOWN.get(did, "%04x" % did)
    os.makedirs(a.outdir, exist_ok=True)
    asis, patched = os.path.join(a.outdir, name + ".rom"), os.path.join(a.outdir, name + "-73ff.rom")
    open(asis, "wb").write(img)
    pcir, = struct.unpack_from("<H", img, 0x18)
    assert img[pcir:pcir + 4] == b"PCIR"
    pven, pdid = struct.unpack_from("<HH", img, pcir + 4)
    print("PCIR @%#x vendor %04x device %04x" % (pcir, pven, pdid))
    assert (pven, pdid) == (ven, did), "PCIR id differs from the VFCT image header"
    struct.pack_into("<H", img, pcir + 6, 0x73FF)
    size = img[2] * 512  # legacy image length; ATOM checksum byte at 0x21 makes this range sum to 0
    img[0x21] = (img[0x21] - sum(img[:size])) & 0xFF
    assert sum(img[:size]) & 0xFF == 0
    open(patched, "wb").write(img)
    print("wrote %s and %s (%d bytes, legacy image %d)" % (asis, patched, len(img), size))
    break
else:
    sys.exit("no image for %s found in VFCT" % ("1002:%04x" % a.device if a.device is not None else
                                               "a known APU (" + ", ".join("1002:%04x" % d for d in KNOWN) + ")"))
