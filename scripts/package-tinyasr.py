"""Build the two TinyASR archives that server/src/voice-input/local_asr_catalog.h pins.

TinyASR publishes sources and gzipped models but no Windows binaries, so this project hosts them:

  tinyasr-v10-win-x64-<commit>.tar.bz2      tinyasr.dll, built from the unmodified pinned commit
  tinyasr-zh-int4-<commit>.tar.bz2          the Chinese model and the Silero VAD it needs

Both carry the upstream LICENSE (GPL-3.0-or-later) and SOURCE.txt. The archives are byte-for-byte
reproducible with the pinned rustc and the same MSVC linker. Needs git, rustup and the MSVC tools.

    python scripts/package-tinyasr.py --output <directory>

Upload the results to the release named by RELEASE_TAG, then copy the printed sizes and hashes
into the catalog. See .agents/notes/implemented/architecture/tinyasr-runtime-self-hosted.md.
"""

from __future__ import annotations

import argparse
import bz2
import gzip
import hashlib
import io
import os
import subprocess
import tarfile
import tempfile
from pathlib import Path

REPOSITORY = "https://github.com/dkaraush/tinyasr"
COMMIT = "39021c5372df3d311c9968583c60331e03ab097b"
RUSTC = "1.99.1"
RELEASE_TAG = f"tinyasr-v10-{COMMIT[:7]}"
MODELS = {
    "zh.tzf": "5c381dab6ed388ac485c957835e3fe0d67edaebf00c98163b0666dabab478eea",
    "silero_vad.onnx": "4f4fd094f7d05a852d037c5c190c91fd2c0b87047f4f788da63ad7322e7fbc13",
}


def run(*command: str, cwd: Path | None = None, env: dict[str, str] | None = None) -> None:
    subprocess.run(command, cwd=cwd, env=env, check=True)


def sha256(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def checkout(directory: Path) -> None:
    run("git", "init", "--quiet", str(directory))
    git = ("git", "-C", str(directory), "-c", "core.autocrlf=false")
    # Only the needed paths: the other languages' models are over a gigabyte.
    run(*git, "remote", "add", "origin", REPOSITORY)
    run(*git, "sparse-checkout", "set", "--no-cone", "/Cargo.toml", "/LICENSE", "/README.md", "/src/", "/include/",
        *(f"/models/{name}.gz" for name in MODELS))
    run(*git, "fetch", "--quiet", "--depth", "1", "--filter=blob:none", "origin", COMMIT)
    run(*git, "checkout", "--quiet", COMMIT)


def build(source: Path) -> bytes:
    flags = [
        "-C", "target-feature=+crt-static",
        # Reproducible output, and no build-machine paths in the binary.
        "-C", "link-arg=/Brepro",
        "-C", "link-arg=/PDBALTPATH:%_PDB%",
        f"--remap-path-prefix={source}=tinyasr",
    ]
    env = {**os.environ, "CARGO_ENCODED_RUSTFLAGS": "\x1f".join(flags)}
    env.pop("CARGO_TARGET_DIR", None)
    run("cargo", f"+{RUSTC}", "rustc", "--release", "--lib", "--features", "c-api", "--crate-type", "cdylib",
        "--target", "x86_64-pc-windows-msvc", cwd=source, env=env)
    dll = (source / "target/x86_64-pc-windows-msvc/release/tinyasr.dll").read_bytes()
    for text in (str(source), str(Path.home())):
        if text.encode() in dll:
            raise SystemExit(f"tinyasr.dll contains the local path {text}")
    return dll


def pack(output: Path, root: str, files: dict[str, bytes]) -> None:
    buffer = io.BytesIO()
    with tarfile.open(fileobj=buffer, mode="w", format=tarfile.USTAR_FORMAT) as archive:
        for name, data in files.items():
            info = tarfile.TarInfo(f"{root}/{name}")
            info.size = len(data)
            archive.addfile(info, io.BytesIO(data))
    data = bz2.compress(buffer.getvalue(), 9)
    path = output / f"{root}.tar.bz2"
    path.write_bytes(data)
    print(f"{path.name}\n  size   {len(data)}\n  sha256 {sha256(data)}")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--output", type=Path, required=True)
    output = parser.parse_args().output.resolve()
    output.mkdir(parents=True, exist_ok=True)

    with tempfile.TemporaryDirectory(prefix="tinyasr-", ignore_cleanup_errors=True) as temporary:
        source = Path(temporary).resolve() / "source"
        checkout(source)
        models = {}
        for name, expected in MODELS.items():
            compressed = (source / "models" / f"{name}.gz").read_bytes()
            if sha256(compressed) != expected:
                raise SystemExit(f"models/{name}.gz does not match the pinned hash")
            models[name] = gzip.decompress(compressed)
        notices = {
            "LICENSE": (source / "LICENSE").read_bytes(),
            "SOURCE.txt": (
                f"TinyASR, GPL-3.0-or-later\nSource: {REPOSITORY}/tree/{COMMIT}\n"
                f"Built unmodified by scripts/package-tinyasr.py in "
                f"https://github.com/metasequoiaime/MSIME-Windows (rustc {RUSTC})\n"
                f"silero_vad.onnx (model archive only): Silero VAD, MIT, https://github.com/snakers4/silero-vad\n"
            ).encode(),
        }
        dll = build(source)
        print(f"release tag {RELEASE_TAG}")
        print(f"tinyasr.dll\n  size   {len(dll)}\n  sha256 {sha256(dll)}")
        pack(output, f"tinyasr-v10-win-x64-{COMMIT[:7]}", {"tinyasr.dll": dll, **notices})
        pack(output, f"tinyasr-zh-int4-{COMMIT[:7]}", {**models, **notices})


if __name__ == "__main__":
    main()
