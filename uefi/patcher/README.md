# uefi/patcher: pipa UEFI image patcher (v0.1 draft)

We ship **no firmware image** and no vendor binaries. You supply the base image; this directory holds only our
own source, hashes, byte-patch descriptions and a wrapper. Start images with `fastboot boot` only, never `fastboot flash`.

| File | What |
|---|---|
| `pipa_uefi_patch.py` | the wrapper (Python 3): verifies the base sha256, our inputs, runs the chain, checks every stage, writes the image and `report.txt` |
| `chain.json` | the chain: stages, pinned hashes, GUIDs, byte patches (all ours) |
| `fvcompare.py` | compares two images; the decompressed volumes are compared separately because the LZMA encoder changes bytes |
| `build-dxe.sh` | builds our DXE drivers from `uefi/PipaRtcPkg` with edk2 (Linux; checked on a GitHub runner on 2026-12-28) |
| `../tools/w2patch.py`, `../tools/acpicheck.py` | the real patcher and checker (called by the wrapper) |
| `tests/test_refusals.py` | refusal tests, no images needed |

Stages: `v1` (your base) -> `d2` -> `r13` -> `r13a` -> `r13a-kep-ge80` -> `r13a-kep-ge80-p1` (**main image**, r13a + the 0xA0 shutdown fix; booted on our tablet 19.12.2026, clean shutdown 3 times);
`d2` -> `ps2` -> `kep-ge80` -> `kep-ge80-p1` (ProfileSelect variants, **EXPERIMENTAL**; need `--allow-experimental`).

```sh
python3 -I uefi/patcher/pipa_uefi_patch.py --list
python3 -I uefi/patcher/pipa_uefi_patch.py --base pipa_uefi-v1.img --target r13a \
    --inputs ./inputs --lzma /path/to/edk2/BaseTools/Source/C/bin/LzmaCompress --out-dir ./out
```
`--lzma liblzma:<path to liblzma 5.4+ library>` works where edk2 `LzmaCompress` is not available (Windows).

Rules: refuses (exit 2) when the base sha256 or an input sha256 differs from `chain.json`; never overwrites (the out directory must
be new or empty); never calls fastboot. `--accept-own-build` accepts DXE/SSDT you compiled yourself (other compiler = other bytes);
the image is then judged by `acpicheck` and the decompressed payload, not by our reference sha.

## What was reproduced, and what was not

| Run | Result |
|---|---|
| `r13a` -> `r13a-kep-ge80` -> `r13a-kep-ge80-p1`, from our own `r13a` (2026-12-20) | **bit-identical** to our main image `b880763e...` |
| `d2` -> `ps2` -> `kep-ge80` -> `kep-ge80-p1`, from our own `d2` and prebuilt inputs | **bit-identical** to our image `cd47f117...` |
| `r13` -> `r13a` | same decompressed volumes, other LZMA bytes: our `r13a` was compressed with edk2 `LzmaCompress`, this run used liblzma |
| refusals (wrong hash, changed input, existing out directory, experimental without the flag) | all refused, nothing written |
| `v1` -> `d2`, and the `r13` stage | **not tested** with this script |
| our DXE modules with `build-dxe.sh` | all five build (2026-12-28); the result has other bytes than ours and has not been started on a tablet |
| a second person reproducing the chain | never done |

The base `pipa_uefi-v1.img` (sha256 `312a1efd264bd5f1261afe6fad79fa431a1d7d4caf82362ddaec742a001b1d22`) is a community image made by
[RandomUx69](https://github.com/RandomUx69/Port-Windows-11-Xiaomi-Pad-6). We do not know the exact commit it was built from, and know
of no checksum published by its author. `RTCInfo-default.bin` holds data of one device and is not here, so `d2` cannot match our hash
without it.
