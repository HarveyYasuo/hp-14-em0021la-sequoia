# Local, non-redistributable pieces

This directory holds files that this repository must not distribute:

- `apple/IOSkywalkFamily.kext`, `apple/IO80211FamilyLegacy.kext` — Apple
  binaries needed only for the legacy Wi-Fi stack. Obtain them from a donor
  you own with `scripts/extract-apple-kexts.sh`.
- `vbios/ATY,bin_image.rom` — the AMD Mendocino VBIOS. Build it from your own
  firmware with `scripts/prepare-vbios.sh`.

Both are ignored by git. The `scripts/assemble-efi.sh` step copies them into
`dist/EFI`; nothing is uploaded.
