# uefi/patcher: pipa UEFI image patcher (v0.1 DRAFT, PRIVATE)

We ship **no firmware image** and no vendor binaries. You supply the base image; this directory holds only our
own source, hashes, byte-patch descriptions and a wrapper. Start images with `fastboot boot` only, never `fastboot flash`.

| File | What |
|---|---|
| `pipa_uefi_patch.py` | the wrapper (Python 3): verifies the base sha256, our inputs, runs the chain, checks every stage, writes the image and `report.txt` |
| `chain.json` | the chain: stages, pinned hashes, GUIDs, byte patches (all ours) |
| `fvcompare.py` | compares two images; the decompressed volumes are compared separately because the LZMA encoder changes bytes |
| `build-dxe.sh` | builds our DXE drivers from `uefi/PipaRtcPkg` with edk2 (Linux; **not run on the dev laptop**) |
| `../tools/w2patch.py`, `../tools/acpicheck.py` | the real patcher and checker (called by the wrapper) |
| `tests/test_refusals.py` | refusal tests, no images needed |

Stages: `v1` (your base) -> `d2` -> `r13` -> `r13a` (the image the verified audio/DSP boots use);
`d2` -> `ps2` -> `kep-ge80` -> `kep-ge80-p1` (**EXPERIMENTAL, never booted**; needs `--allow-experimental`).

```sh
python3 -I uefi/patcher/pipa_uefi_patch.py --list
python3 -I uefi/patcher/pipa_uefi_patch.py --base pipa_uefi-v1.img --target r13a \
    --inputs ./inputs --lzma /path/to/edk2/BaseTools/Source/C/bin/LzmaCompress --out-dir ./out
```
`--lzma liblzma:<path to liblzma 5.4+ library>` works where edk2 `LzmaCompress` is not available (Windows).

Rules: refuses (exit 2) when the base sha256 or an input sha256 differs from `chain.json`; never overwrites (the out directory must
be new or empty); never calls fastboot. `--accept-own-build` accepts DXE/SSDT you compiled yourself (other compiler = other bytes);
the image is then judged by `acpicheck` and the decompressed payload, not by our reference sha.

Honest status: see `release/docs/BUILD-UEFI.*` section "Patcher status" (what was reproduced bit for bit and what was not).
