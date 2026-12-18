# VCkit-3DS

Turn your SNES ROMs into Virtual Console-style 3DS games, right from an Android tablet:
each game gets its own icon, banner, name, settings and save, and installs to the 3DS by QR code.

- `app/`: the VCkit Android app
- `companion/`: VCkit Link, the small 3DS app the tablet talks to
- `proof/`: how the emulator template and Android tools are built

Docs:
- [How it works (code guide)](docs/how-it-works.md) · [Handoff](docs/handoff.md): what each part does and why
- [Research notes](docs/research.md): what other tools do, sources, test results
- [App signing](docs/signing.md)

ROMs are never stored in this repository.
