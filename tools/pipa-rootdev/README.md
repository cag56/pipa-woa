# pipa-rootdev

Makes, lists or removes one software device (`ROOT\PIPA...`), as `devcon install` does. Used by `drivers/pipa-sensors`. MIT.

Build in an "x64_arm64 cross tools" prompt of Visual Studio 2022: `cl /W4 /O2 /MT pipa-rootdev.c setupapi.lib`.
Usage: `pipa-rootdev create|list|remove ROOT\PIPA0009`. It refuses any other prefix. It does not install a driver.
