# Vendored helpers

`vfct-rom.py` and `augment-rom.py` come from the GPL-2.0
[`RLuf/hackintosh-radeon-610m-sequoia`](https://github.com/RLuf/hackintosh-radeon-610m-sequoia)
project and are included here to build a local `ATY,bin_image` from the
laptop's own ACPI `VFCT` table. See `../../LICENSES/RembrandtGfx-GPL-2.0.txt`
and `../../PROVENANCE.md`.

They are not used at boot time. They only run once, on the machine where the
VBIOS is being extracted.
