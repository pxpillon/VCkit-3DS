# VCkit Link (3DS companion)

Small 3DS app that lets the VCkit app see this 3DS over Wi-Fi.

- Discovery: VCkit sends `VCKIT?` by UDP broadcast to port 17501; Link answers `VCKIT! 17500 <api>`.
- HTTP on port 17500: `/info`, `/titles` (installed SD apps with names from their SMDH), `/smdh/<title id>`.
- Title ID 000400000F7C1000. Build: `./build.sh` (Docker devkitarm + host bannertool/makerom).

Planned: settings and saves both ways, installing CIAs in place, editing icons/names.
