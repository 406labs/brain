"""Convert the four pinned Nilearn fsaverage5 arrays to the Brain resource."""
import argparse
import base64
import gzip
from pathlib import Path
import struct
import xml.etree.ElementTree as ET
import zlib


def arrays(path):
    with gzip.open(path) as source:
        for node in ET.parse(source).findall("DataArray"):
            payload = zlib.decompress(base64.b64decode(node.findtext("Data")))
            fmt = "f" if "FLOAT" in node.attrib["DataType"] else "i"
            yield struct.unpack(f"<{len(payload) // 4}{fmt}", payload)


def pack(directory):
    result = bytearray()
    for side in ("left", "right"):
        points, faces = arrays(directory / f"pial_{side}.gii.gz")
        depth, = arrays(directory / f"sulc_{side}.gii.gz")
        if (len(points), len(faces), len(depth)) != (30726, 61440, 10242):
            raise ValueError("Expected fsaverage5 geometry")
        if min(faces) < 0 or max(faces) >= len(depth):
            raise ValueError("Invalid vertex index")
        for i, value in enumerate(depth):
            x, y, z = points[3 * i:3 * i + 3]
            result.extend(struct.pack("<hhhh", round(x * 256), round((y + 18) * 256),
                                      round((z - 14) * 256), round(value * 10000)))
        result.extend(struct.pack("<61440H", *faces))
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    args.output.write_bytes(pack(args.directory))
