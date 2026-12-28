# installer/check-host

`check-host.ps1` is the first, harmless part of a future installer: it checks whether a PC is ready and installs nothing and changes nothing. It only reads.

Run it with Windows PowerShell 5.1 (the inbox `powershell.exe`). It needs no modules and no administrator rights.

## What it checks

One line per check. Each line starts with `OK`, `MISSING` or `BAD`:

1. Windows version: Windows 10 build 19041 or newer.
2. Architecture of the PC: x64 or ARM64.
3. fastboot is present; its version is read with `fastboot --version` (this does not talk to a device).
4. Free space on the drive that holds `-Folder`.
5. Every file listed in the manifest: present, the right size, the right SHA-256.

The last line is `READY`, or `NOT READY: n of m`. The exit code is 0 only when every line is `OK`, 1 otherwise, and 2 for wrong parameters.

## Parameters

- `-Manifest FILE` (optional): a JSON file that lists the files to check.
- `-Folder DIR` (optional): where the files of the manifest are. Default: the folder of the manifest.
- `-Fastboot PATH` (optional): path to fastboot. Default: looked up in PATH.
- `-MinFreeGB N` (default 20): minimum free space in GB.
- `-Json`: print one JSON object with the same results instead of the text lines.

## Manifest

A manifest looks like this (one line):

`{"example": false, "files": [{"name": "driver.cab", "bytes": 1234, "sha256": "..."}]}`

- `example` must be `false` for a real manifest. The shipped `manifest.example.json` has `example: true` and is refused.
- `name` may not contain `\`, `/`, `:` or `..`. Such a name is `BAD` and is never opened.
- `bytes` is the exact size of the file; `sha256` is its SHA-256 as 64 hex digits.

A broken or incomplete manifest is reported as one `BAD` line, not as an exception.

## What it does not do

It installs nothing, changes nothing, copies nothing and removes nothing. It never talks to a device; the only fastboot call is `fastboot --version`.

There is nothing to install yet: this project has no ready-made drivers and no start image.

## Example output

This is an example (your numbers will differ):

    OK windows: Windows 10.0 build 22621
    OK arch: x64
    OK fastboot: fastboot version 34.0.4-10416441
    OK space: 120 GB free (need 20 GB)
    OK file driver.cab: size 1234, sha256 ok
    READY
