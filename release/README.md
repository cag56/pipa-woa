# pipa-woa release v0.1 (DRAFT, private)

NEVER hand the local package (builds\release-v01) to anyone: it contains vendor firmware blobs (Qualcomm/Xiaomi). This repo holds only scripts, docs and the manifest.

The package alone does not work: it needs the UEFI image r13a and our PEP (pipapep with Parameters). See INSTALL.en.md / INSTALL.uk.md, STATUS.md, SOURCES.md (in the git repo under docs\, in the package next to this file). Not supplied and not obtainable from v0.1: the UEFI images (D2, r13a), the PEP (pipapep), the Windows-on-the-tablet setup; without them the installer stops at its gates.

