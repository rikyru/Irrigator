#!/usr/bin/env python3
"""Wrap an ESP-IDF app .bin into a Zigbee OTA Upgrade file (ZCL OTA file format, header v1.0).
Usage: make_ota.py app.bin out.ota --manuf 0x131B --type 0x1011 --version 0x01000001 [--string "..."]
Identity MUST match OTA_MANUFACTURER / OTA_IMAGE_TYPE in main/esp_zb_irrigator.h and the version must be
higher than the one running, or the device ignores the image."""
import argparse, struct, hashlib

p = argparse.ArgumentParser()
p.add_argument("bin"); p.add_argument("out")
p.add_argument("--manuf", type=lambda x: int(x, 0), required=True)
p.add_argument("--type", type=lambda x: int(x, 0), required=True)
p.add_argument("--version", type=lambda x: int(x, 0), required=True)
p.add_argument("--string", default="rikyru irrigator")
p.add_argument("--raw", action="store_true",
               help="no sub-element header: app bytes right after the OTA header. Needed ONLY to update a device "
                    "running 1.0.0.0, whose OTA handler wrote the 6-byte sub-element header into flash")
a = p.parse_args()

data = open(a.bin, "rb").read()
HDR_LEN = 56
if a.raw:
    assert data[0] == 0xE9
    # zigbee-herdsman parses the bytes after the header as sub-elements: the app's first 6 bytes read as a
    # "length" larger than the file, so the element is clamped to the end of file and the size check passes.
    assert struct.unpack("<I", data[2:6])[0] >= len(data) - 6, "raw trick not applicable to this bin"
    element = data
else:
    element = struct.pack("<HI", 0x0000, len(data)) + data      # tag 0x0000 = upgrade image
total = HDR_LEN + len(element)
hdr = struct.pack("<IHHHHHIH32sI",
                  0x0BEEF11E,      # OTA upgrade file identifier
                  0x0100,          # header version
                  HDR_LEN,         # header length
                  0x0000,          # field control (no optional fields)
                  a.manuf, a.type, a.version,
                  0x0002,          # Zigbee stack version (PRO)
                  a.string.encode()[:32].ljust(32, b"\0"),
                  total)
assert len(hdr) == HDR_LEN
open(a.out, "wb").write(hdr + element)
print("%s: %d bytes, manuf 0x%04X type 0x%04X version 0x%08X sha512 %s" % (
    a.out, total, a.manuf, a.type, a.version, hashlib.sha512(hdr + element).hexdigest()[:16]))
