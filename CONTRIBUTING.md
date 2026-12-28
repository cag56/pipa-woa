# Contributing

Thanks for your interest. This is research on a single device, so contributions are most useful as **facts, evidence
and corrections** rather than large features.

The project is a first version: code and documents, without ready-made drivers or an installer. Please do not open issues
that ask for drivers, images or release dates.

## Before you start

- Read [docs/SAFETY.md](docs/SAFETY.md). Do not suggest or submit anything that flashes partitions or touches the
  Android slot.
- Read [SECURITY.md](SECURITY.md): never post serial numbers, MAC addresses, IMEI, network names, keys, BootId values
  or other identifiers in issues, logs or pull requests.
- Do not submit Qualcomm, Xiaomi or Microsoft binaries, firmware, extracted drivers, or code you cannot license under
  this repository's terms. Pull requests that include them will be closed.

## Ways to help

- **Hardware facts**: use the *Hardware fact* issue template (register values, rails, pins, with the source).
- **Bug reports**: use the *Bug report* template and attach the analyser report (identifiers removed).
- **Docs**: fix errors, unclear steps or unsupported claims. Every claim should say how it was checked (hardware log,
  maintainer observation, build only, analysis).
- **Code from other projects**: say where it comes from and under which licence, keep its notices, and add it to
  [THIRD_PARTY.md](THIRD_PARTY.md). Code without a clear licence cannot be accepted.
- **Code**: small, reviewable pull requests. New driver features must ship disabled (registry switch = 0) and come with
  a host test where the logic can be tested without the device.

## Pull request checklist

See the pull request template. In short: one topic per pull request, docs updated, no secrets or identifiers, no
third-party binaries, `docs-lint` passes, and the change says what was tested and on what.

## Style

- English, plain ASCII in scripts (`.cmd` files use CRLF line ends).
- Markdown: ATX headings, lines up to about 120 characters.
- Keep internal shorthand out of public text, or explain it (see the jargon list in [docs/README.md](docs/README.md)).

## Versioning and releases

Tagged releases follow [Semantic Versioning](https://semver.org/) and are listed in [CHANGELOG.md](CHANGELOG.md).
The maintainer creates tags; please add your change under *Unreleased* in the changelog.

## Licenses

By contributing you agree that your contribution is licensed under the licence of the part you change. Each part has its own
`LICENSE` file; the list is in [THIRD_PARTY.md](THIRD_PARTY.md). Documents are under CC BY 4.0.
