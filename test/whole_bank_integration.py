"""Exercise the production Python uploader, Companion handler and boot engine."""
from pathlib import Path
import sys
import subprocess
from tempfile import TemporaryDirectory

root = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(root / "tools"))
from whole_bank import stage, unpack_uf2


class Pipe:
    def __init__(self, proc):
        self.proc = proc

    def write(self, data):
        self.proc.stdin.write(data)
        self.proc.stdin.flush()

    def read(self, length):
        return self.proc.stdout.read(length)


def run(mesh, pairs):
    assert (mesh / "whole_bank.h").read_bytes() == (root / "src/whole_bank.h").read_bytes()
    with TemporaryDirectory() as tmp:
        folder = Path(tmp)

        def build(*args):
            subprocess.run(args, cwd=folder, check=True)

        src = root / "src"
        tests = root / "test"
        build("cc", "-O2", "-c", src / "sha256.c")
        build("c++", "-O2", "-std=c++17", "-I", src, "-I", mesh,
              tests / "whole_bank_companion.cpp", "sha256.o", "-o", "device")
        build("cc", "-O2", "-I", src, tests / "whole_bank_test.c", "sha256.o", "-o", "engine")
        build("./engine")
        for a, b in pairs:
            base, guest = unpack_uf2(Path(a).read_bytes())
            matched, companion = unpack_uf2(Path(b).read_bytes())
            assert matched == base
            with subprocess.Popen(["./device", str(base), "media"], cwd=folder,
                                  stdin=subprocess.PIPE, stdout=subprocess.PIPE) as proc:
                stage(Pipe(proc), 0x1234, base, guest)
                proc.stdin.close()
                assert proc.wait(5) == 0
            (folder / "a").write_bytes(guest)
            (folder / "b").write_bytes(companion)
            build("./engine", str(base), "a", "b", "media")
            print("Verified", a, flush=True)


if __name__ == "__main__":
    if len(sys.argv) < 4 or len(sys.argv) % 2:
        sys.exit("Specify MeshCore root followed by one or more guest.uf2 companion.uf2 pairs")
    run(Path(sys.argv[1]) / "src/helpers/ota", zip(sys.argv[2::2], sys.argv[3::2]))
