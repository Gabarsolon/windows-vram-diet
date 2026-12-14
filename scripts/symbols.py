"""Download the public PDB for each binary in work/ from Microsoft's symbol server."""
import pathlib
import struct
import urllib.request
import uuid

WORK = pathlib.Path(__file__).resolve().parent.parent / "work"


def pdb_id(path):
    data = path.read_bytes()
    pos = data.find(b"RSDS")
    while pos != -1:
        end = data.index(b"\0", pos + 24)
        name = data[pos + 24:end]
        if name.lower().endswith(b".pdb"):
            guid = uuid.UUID(bytes_le=data[pos + 4:pos + 20]).hex.upper()
            age = struct.unpack_from("<I", data, pos + 20)[0]
            return name.decode(), f"{guid}{age:X}"
        pos = data.find(b"RSDS", pos + 4)
    raise ValueError(f"no PDB record in {path.name}")


for binary in sorted(WORK.glob("*.[de][lx][le]")):
    name, key = pdb_id(binary)
    target = WORK / name
    if not target.exists():
        url = f"https://msdl.microsoft.com/download/symbols/{name}/{key}/{name}"
        request = urllib.request.Request(url, headers={"User-Agent": "Microsoft-Symbol-Server/10.0"})
        with urllib.request.urlopen(request) as response:
            target.write_bytes(response.read())
    print(binary.name, name, target.stat().st_size)
