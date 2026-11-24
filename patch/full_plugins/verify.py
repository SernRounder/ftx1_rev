"""Check the five install files and seven loadable ELF sections."""

from hashlib import sha256
import json
from pathlib import Path
import struct
import zlib

from elftools.elf.elffile import ELFFile

from build import BUILD

REFERENCE = Path(__file__).with_name("reference.json")


def check_hash(data, expected, name):
    actual = sha256(data).hexdigest()
    if actual != expected:
        raise ValueError(f"{name}: expected SHA-256 {expected}, got {actual}")


def main():
    for filename, reference in json.loads(REFERENCE.read_text(encoding="utf-8")).items():
        module = reference["reference"]
        path = BUILD / module["path"]
        data = path.read_bytes()
        check_hash(data, module["sha256"], path.name)
        with (BUILD / filename).open("rb") as stream:
            elf = ELFFile(stream)
            for name, expected in reference["sections"].items():
                section = elf.get_section_by_name(name)
                if (section["sh_addr"], section["sh_size"]) != (int(expected["address"], 16), expected["size"]):
                    raise ValueError(f"{filename}:{name} address or size changed")
                check_hash(section.data(), expected["sha256"], f"{filename}:{name}")
            if "abi" in module:
                magic, abi, mode, size, crc = struct.unpack_from("<4s4I", data)
                code = data[20:]
                if ((magic, abi, mode, size) != (b"FMP1", module["abi"], module["mode"], len(code)) or
                        crc != zlib.crc32(data[:16] + code) or code != elf.get_section_by_name(".plugin").data()):
                    raise ValueError(f"{path.name}: invalid header, CRC, or payload")
        print(f"PASS {path.name} ({len(data)} B) and {filename}: {module['sha256']}")


if __name__ == "__main__":
    main()
